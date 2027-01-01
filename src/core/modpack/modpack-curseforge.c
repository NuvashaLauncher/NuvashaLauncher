/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* CurseForge modpack manifest.json parsing and zip detection. */

#define _POSIX_C_SOURCE 200809L

#include "util/json.h"
#include "util/task.h"
#include "modpack-curseforge.h"

#include "modpack.h"
#include "modpack-private.h"
#include "content/content-index.h"
#include "util/archive-reader.h"
#include "util/fs.h"
#include "util/i18n.h"

#include "modpack-zip-private.h"
#include <archive_entry.h>
#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <json-glib/json-glib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CURSEFORGE_MANIFEST_FILE "manifest.json"
#define MAX_MANIFEST_BYTES (4 * 1024 * 1024)

void
nuvashalauncher_cf_modpack_free (NuvashaLauncherCfModpack *pack)
{
  if (pack == NULL)
    return;
  g_free (pack->name);
  g_free (pack->version);
  g_free (pack->author);
  g_free (pack->minecraft_version);
  g_free (pack->loader_version);
  g_free (pack->overrides_dir);
  g_clear_pointer (&pack->files, g_ptr_array_unref);
  g_free (pack);
}

static void
parse_mod_loaders (NuvashaLauncherCfModpack *pack, JsonArray *loaders)
{
  for (guint i = 0; loaders != NULL && i < json_array_get_length (loaders); i++)
    {
      JsonObject *item = nuvashalauncher_json_object_of (json_array_get_element (loaders, i));
      if (item == NULL)
        continue;

      /* Keep the first supported loader unless a primary one supersedes it. */
      if (pack->loader_version != NULL &&
          !json_object_get_boolean_member_with_default (item, "primary", FALSE))
        continue;

      const char *id = nuvashalauncher_json_nonempty_string (item, "id");
      const char *dash = id != NULL ? strchr (id, '-') : NULL;
      if (dash == NULL || dash[1] == '\0')
        continue;

      g_autofree char *name = g_strndup (id, dash - id);
      NuvashaLauncherLoader loader;
      if (!nuvashalauncher_loader_from_string (name, &loader) ||
          loader == NUVASHALAUNCHER_LOADER_VANILLA || loader == NUVASHALAUNCHER_LOADER_CUSTOM)
        continue;

      pack->loader = loader;
      g_set_str (&pack->loader_version, dash + 1);
    }
}

NuvashaLauncherCfModpack *
nuvashalauncher_cf_modpack_parse_manifest (const char *json, GError **error)
{
  g_return_val_if_fail (json != NULL, NULL);
  g_return_val_if_fail (error == NULL || *error == NULL, NULL);

  g_autoptr (JsonParser) parser = json_parser_new ();
  if (!json_parser_load_from_data (parser, json, -1, error))
    return NULL;

  JsonNode *root = json_parser_get_root (parser);
  if (root == NULL || !JSON_NODE_HOLDS_OBJECT (root))
    {
      g_set_error_literal (error, NUVASHALAUNCHER_MODPACK_ERROR,
                           NUVASHALAUNCHER_MODPACK_ERROR_FORMAT,
                           "CurseForge manifest.json must be a JSON object");
      return NULL;
    }

  JsonObject *obj = json_node_get_object (root);
  const char *mtype = nuvashalauncher_json_nonempty_string (obj, "manifestType");
  if (g_strcmp0 (mtype, "minecraftModpack") != 0)
    {
      g_set_error_literal (error, NUVASHALAUNCHER_MODPACK_ERROR,
                           NUVASHALAUNCHER_MODPACK_ERROR_FORMAT,
                           "manifest.json is not a CurseForge minecraftModpack");
      return NULL;
    }

  g_autoptr (NuvashaLauncherCfModpack) pack = g_new0 (NuvashaLauncherCfModpack, 1);
  pack->name = g_strdup (nuvashalauncher_json_nonempty_string (obj, "name"));
  pack->version = g_strdup (nuvashalauncher_json_nonempty_string (obj, "version"));
  pack->author = g_strdup (nuvashalauncher_json_nonempty_string (obj, "author"));
  const char *ov = nuvashalauncher_json_nonempty_string (obj, "overrides");
  pack->overrides_dir = g_strdup (ov != NULL ? ov : "overrides");
  pack->loader = NUVASHALAUNCHER_LOADER_VANILLA;
  pack->files = g_ptr_array_new_with_free_func (g_free);

  JsonObject *mc = nuvashalauncher_json_object_get_object (obj, "minecraft");
  if (mc != NULL)
    {
      pack->minecraft_version = g_strdup (nuvashalauncher_json_nonempty_string (mc, "version"));
      gint64 ram = json_object_get_int_member_with_default (mc, "recommendedRam", 0);
      if (ram > 0 && ram <= G_MAXUINT)
        pack->recommended_ram = (guint) ram;
      parse_mod_loaders (pack, nuvashalauncher_json_object_get_array (mc, "modLoaders"));
    }

  if (pack->minecraft_version == NULL)
    {
      g_set_error_literal (error, NUVASHALAUNCHER_MODPACK_ERROR,
                           NUVASHALAUNCHER_MODPACK_ERROR_LOADER,
                           "CurseForge manifest.json is missing minecraft.version");
      return NULL;
    }

  if (pack->loader_version != NULL)
    {
      char *normalized = nuvashalauncher_loader_version_normalize (
        pack->loader, pack->minecraft_version, pack->loader_version);
      g_free (pack->loader_version);
      pack->loader_version = normalized;
    }

  JsonArray *files = nuvashalauncher_json_object_get_array (obj, "files");
  for (guint i = 0; files != NULL && i < json_array_get_length (files); i++)
    {
      JsonObject *fo = nuvashalauncher_json_object_of (json_array_get_element (files, i));
      if (fo == NULL)
        continue;
      gint64 pid = json_object_get_int_member_with_default (fo, "projectID", 0);
      gint64 fid = json_object_get_int_member_with_default (fo, "fileID", 0);
      gboolean req = json_object_get_boolean_member_with_default (fo, "required", TRUE);
      if (pid > 0 && fid > 0)
        {
          NuvashaLauncherCfModpackFile *f = g_new0 (NuvashaLauncherCfModpackFile, 1);
          f->project_id = (guint) pid;
          f->file_id = (guint) fid;
          f->required = req;
          g_ptr_array_add (pack->files, f);
        }
    }

  return g_steal_pointer (&pack);
}

static char *
read_manifest_from_zip (const char *zip_path, GError **error)
{
  g_autoptr (ModpackZipReader) a = modpack_zip_open (zip_path, FALSE, error);
  struct archive_entry *entry = NULL;
  char *result = NULL;
  if (a == NULL)
    return NULL;

  while (archive_read_next_header (a, &entry) == ARCHIVE_OK)
    {
      const char *p = archive_entry_pathname (entry);
      if (p == NULL)
        continue;
      while (*p == '/')
        p++;
      if (g_str_equal (p, CURSEFORGE_MANIFEST_FILE))
        {
          gboolean too_large;
          result = modpack_zip_read_text (a, MAX_MANIFEST_BYTES, &too_large);
          if (too_large)
            {
              g_set_error_literal (error, NUVASHALAUNCHER_MODPACK_ERROR,
                                   NUVASHALAUNCHER_MODPACK_ERROR_BOMB,
                                   "CurseForge manifest.json exceeds maximum allowed size");
            }
          else if (result == NULL)
            {
              g_set_error (error, NUVASHALAUNCHER_MODPACK_ERROR,
                           NUVASHALAUNCHER_MODPACK_ERROR_ARCHIVE,
                           "corrupted manifest.json entry: %s", archive_error_string (a));
            }
          break;
        }
    }

  return result;
}

gboolean
nuvashalauncher_modpack_is_curseforge_zip (const char *zip_path)
{
  if (zip_path == NULL || zip_path[0] == '\0')
    return FALSE;

  g_autoptr (NuvashaLauncherCfModpack) pack = nuvashalauncher_cf_modpack_read_zip (zip_path, NULL);
  return pack != NULL;
}

NuvashaLauncherCfModpack *
nuvashalauncher_cf_modpack_read_zip (const char *zip_path, GError **error)
{
  g_return_val_if_fail (zip_path != NULL, NULL);
  g_return_val_if_fail (error == NULL || *error == NULL, NULL);

  g_autoptr (GError) read_err = NULL;
  g_autofree char *manifest = read_manifest_from_zip (zip_path, &read_err);
  if (manifest == NULL)
    {
      if (read_err != NULL)
        g_propagate_error (error, g_steal_pointer (&read_err));
      else
        g_set_error_literal (error, NUVASHALAUNCHER_MODPACK_ERROR,
                             NUVASHALAUNCHER_MODPACK_ERROR_FORMAT,
                             "archive does not contain manifest.json");
      return NULL;
    }

  return nuvashalauncher_cf_modpack_parse_manifest (manifest, error);
}

static gboolean
cf_path_is_safe (const char *rel)
{
  if (!nuvashalauncher_modpack_path_is_safe (rel))
    return FALSE;
  g_auto (GStrv) parts = g_strsplit (rel, "/", -1);
  for (guint i = 0; parts[i] != NULL; i++)
    {
      if (g_str_equal (parts[i], NUVASHALAUNCHER_CONTENT_INDEX_FILENAME) ||
          g_str_equal (parts[i], NUVASHALAUNCHER_INSTANCE_FILE) ||
          g_str_equal (parts[i], NUVASHALAUNCHER_MODPACK_INVENTORY_FILE) ||
          g_str_equal (parts[i], NUVASHALAUNCHER_MODPACK_RECOVERY_FILE))
        return FALSE;
    }
  return TRUE;
}

static gboolean
extract_override_file (struct archive *a, const char *dest_dir, const char *rel,
                       guint64 *total_bytes, guint64 content_limit, GError **error)
{
  g_autofree char *full = g_build_filename (dest_dir, rel, NULL);
  g_autofree char *parent = g_path_get_dirname (full);
  if (!nuvashalauncher_fs_make_directory (parent, 0755, error))
    return FALSE;

  int out_fd = open (full, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0644);
  if (out_fd < 0)
    {
      int errsv = errno;
      g_set_error (error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_IO,
                   "cannot open '%s' for writing: %s", rel, g_strerror (errsv));
      return FALSE;
    }

  guint8 buf[16384];
  la_ssize_t n;
  while ((n = archive_read_data (a, buf, sizeof (buf))) > 0)
    {
      *total_bytes += (guint64) n;
      if (*total_bytes > content_limit)
        {
          g_set_error_literal (error, NUVASHALAUNCHER_MODPACK_ERROR,
                               NUVASHALAUNCHER_MODPACK_ERROR_BOMB, "archive exceeds maximum size");
          goto failed;
        }
      g_autoptr (GError) write_err = NULL;
      if (!nuvashalauncher_fs_write_all_fd (out_fd, buf, (gsize) n, NULL, &write_err))
        {
          g_set_error (error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_IO,
                       "%s", write_err->message);
          goto failed;
        }
    }
  if (n == 0)
    {
      close (out_fd);
      return TRUE;
    }
  g_set_error (error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_ARCHIVE,
               "corrupted archive entry: %s", archive_error_string (a));
failed:
  close (out_fd);
  g_unlink (full);
  return FALSE;
}

static char *
override_prefix (const char *overrides_dir, GError **error)
{
  const char *ov = overrides_dir != NULL ? overrides_dir : "";
  ov += strspn (ov, "/");
  if (*ov == '\0')
    return g_strdup ("overrides/");
  gsize len = strlen (ov);
  while (ov[len - 1] == '/')
    len--;
  g_autofree char *ov_clean = g_strndup (ov, len);
  if (!cf_path_is_safe (ov_clean))
    {
      g_set_error (error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_PATH,
                   "unsafe overrides directory '%s'", overrides_dir != NULL ? overrides_dir : "");
      return NULL;
    }
  return g_strconcat (ov_clean, "/", NULL);
}

gboolean
nuvashalauncher_cf_modpack_extract_overrides_collect (const char  *zip_path,
                                                      const char  *overrides_dir,
                                                      const char  *dest_dir,
                                                      GPtrArray  **out_files,
                                                      GError     **error)
{
  g_return_val_if_fail (zip_path != NULL, FALSE);
  g_return_val_if_fail (dest_dir != NULL, FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  g_autoptr (GPtrArray) extracted = out_files != NULL
    ? g_ptr_array_new_with_free_func (g_free) : NULL;

  g_autofree char *prefix = override_prefix (overrides_dir, error);
  if (prefix == NULL)
    return FALSE;
  gsize prefix_len = strlen (prefix);
  guint64 content_limit = nuvashalauncher_modpack_get_content_limit ();

  g_autoptr (ModpackZipReader) a = modpack_zip_open (zip_path, FALSE, error);
  struct archive_entry *entry = NULL;
  if (a == NULL)
    return FALSE;

  guint entries = 0;
  guint64 total_bytes = 0;
  int hdr_status = ARCHIVE_OK;
  while ((hdr_status = archive_read_next_header (a, &entry)) == ARCHIVE_OK)
    {
      if (++entries > NUVASHALAUNCHER_MODPACK_MAX_ENTRIES)
        {
          g_set_error_literal (error, NUVASHALAUNCHER_MODPACK_ERROR,
                               NUVASHALAUNCHER_MODPACK_ERROR_BOMB, "archive has too many entries");
          return FALSE;
        }

      const char *raw_p = archive_entry_pathname (entry);
      if (raw_p == NULL)
        continue;
      const char *p = raw_p + strspn (raw_p, "/");
      if (!g_str_has_prefix (p, prefix))
        continue;

      guint32 ftype = archive_entry_filetype (entry);
      if (ftype == AE_IFDIR)
        continue;
      if (ftype != AE_IFREG || archive_entry_hardlink (entry) != NULL)
        {
          g_set_error (error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_PATH,
                       "archive entry '%s' is not a regular file", raw_p);
          return FALSE;
        }

      const char *rel = p + prefix_len;
      if (!cf_path_is_safe (rel))
        {
          g_set_error (error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_PATH,
                       "unsafe override path '%s'", raw_p);
          return FALSE;
        }

      if (!extract_override_file (a, dest_dir, rel, &total_bytes, content_limit, error))
        return FALSE;
      if (extracted != NULL)
        g_ptr_array_add (extracted, g_strdup (rel));
    }

  if (hdr_status != ARCHIVE_EOF)
    {
      g_set_error (error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_ARCHIVE,
                   "corrupted archive: %s", archive_error_string (a));
      return FALSE;
    }

  if (out_files != NULL)
    *out_files = g_steal_pointer (&extracted);
  return TRUE;
}

typedef struct {
  GError **error;
  guint64 done;
  guint64 total;
  NuvashaLauncherModpackExportProgressFunc cb;
  gpointer cb_data;
} CfExportProgress;

static NuvashaLauncherContentIndexEntry *
index_entry (const NuvashaLauncherCurseforgeFile *f, const char *mod_path, gboolean cli)
{
  NuvashaLauncherContentIndexEntry *entry = g_new0 (NuvashaLauncherContentIndexEntry, 1);
  g_autoptr (GFile) mod_gfile = g_file_new_for_path (mod_path);
  g_autoptr (GFileInfo) mod_info = g_file_query_info (
    mod_gfile, G_FILE_ATTRIBUTE_STANDARD_SIZE "," G_FILE_ATTRIBUTE_TIME_MODIFIED "," G_FILE_ATTRIBUTE_TIME_MODIFIED_USEC,
    G_FILE_QUERY_INFO_NONE, NULL, NULL);
  entry->filename = g_strdup (f->file_name);
  entry->size = mod_info != NULL ? (guint64) MAX (0, g_file_info_get_size (mod_info))
                                 : (cli ? 0 : f->file_length);
  if (mod_info != NULL)
    {
      g_autoptr (GDateTime) dt = g_file_info_get_modification_date_time (mod_info);
      if (dt != NULL)
        entry->mtime_usec = g_date_time_to_unix (dt) * G_USEC_PER_SEC +
                            g_date_time_get_microsecond (dt);
    }
  entry->hash = g_strdup (f->sha1);
  entry->murmur2 = f->murmur2;
  entry->download_url = g_strdup (f->download_url);
  entry->provider = g_strdup ("CurseForge");
  entry->project_id = g_strdup_printf ("%u", f->mod_id);
  entry->version_id = g_strdup_printf ("%u", f->file_id);
  entry->version_name = g_strdup (f->display_name);
  entry->required_dependencies = g_ptr_array_new_with_free_func (g_free);
  for (guint j = 0; f->dependencies != NULL && j < f->dependencies->len; j++)
    {
      NuvashaLauncherCurseforgeDependency *d = g_ptr_array_index (f->dependencies, j);
      /* CLI imports have historically qualified dependency IDs with cf:. */
      if (d != NULL && d->relation_type == 3 && (!cli || d->mod_id > 0))
        g_ptr_array_add (entry->required_dependencies,
                         g_strdup_printf ("%s%u", cli ? "cf:" : "", d->mod_id));
    }
  return entry;
}

static char *
manual_directory (void)
{
  g_autofree char *root = nuvashalauncher_data_get_root_directory ();
  return g_build_filename (root, "curseforge", NULL);
}

static gboolean
manual_file_supported (const NuvashaLauncherCurseforgeFile *file)
{
  return file->sha1 && strlen (file->sha1) == 40 && file->file_name &&
         !strchr (file->file_name, '/') && nuvashalauncher_fs_relative_path_is_safe (file->file_name);
}

static gboolean
manual_file_present (const NuvashaLauncherCurseforgeFile *file)
{
  if (!manual_file_supported (file))
    return FALSE;
  g_autofree char *dir = manual_directory ();
  g_autofree char *path = g_build_filename (dir, file->file_name, NULL);
  GStatBuf st;
  return g_lstat (path, &st) == 0 && S_ISREG (st.st_mode);
}

typedef struct {
  char *path;
  char *dest;
  char *hash;
  goffset limit;
} ManualFile;

static void
manual_file_free (gpointer data)
{
  ManualFile *file = data;
  g_free (file->path);
  g_free (file->dest);
  g_free (file->hash);
  g_free (file);
}

static gboolean
copy_manual_file (ManualFile *file, int input, int output, GCancellable *cancel, GError **error)
{
  g_autoptr (GChecksum) hash = g_checksum_new (G_CHECKSUM_SHA1);
  guint8 buffer[65536];
  goffset remaining = file->limit;
  while (!g_cancellable_set_error_if_cancelled (cancel, error))
    {
      ssize_t count = read (input, buffer, sizeof buffer);
      if (count < 0 && errno == EINTR)
        continue;
      if (count < 0 || count > remaining)
        break;
      if (count == 0)
        {
          if (g_ascii_strcasecmp (g_checksum_get_string (hash), file->hash) == 0)
            return TRUE;
          break;
        }
      remaining -= count;
      g_checksum_update (hash, buffer, count);
      if (!nuvashalauncher_fs_write_all_fd (output, buffer, count, file->dest, error))
        return FALSE;
    }
  if (!*error)
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                 _("Cannot verify “%s”. Download the listed version from CurseForge and retry."), file->path);
  return FALSE;
}

static void
manual_worker (GTask *task, gpointer source G_GNUC_UNUSED, gpointer data, GCancellable *cancel)
{
  ManualFile *file = data;
  g_autofree char *tmp = g_strconcat (file->dest, ".XXXXXX", NULL);
  g_autoptr (GError) error = NULL;
  int input = g_open (file->path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0);
  GStatBuf st;
  if (input < 0 || fstat (input, &st) != 0 || !S_ISREG (st.st_mode))
    {
      if (input >= 0)
        close (input);
      g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_FAILED, _("Cannot read “%s”."), file->path);
      return;
    }
  g_autofree char *parent = g_path_get_dirname (file->dest);
  int output = nuvashalauncher_fs_make_directory (parent, 0755, &error) ? g_mkstemp (tmp) : -1;
  if (output < 0 && !error)
    g_set_error (&error, G_IO_ERROR, g_io_error_from_errno (errno), "%s", g_strerror (errno));
  if (output >= 0)
    {
      copy_manual_file (file, input, output, cancel, &error);
      if (close (output) != 0 && !error)
        g_set_error (&error, G_IO_ERROR, g_io_error_from_errno (errno), "%s", g_strerror (errno));
      if (error || g_cancellable_set_error_if_cancelled (cancel, &error) ||
          !nuvashalauncher_fs_rename_new (tmp, file->dest, &error))
        g_unlink (tmp);
    }
  close (input);
  if (error)
    g_task_return_error (task, g_steal_pointer (&error));
  else
    g_task_return_boolean (task, TRUE);
}

static void
manual_finished (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;
  if (g_task_propagate_boolean (G_TASK (result), &error))
    nuvashalauncher_task_scope_return_boolean (data, TRUE);
  else
    nuvashalauncher_task_scope_return_error (data, g_steal_pointer (&error));
  nuvashalauncher_task_scope_unref (data);
}

NuvashaLauncherTaskScope *
nuvashalauncher_cf_modpack_fetch_async (NuvashaLauncherDownloadService *service,
                                       const NuvashaLauncherCurseforgeFile *file,
                                       const char *dest, goffset limit,
                                       GAsyncReadyCallback callback, gpointer data)
{
  if (file->download_url && *file->download_url)
    return nuvashalauncher_download_file_limited_async (
      service, file->download_url, dest, file->sha1 && *file->sha1 ? file->sha1 : NULL,
      G_CHECKSUM_SHA1, limit, NULL, callback, data);

  g_return_val_if_fail (manual_file_supported (file), NULL);
  NuvashaLauncherTaskScope *scope = nuvashalauncher_task_scope_new (NULL, NULL, callback, data);
  g_autofree char *dir = manual_directory ();
  ManualFile *manual = g_new0 (ManualFile, 1);
  manual->path = g_build_filename (dir, file->file_name, NULL);
  manual->dest = g_strdup (dest);
  manual->hash = g_strdup (file->sha1);
  manual->limit = limit;
  nuvashalauncher_task_scope_run_worker (
    nuvashalauncher_task_scope_new (NULL, nuvashalauncher_task_scope_get_cancellable (scope),
                                   manual_finished, nuvashalauncher_task_scope_ref (scope)),
    manual_worker, manual, manual_file_free);
  return scope;
}

gboolean
nuvashalauncher_cf_modpack_can_download (const NuvashaLauncherCurseforgeFile *file, guint *blocked_count)
{
  if (((!file->download_url || !*file->download_url) && !manual_file_present (file)) || !file->file_name || !*file->file_name ||
      strchr (file->file_name, '/') || g_str_equal (file->file_name, "..") || g_str_equal (file->file_name, "."))
    {
      (*blocked_count)++;
      return FALSE;
    }
  return TRUE;
}

gboolean
nuvashalauncher_cf_modpack_check_files (NuvashaLauncherCfModpack *pack, GPtrArray *files,
                                        guint *missing_optional, GError **error)
{
  g_autoptr (GHashTable) available = g_hash_table_new (g_direct_hash, g_direct_equal);
  g_autoptr (GString) missing = g_string_new (NULL);
  g_autoptr (GString) manual = g_string_new (NULL);
  g_autoptr (GHashTable) wanted = g_hash_table_new (g_direct_hash, g_direct_equal);
  for (guint i = 0; i < files->len; i++)
    {
      NuvashaLauncherCurseforgeFile *file = g_ptr_array_index (files, i);
      g_hash_table_insert (available, GUINT_TO_POINTER (file->file_id), file);
    }

  for (guint i = 0; i < pack->files->len; i++)
    {
      NuvashaLauncherCfModpackFile *item = g_ptr_array_index (pack->files, i);
      NuvashaLauncherCurseforgeFile *file = g_hash_table_lookup (available, GUINT_TO_POINTER (item->file_id));
      guint ignored = 0;
      if (file != NULL && file->mod_id == item->project_id &&
          nuvashalauncher_cf_modpack_can_download (file, &ignored))
        {
          g_hash_table_add (wanted, file);
          continue;
        }
      if (item->required && file && file->mod_id == item->project_id && manual_file_supported (file))
        g_string_append_printf (manual, _("%s (project %u, file %u)\n"), file->file_name,
                                item->project_id, item->file_id);
      else if (item->required)
        g_string_append_printf (missing, _("Project %u, file %u\n"), item->project_id, item->file_id);
      else if (missing_optional)
        (*missing_optional)++;
    }
  if (manual->len)
    {
      g_autofree char *dir = manual_directory ();
      if (!nuvashalauncher_fs_make_directory (dir, 0700, error))
        return FALSE;
      g_string_append_printf (missing, _("Download these files from CurseForge, save them in “%s” with the names shown, then retry. The launcher will verify each file.\n%s"), dir, manual->str);
    }
  if (missing->len == 0)
    {
      /* Do not install unrequested, duplicate or unavailable optional files. */
      for (guint i = files->len; i > 0; i--)
        if (!g_hash_table_remove (wanted, g_ptr_array_index (files, i - 1)))
          g_ptr_array_remove_index_fast (files, i - 1);
      return TRUE;
    }
  g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
               _("Required files are missing. If only a project and file number are shown, retry later or ask the pack author for an updated pack.\n%s"),
               missing->str);
  return FALSE;
}

const char *
nuvashalauncher_cf_modpack_folder (GHashTable *classes, guint mod_id)
{
  gpointer id = classes != NULL ? g_hash_table_lookup (classes, GUINT_TO_POINTER (mod_id)) : NULL;
  return nuvashalauncher_curseforge_folder_for_class_id (GPOINTER_TO_UINT (id));
}

GPtrArray *
nuvashalauncher_cf_modpack_paths (GPtrArray *files, GHashTable *classes, GPtrArray *overrides)
{
  GPtrArray *paths = g_ptr_array_new_with_free_func (g_free);
  g_autoptr (GHashTable) seen = g_hash_table_new (g_str_hash, g_str_equal);
  for (guint i = 0; files != NULL && i < files->len; i++)
    {
      NuvashaLauncherCurseforgeFile *f = g_ptr_array_index (files, i);
      if (f->file_name == NULL || !*f->file_name)
        continue;
      const char *folder = nuvashalauncher_cf_modpack_folder (classes, f->mod_id);
      g_autofree char *rel = g_strconcat (folder, "/", f->file_name, NULL);
      if (!g_hash_table_contains (seen, rel))
        {
          g_hash_table_add (seen, rel);
          g_ptr_array_add (paths, g_steal_pointer (&rel));
        }
    }
  for (guint i = 0; overrides != NULL && i < overrides->len; i++)
    {
      const char *rel = g_ptr_array_index (overrides, i);
      if (rel != NULL && *rel && !g_hash_table_contains (seen, rel))
        {
          char *copy = g_strdup (rel);
          g_hash_table_add (seen, copy);
          g_ptr_array_add (paths, copy);
        }
    }
  return paths;
}

static void
sync_indexes (const char *directory, GPtrArray *files, GHashTable *classes,
              GPtrArray *removed, GPtrArray *tracked)
{
  for (gsize t = 0; t < G_N_ELEMENTS (modpack_index_types); t++)
    {
      const char *folder = nuvashalauncher_content_type_folder (modpack_index_types[t]);
      g_autofree char *prefix = g_strconcat (folder, "/", NULL);
      g_autoptr (GPtrArray) drop = g_ptr_array_new ();
      for (guint i = 0; removed != NULL && i < removed->len; i++)
        {
          char *rel = g_ptr_array_index (removed, i);
          if (g_str_has_prefix (rel, prefix))
            g_ptr_array_add (drop, rel + strlen (prefix));
        }

      g_autoptr (GPtrArray) batch = g_ptr_array_new_with_free_func (
        (GDestroyNotify) nuvashalauncher_content_index_entry_free);
      for (guint i = 0; files != NULL && i < files->len; i++)
        {
          NuvashaLauncherCurseforgeFile *f = g_ptr_array_index (files, i);
          if (f->file_name == NULL || !*f->file_name ||
              !g_str_equal (folder, nuvashalauncher_cf_modpack_folder (classes, f->mod_id)))
            continue;
          g_autofree char *path = g_build_filename (directory, folder, f->file_name, NULL);
          if (tracked != NULL)
            g_ptr_array_add (tracked, g_strconcat (prefix, f->file_name, NULL));
          else if (!g_file_test (path, G_FILE_TEST_IS_REGULAR))
            continue;
          g_ptr_array_add (batch, index_entry (f, path, tracked != NULL));
        }
      if (drop->len || batch->len)
        nuvashalauncher_content_index_apply_batch_sync (directory, modpack_index_types[t], drop, batch, NULL);
    }
}

void
nuvashalauncher_cf_modpack_sync_indexes (const char *directory, GPtrArray *files,
                                         GHashTable *classes, GPtrArray *removed)
{
  sync_indexes (directory, files, classes, removed, NULL);
}

void
nuvashalauncher_cf_modpack_index_downloads (const char *directory, GPtrArray *files,
                                            GHashTable *classes, GPtrArray *tracked)
{
  sync_indexes (directory, files, classes, NULL, tracked);
}

static gboolean
write_override (struct archive *archive, const char *path, const char *relative,
                CfExportProgress *prog, GCancellable *cancellable)
{
  g_autofd int fd = open (path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
  struct stat st;
  if (fd < 0 || fstat (fd, &st) != 0 || !S_ISREG (st.st_mode))
    {
      g_set_error (prog->error, G_IO_ERROR, G_IO_ERROR_FAILED,
                   _("Cannot read “%s”. Check permissions and retry."), path);
      return FALSE;
    }

  g_autofree char *entry = g_strconcat ("overrides/", relative, NULL);
  gboolean ok = modpack_export_write_fd (archive, fd, st.st_size, path, entry, cancellable, prog->error);
  if (ok && prog->cb != NULL)
    {
      prog->done++;
      prog->total = MAX (prog->done, prog->total);
      if (prog->done == 1 || prog->done == prog->total || prog->done % 16 == 0)
        prog->cb (prog->done, prog->total, _("Writing archive"), prog->cb_data);
    }
  return ok;
}

/* The first pass counts the same paths that the archive pass will write. */
static gboolean
export_overrides_dir (struct archive   *a,
                      const char       *base_dir,
                      const char       *rel_prefix,
                      GHashTable       *indexed_cf_mods,
                      const char       *skip_path_a,
                      const char       *skip_path_b,
                      CfExportProgress *prog,
                      GCancellable     *cancellable)
{
  if (g_cancellable_is_cancelled (cancellable))
    return FALSE;

  g_autofree char *dir_path = g_build_filename (base_dir, rel_prefix, NULL);
  g_autoptr (GDir) dir = g_dir_open (dir_path, 0, prog->error);
  if (dir == NULL)
    return FALSE;

  const char *name = NULL;
  while ((name = g_dir_read_name (dir)) != NULL)
    {
      if (g_cancellable_is_cancelled (cancellable))
        return FALSE;
      if (name[0] == '.')
        continue;
      if (rel_prefix[0] == '\0' &&
          (modpack_export_excludes_path (name, FALSE) || g_str_equal (name, "natives")))
        continue;

      g_autofree char *rel = g_build_filename (rel_prefix, name, NULL);
      g_autofree char *full = g_build_filename (dir_path, name, NULL);
      struct stat lst;
      if (lstat (full, &lst) != 0)
        {
          g_set_error (prog->error, G_IO_ERROR, g_io_error_from_errno (errno),
                       _("Cannot read “%s”: %s"), full, g_strerror (errno));
          return FALSE;
        }
      if (S_ISLNK (lst.st_mode))
        continue;

      if (S_ISDIR (lst.st_mode))
        {
          if (!export_overrides_dir (a, base_dir, rel, indexed_cf_mods,
                                     skip_path_a, skip_path_b, prog, cancellable))
            return FALSE;
        }
      else if (S_ISREG (lst.st_mode) && !g_hash_table_contains (indexed_cf_mods, rel))
        {
          g_autofree char *canon = g_canonicalize_filename (full, NULL);
          if (g_str_equal (canon, skip_path_a) || g_str_equal (canon, skip_path_b))
            continue;
          if (a == NULL)
            prog->total++;
          else if (!write_override (a, full, rel, prog, cancellable))
            return FALSE;
        }
    }
  return TRUE;
}

static gboolean
indexed_regular_file (const char *directory, const char *folder, const char *name, struct stat *st)
{
  g_autofree char *path = g_build_filename (directory, folder, name, NULL);
  return lstat (path, st) == 0 && S_ISREG (st->st_mode);
}

static void
append_indexed_files (JsonBuilder *b, const char *directory,
                      GHashTable *indexed_cf_files, GString *modlist_html)
{
  static const NuvashaLauncherContentType types[] = {
    NUVASHALAUNCHER_CONTENT_MOD, NUVASHALAUNCHER_CONTENT_RESOURCE_PACK,
    NUVASHALAUNCHER_CONTENT_SHADER_PACK,
  };
  for (gsize fidx = 0; fidx < G_N_ELEMENTS (types); fidx++)
    {
      const char *folder = nuvashalauncher_content_type_folder (types[fidx]);
      g_autoptr (GPtrArray) entries =
        nuvashalauncher_content_index_load_sync (directory, types[fidx], NULL);
      if (entries == NULL)
        continue;
      for (guint i = 0; i < entries->len; i++)
        {
          NuvashaLauncherContentIndexEntry *e = g_ptr_array_index (entries, i);
          if (!e->filename || !*e->filename || !e->provider ||
              g_ascii_strcasecmp (e->provider, "CurseForge") != 0)
            continue;
          gint64 pid = nuvashalauncher_content_index_numeric_id (e->project_id);
          gint64 fid = nuvashalauncher_content_index_numeric_id (e->version_id);
          if (!pid || !fid)
            continue;

          /* Verify the file still exists on disk (enabled or .disabled) and
           * matches the recorded size so modified files fall back to overrides/. */
          g_autofree char *disabled_name = g_strconcat (e->filename, ".disabled", NULL);
          struct stat st;
          gboolean exists_enabled = indexed_regular_file (directory, folder, e->filename, &st);
          if (!exists_enabled && !indexed_regular_file (directory, folder, disabled_name, &st))
            continue;
          if (e->size > 0 && (guint64) st.st_size != e->size)
            continue;

          json_builder_begin_object (b);
          json_builder_set_member_name (b, "projectID");
          json_builder_add_int_value (b, pid);
          json_builder_set_member_name (b, "fileID");
          json_builder_add_int_value (b, fid);
          json_builder_set_member_name (b, "required");
          json_builder_add_boolean_value (b, exists_enabled);
          json_builder_end_object (b);

          /* Both passes skip enabled and disabled copies of indexed files. */
          g_hash_table_add (indexed_cf_files, g_build_filename (folder, e->filename, NULL));
          g_hash_table_add (indexed_cf_files, g_build_filename (folder, disabled_name, NULL));

          if (types[fidx] == NUVASHALAUNCHER_CONTENT_MOD)
            {
              const char *display = (e->project_name != NULL && e->project_name[0] != '\0')
                                      ? e->project_name
                                      : e->filename;
              g_autofree char *escaped = g_markup_escape_text (display, -1);
              g_string_append_printf (
                modlist_html,
                "<li><a href=\"https://www.curseforge.com/projects/%" G_GINT64_FORMAT "\">%s</a></li>\n",
                pid, escaped);
            }
        }
    }
}

static char *
build_cf_manifest (const NuvashaLauncherCfExportParams *params, GHashTable *indexed_cf_files,
                   GString *modlist_html, gsize *length)
{
  const char *name = params->name;
  const char *directory = params->directory;
  const char *mc_version = params->mc_version;
  const char *loader_version = params->loader_version;
  NuvashaLauncherLoader loader = params->loader;
  guint memory_mib = params->memory_mib;
  const char *pack_version = params->pack_version;
  const char *author = params->author;

  g_autoptr (JsonBuilder) b = json_builder_new ();
  json_builder_begin_object (b);

  json_builder_set_member_name (b, "minecraft");
  json_builder_begin_object (b);
  json_builder_set_member_name (b, "version");
  json_builder_add_string_value (b, mc_version != NULL ? mc_version : "");
  json_builder_set_member_name (b, "modLoaders");
  json_builder_begin_array (b);
  const char *loader_name = nuvashalauncher_loader_to_string (loader);
  if (loader_name != NULL && loader != NUVASHALAUNCHER_LOADER_VANILLA &&
      loader != NUVASHALAUNCHER_LOADER_CUSTOM && loader_version != NULL && *loader_version)
    {
      const char *bare = nuvashalauncher_loader_version_strip_mc (loader, mc_version, loader_version);
      g_autofree char *lid = g_strconcat (loader_name, "-", bare, NULL);
      json_builder_begin_object (b);
      json_builder_set_member_name (b, "id");
      json_builder_add_string_value (b, lid);
      json_builder_set_member_name (b, "primary");
      json_builder_add_boolean_value (b, TRUE);
      json_builder_end_object (b);
    }
  json_builder_end_array (b);
  if (memory_mib > 0)
    {
      json_builder_set_member_name (b, "recommendedRam");
      json_builder_add_int_value (b, (gint64) memory_mib);
    }
  json_builder_end_object (b);

  json_builder_set_member_name (b, "manifestType");
  json_builder_add_string_value (b, "minecraftModpack");
  json_builder_set_member_name (b, "manifestVersion");
  json_builder_add_int_value (b, 1);
  json_builder_set_member_name (b, "name");
  json_builder_add_string_value (b, name != NULL ? name : "Modpack");
  json_builder_set_member_name (b, "version");
  json_builder_add_string_value (b, (pack_version != NULL && *pack_version) ? pack_version : "1.0.0");
  json_builder_set_member_name (b, "author");
  json_builder_add_string_value (b, author != NULL ? author : "");

  json_builder_set_member_name (b, "files");
  json_builder_begin_array (b);
  append_indexed_files (b, directory, indexed_cf_files, modlist_html);
  json_builder_end_array (b);
  g_string_append (modlist_html, "</ul>");

  json_builder_set_member_name (b, "overrides");
  json_builder_add_string_value (b, "overrides");
  json_builder_end_object (b);

  g_autoptr (JsonNode) root = json_builder_get_root (b);
  g_autoptr (JsonGenerator) gen = json_generator_new ();
  json_generator_set_pretty (gen, TRUE);
  json_generator_set_indent (gen, 2);
  json_generator_set_root (gen, root);
  return json_generator_to_data (gen, length);
}

gboolean
nuvashalauncher_cf_modpack_export_zip_params (const NuvashaLauncherCfExportParams *params,
                                              const char                          *dest_zip_path,
                                              GCancellable                        *cancellable,
                                              GError                             **error)
{
  g_return_val_if_fail (params != NULL, FALSE);
  g_return_val_if_fail (dest_zip_path != NULL, FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  const char *directory = params->directory;

  g_autoptr (GHashTable) indexed_cf_files =
    g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  g_autoptr (GString) modlist_html = g_string_new ("<ul>");

  gsize json_len = 0;
  g_autofree char *manifest_json =
    build_cf_manifest (params, indexed_cf_files, modlist_html, &json_len);

  g_autofree char *dest_dir = g_path_get_dirname (dest_zip_path);
  g_autofree char *tmp_path = NULL;
  g_autoptr (GError) tmp_err = NULL;
  int tmp_fd = nuvashalauncher_fs_open_temporary_file (
    dest_dir, ".nuvashalauncher-modpack-XXXXXX", &tmp_path, &tmp_err);
  if (tmp_fd < 0)
    {
      g_set_error (error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_IO,
                   _("Cannot create temporary archive: %s"),
                   tmp_err != NULL ? tmp_err->message : "unknown error");
      return FALSE;
    }

  g_autofree char *skip_dest = g_canonicalize_filename (dest_zip_path, NULL);
  g_autofree char *skip_tmp = g_canonicalize_filename (tmp_path, NULL);

  struct archive *a = archive_write_new ();
  archive_write_set_format_zip (a);
  archive_write_set_bytes_per_block (a, NUVASHALAUNCHER_ARCHIVE_BLOCK_SIZE);
  if (archive_write_open_fd (a, tmp_fd) != ARCHIVE_OK)
    {
      g_set_error (error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_IO,
                   _("Cannot create archive: %s"), archive_error_string (a));
      archive_write_free (a);
      close (tmp_fd);
      nuvashalauncher_fs_unlink (tmp_path, NULL);
      return FALSE;
    }

  CfExportProgress prog = {
    .error = error,
    .done = 0,
    .total = 1,
    .cb = params->progress,
    .cb_data = params->progress_data,
  };
  gboolean counted = TRUE;
  if (prog.cb != NULL)
    {
      counted = export_overrides_dir (NULL, directory, "", indexed_cf_files,
                            skip_dest, skip_tmp, &prog, cancellable);
      prog.cb (0, prog.total, _("Writing archive"), prog.cb_data);
    }

  gboolean ok = counted && modpack_export_write_bytes (a, CURSEFORGE_MANIFEST_FILE, manifest_json, json_len, NULL) &&
                modpack_export_write_bytes (a, "modlist.html", modlist_html->str, modlist_html->len, NULL) &&
                export_overrides_dir (a, directory, "", indexed_cf_files,
                                      skip_dest, skip_tmp, &prog, cancellable);
  if (ok && prog.cb != NULL)
    prog.cb (prog.total, prog.total, _("Writing archive"), prog.cb_data);

  if (archive_write_close (a) != ARCHIVE_OK)
    ok = FALSE;
  archive_write_free (a);
  if (close (tmp_fd) != 0)
    ok = FALSE;

  if (!ok)
    {
      nuvashalauncher_fs_unlink (tmp_path, NULL);
      if (error != NULL && *error != NULL)
        return FALSE;
      if (g_cancellable_is_cancelled (cancellable))
        g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_CANCELLED, "Export cancelled");
      else
        g_set_error_literal (error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_IO,
                             _("Failed to write CurseForge modpack archive"));
      return FALSE;
    }

  if (g_rename (tmp_path, dest_zip_path) != 0)
    {
      int errsv = errno;
      nuvashalauncher_fs_unlink (tmp_path, NULL);
      g_set_error (error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_IO,
                   _("Cannot move exported archive into place: %s"), g_strerror (errsv));
      return FALSE;
    }
  return TRUE;
}

typedef struct {
  NuvashaLauncherTaskScope *scope;
  char *name;
  char *directory;
  char *mc_version;
  NuvashaLauncherLoader loader;
  char *loader_version;
  guint memory_mib;
  char *pack_version;
  char *dest_zip_path;
  ModpackExportProgress progress;
} CfExportAsyncRun;

static void
cf_export_async_run_free (gpointer data)
{
  CfExportAsyncRun *run = data;
  if (run == NULL)
    return;
  g_clear_pointer (&run->scope, nuvashalauncher_task_scope_unref);
  g_free (run->name);
  g_free (run->directory);
  g_free (run->mc_version);
  g_free (run->loader_version);
  g_free (run->pack_version);
  g_free (run->dest_zip_path);
  g_free (run);
}

static void
cf_export_async_thread (GTask *task, gpointer source G_GNUC_UNUSED,
                        gpointer task_data, GCancellable *cancellable)
{
  CfExportAsyncRun *run = task_data;
  g_autoptr (NuvashaLauncherTaskScope) scope = g_steal_pointer (&run->scope);
  g_autoptr (GError) error = NULL;
  run->progress.task = task;

  NuvashaLauncherCfExportParams params = {
    .name = run->name,
    .directory = run->directory,
    .mc_version = run->mc_version,
    .loader = run->loader,
    .loader_version = run->loader_version,
    .memory_mib = run->memory_mib,
    .pack_version = run->pack_version,
    .progress = run->progress.callback != NULL ? modpack_export_progress : NULL,
    .progress_data = &run->progress,
  };
  if (nuvashalauncher_cf_modpack_export_zip_params (&params, run->dest_zip_path, cancellable, &error))
    nuvashalauncher_task_scope_return_boolean (scope, TRUE);
  else
    nuvashalauncher_task_scope_return_error (scope, g_steal_pointer (&error));
}

NuvashaLauncherTaskScope *
nuvashalauncher_cf_modpack_export_async (NuvashaLauncherInstance                  *instance,
                                         const char                               *dest_zip_path,
                                         const char                               *pack_name,
                                         const char                               *pack_version,
                                         NuvashaLauncherModpackExportProgressFunc  progress,
                                         gpointer                                  progress_data,
                                         GAsyncReadyCallback                       callback,
                                         gpointer                                  user_data)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE (instance), NULL);
  g_return_val_if_fail (dest_zip_path != NULL, NULL);

  CfExportAsyncRun *run = g_new0 (CfExportAsyncRun, 1);
  g_autofree char *inst_name = NULL;
  g_object_get (instance,
                "name", &inst_name,
                "directory", &run->directory,
                "minecraft-version", &run->mc_version,
                "loader", &run->loader,
                "loader-version", &run->loader_version,
                "memory-mib", &run->memory_mib,
                NULL);
  run->name = g_strdup ((pack_name != NULL && pack_name[0] != '\0') ? pack_name : inst_name);
  run->pack_version = g_strdup (pack_version);
  run->dest_zip_path = g_strdup (dest_zip_path);
  run->progress.callback = progress;
  run->progress.data = progress_data;

  NuvashaLauncherTaskScope *scope =
    nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
  run->scope = nuvashalauncher_task_scope_ref (scope);
  GTask *task = nuvashalauncher_task_scope_task (scope);
  g_task_set_task_data (task, run, cf_export_async_run_free);
  nuvashalauncher_task_run_in_thread (task, cf_export_async_thread);
  return scope;
}

gboolean
nuvashalauncher_cf_modpack_export_finish (GAsyncResult *result, GError **error)
{
  return g_task_propagate_boolean (G_TASK (result), error);
}
