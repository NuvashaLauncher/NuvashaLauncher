/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Exporting an instance as an .mrpack. Installation remains in
 * nuvashalauncher-modpack-install.c. */

#define _GNU_SOURCE

#include "modpack.h"
#include "modpack-private.h"
#include "content/content-index.h"
#include "util/fs.h"
#include "util/i18n.h"
#include "util/json.h"
#include "util/task.h"

#include <archive.h>
#include <archive_entry.h>
#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <json-glib/json-glib.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
  char *instance_directory;
  char *archive_path;
  char *temporary_archive;
  char *manifest;
  char *icon_path;
  GHashTable *indexed_paths;
  gboolean include_transient;
  NuvashaLauncherModpackExportProgressFunc progress;
  gpointer progress_data;
  guint64 done;
  guint64 total;

  /* Owned until export_thread takes it. */
  NuvashaLauncherTaskScope *scope;
  /* Borrowed by export_thread while running; never unref'd in export_run_free. */
  NuvashaLauncherTaskScope *active_scope;
} ExportRun;

static void
export_run_free (ExportRun *run)
{
  if (run->scope != NULL)
    nuvashalauncher_task_scope_unref (run->scope);
  g_free (run->instance_directory);
  g_free (run->archive_path);
  g_free (run->temporary_archive);
  g_free (run->manifest);
  g_free (run->icon_path);
  g_clear_pointer (&run->indexed_paths, g_hash_table_unref);
  g_free (run);
}

typedef struct {
  NuvashaLauncherTaskScope *scope;
  NuvashaLauncherModpackExportProgressFunc callback;
  gpointer data;
  guint64 done;
  guint64 total;
  char *detail;
} ExportProgress;

static gboolean
export_progress_dispatch (gpointer user_data)
{
  ExportProgress *progress = user_data;

  if (progress->scope != NULL &&
      nuvashalauncher_task_scope_get_state (progress->scope) == NUVASHALAUNCHER_TASK_STATE_RUNNING)
    progress->callback (progress->done, progress->total, progress->detail,
                        progress->data);
  g_clear_pointer (&progress->scope, nuvashalauncher_task_scope_unref);
  g_free (progress->detail);
  g_free (progress);
  return G_SOURCE_REMOVE;
}

static void
export_progress (ExportRun *run, guint64 done, guint64 total,
                 const char *detail)
{
  ExportProgress *progress;

  if (run->progress == NULL || run->active_scope == NULL ||
      nuvashalauncher_task_scope_get_state (run->active_scope) != NUVASHALAUNCHER_TASK_STATE_RUNNING)
    return;

  progress = g_new0 (ExportProgress, 1);
  progress->scope = nuvashalauncher_task_scope_ref (run->active_scope);
  progress->callback = run->progress;
  progress->data = run->progress_data;
  progress->done = done;
  progress->total = total;
  progress->detail = g_strdup (detail);
  g_main_context_invoke (NULL, export_progress_dispatch, progress);
}

static gboolean
export_file (ExportRun *run, struct archive *archive, const char *source,
             const char *target,
             GCancellable *cancellable, GError **error)
{
  GStatBuf stat_buf;
  FILE *input = NULL;
  struct archive_entry *entry = NULL;
  char buffer[64 * 1024];
  size_t length;

  int fd = open (source, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);

  if (fd < 0 || fstat (fd, &stat_buf) != 0)
    {
      int saved_errno = errno;
      if (fd >= 0)
        close (fd);
      g_set_error (error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_IO,
                   "cannot read instance file \"%s\": %s", source,
                   g_strerror (saved_errno));
      return FALSE;
    }

  if (!S_ISREG (stat_buf.st_mode))
    {
      close (fd);
      g_set_error (error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_IO,
                   "cannot read instance file \"%s\": not a regular file", source);
      return FALSE;
    }

  input = fdopen (fd, "rb");
  if (input == NULL)
    {
      close (fd);
      g_set_error (error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_IO,
                   "cannot open instance file \"%s\": %s", source,
                   g_strerror (errno));
      return FALSE;
    }

  entry = archive_entry_new ();
  archive_entry_set_pathname (entry, target);
  archive_entry_set_size (entry, (la_int64_t) stat_buf.st_size);
  archive_entry_set_filetype (entry, AE_IFREG);
  archive_entry_set_perm (entry, 0644);

  if (archive_write_header (archive, entry) != ARCHIVE_OK)
    {
      g_set_error (error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_ARCHIVE,
                   "cannot write \"%s\": %s", target,
                   archive_error_string (archive));
      archive_entry_free (entry);
      fclose (input);
      return FALSE;
    }

  while ((length = fread (buffer, 1, sizeof buffer, input)) > 0)
    {
      if (g_cancellable_is_cancelled (cancellable))
        {
          g_set_error_literal (error, NUVASHALAUNCHER_MODPACK_ERROR,
                               NUVASHALAUNCHER_MODPACK_ERROR_CANCELLED, "cancelled");
          archive_entry_free (entry);
          fclose (input);
          return FALSE;
        }

      if (archive_write_data (archive, buffer, length) != (la_ssize_t) length)
      {
        g_set_error (error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_ARCHIVE,
                     "cannot write \"%s\": %s", target,
                     archive_error_string (archive));
        archive_entry_free (entry);
        fclose (input);
        return FALSE;
      }
    }

  if (ferror (input))
    {
      g_set_error (error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_IO,
                   "cannot read instance file \"%s\": %s", source,
                   g_strerror (errno));
      archive_entry_free (entry);
      fclose (input);
      return FALSE;
    }

  fclose (input);
  archive_entry_free (entry);
  run->done++;
  if (run->done > run->total)
    run->total = run->done;
  if (run->done == 1 || run->done == run->total || (run->done % 16) == 0)
    export_progress (run, run->done, run->total, _("Writing archive"));
  return TRUE;
}

static gboolean
export_path_is_launcher_metadata (const char *relative)
{
  return g_str_equal (relative, NUVASHALAUNCHER_INSTANCE_FILE) ||
         g_str_equal (relative, NUVASHALAUNCHER_INSTANCE_CORRUPT_FILE) ||
         g_str_equal (relative, NUVASHALAUNCHER_MODPACK_INVENTORY_FILE) ||
         g_str_equal (relative, NUVASHALAUNCHER_MODPACK_RECOVERY_FILE) ||
         g_str_equal (relative, NUVASHALAUNCHER_MODPACK_PENDING_FILE) ||
         g_str_equal (relative, NUVASHALAUNCHER_CONTENT_INDEX_FILENAME) ||
         g_str_equal (relative, NUVASHALAUNCHER_CONTENT_INDEX_CORRUPT_FILENAME) ||
         g_str_has_suffix (relative, G_DIR_SEPARATOR_S NUVASHALAUNCHER_CONTENT_INDEX_FILENAME) ||
         g_str_has_suffix (relative, G_DIR_SEPARATOR_S NUVASHALAUNCHER_CONTENT_INDEX_CORRUPT_FILENAME);
}

static gboolean
root_name_matches (const char *relative, const char *const *names, gsize count)
{
  const char *end = strchr (relative, G_DIR_SEPARATOR);
  gsize length = end != NULL ? (gsize) (end - relative) : strlen (relative);

  for (gsize i = 0; i < count; i++)
    if (strlen (names[i]) == length &&
        strncmp (relative, names[i], length) == 0)
      return TRUE;

  return FALSE;
}

gboolean
modpack_export_excludes_path (const char *relative, gboolean include_transient)
{
  static const char *const transient[] = {
    "logs", "crash-reports", "screenshots", "saves",
    NUVASHALAUNCHER_SERVERS_FILE, NUVASHALAUNCHER_SERVERS_BACKUP_FILE
  };

  return export_path_is_launcher_metadata (relative) ||
         (!include_transient && root_name_matches (relative, transient, G_N_ELEMENTS (transient)));
}

static gboolean
mrpack_excludes_path (const char *relative, gboolean include_transient)
{
  static const char *const extra[] = {
    "cache", "downloads", "debug", "usercache.json", "usernamecache.json",
    "command_history.txt", "realms_persistence.json", ".fabric", ".quilt", ".mixin.out", ".connector"
  };

  return modpack_export_excludes_path (relative, include_transient) ||
         (!include_transient && root_name_matches (relative, extra, G_N_ELEMENTS (extra)));
}

static gboolean
path_is_within_root (const char *path, const char *root)
{
  if (path == NULL || root == NULL)
    return FALSE;

  gsize root_len = strlen (root);
  while (root_len > 1 && root[root_len - 1] == '/')
    root_len--;

  if (strncmp (path, root, root_len) != 0)
    return FALSE;

  return path[root_len] == '/' || path[root_len] == '\0';
}

static gboolean
export_directory (ExportRun *run, struct archive *archive, const char *root,
                  const char *relative, GHashTable *indexed_paths,
                  gboolean include_transient, GCancellable *cancellable,
                  GError **error)
{
  g_autofree char *directory = g_build_filename (root, relative, NULL);
  g_autoptr (GDir) dir = g_dir_open (directory, 0, error);
  const char *name = NULL;

  if (dir == NULL)
    return FALSE;

  while ((name = g_dir_read_name (dir)) != NULL)
    {
      if (g_cancellable_is_cancelled (cancellable))
        {
          g_set_error_literal (error, NUVASHALAUNCHER_MODPACK_ERROR,
                               NUVASHALAUNCHER_MODPACK_ERROR_CANCELLED, "cancelled");
          return FALSE;
        }

      g_autofree char *source = g_build_filename (directory, name, NULL);
      g_autofree char *child_relative =
        g_build_filename (relative, name, NULL);
      GStatBuf stat_buf;

      if (mrpack_excludes_path (child_relative, include_transient))
        continue;

      if (g_lstat (source, &stat_buf) != 0)
        {
          g_set_error (error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_IO,
                       "cannot inspect instance file \"%s\": %s", source,
                       g_strerror (errno));
          return FALSE;
        }

      if (S_ISDIR (stat_buf.st_mode))
        {
          if (!export_directory (run, archive, root, child_relative,
                                 indexed_paths, include_transient, cancellable,
                                 error))
            return FALSE;
        }
      else if (S_ISREG (stat_buf.st_mode))
        {
          g_autofree char *target =
            g_build_filename ("overrides", child_relative, NULL);

           /* The instance icon is written explicitly below so it is also
            * available to compatible importers. Do not emit
           * the same source while walking the instance, or the ZIP gets
           * duplicate overrides/icon.png entries. */
           if (run->icon_path != NULL)
             {
               if (g_strcmp0 (source, run->icon_path) == 0)
                 continue;
               /* An externally selected icon supersedes the stale default
                * icon that may still be present in the instance directory. */
               if (g_str_equal (child_relative, NUVASHALAUNCHER_INSTANCE_ICON_FILE) &&
                   !path_is_within_root (run->icon_path, root))
                 continue;
             }

          if (g_hash_table_contains (indexed_paths, child_relative))
            continue;

          if (!export_file (run, archive, source, target, cancellable, error))
            return FALSE;
        }
      else if (S_ISLNK (stat_buf.st_mode))
        {
          g_debug ("skipping symlink during modpack export: %s", source);
        }
    }

  return TRUE;
}

static gboolean
export_hash_matches (const char *path, const char *expected_sha512,
                     GCancellable *cancellable)
{
  int fd = open (path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
  if (fd < 0)
    return FALSE;

  g_autoptr (GChecksum) checksum = g_checksum_new (G_CHECKSUM_SHA512);
  char buffer[65536];
  ssize_t length = -1;
  while (!g_cancellable_is_cancelled (cancellable))
    {
      length = read (fd, buffer, sizeof buffer);
      if (length < 0 && errno == EINTR)
        continue;
      if (length <= 0)
        break;
      g_checksum_update (checksum, (const guchar *) buffer, length);
    }
  close (fd);

  return length == 0 &&
    g_ascii_strcasecmp (g_checksum_get_string (checksum), expected_sha512) == 0;
}

static gboolean
export_indexed_folder (ExportRun                 *run,
                       JsonArray                 *files,
                       const char                *base_directory,
                       const char                *relative_folder,
                       NuvashaLauncherContentType type,
                       GCancellable              *cancellable,
                       GError                   **error)
{
  if (g_cancellable_is_cancelled (cancellable))
    {
      g_set_error_literal (error, NUVASHALAUNCHER_MODPACK_ERROR,
                           NUVASHALAUNCHER_MODPACK_ERROR_CANCELLED, "cancelled");
      return FALSE;
    }

  g_autoptr (GError) index_error = NULL;
  g_autoptr (GPtrArray) entries =
    nuvashalauncher_content_index_load_sync (base_directory, type, &index_error);

  if (entries == NULL)
    return TRUE;

  for (guint i = 0; i < entries->len; i++)
    {
      if (g_cancellable_is_cancelled (cancellable))
        {
          g_set_error_literal (error, NUVASHALAUNCHER_MODPACK_ERROR,
                               NUVASHALAUNCHER_MODPACK_ERROR_CANCELLED, "cancelled");
          return FALSE;
        }

      NuvashaLauncherContentIndexEntry *entry = g_ptr_array_index (entries, i);
      const char *filename = NULL;
      const char *sha1 = NULL;
      const char *sha512 = NULL;
      const char *url = NULL;
      const char *env_client = NULL;
      const char *env_server = NULL;
      g_autofree char *source = NULL;
      GStatBuf stat_buf;
      JsonObject *file = NULL;
      JsonObject *hashes = NULL;
      JsonArray *downloads = NULL;

      filename = entry->filename;
      sha1 = entry->hash;
      sha512 = entry->hash512;
      url = entry->download_url;
      env_client = entry->env_client;
      env_server = entry->env_server;
      if (filename == NULL || *filename == '\0' ||
          strchr (filename, '/') != NULL ||
          strchr (filename, '\\') != NULL ||
          g_str_equal (filename, ".") ||
          g_str_equal (filename, ".."))
        continue;

      g_autofree char *relative =
        g_build_filename (relative_folder, filename, NULL);
      if (!nuvashalauncher_modpack_path_is_safe (relative))
        continue;

      source = g_build_filename (base_directory,
                                 nuvashalauncher_content_type_folder (type),
                                 filename, NULL);

      gboolean have_reg =
        g_lstat (source, &stat_buf) == 0 && S_ISREG (stat_buf.st_mode);
      gboolean is_disabled = FALSE;

      if (!have_reg && !g_str_has_suffix (filename, ".disabled"))
        {
          g_autofree char *disabled_name = g_strconcat (filename, ".disabled", NULL);
          g_autofree char *disabled_src = g_build_filename (
            base_directory, nuvashalauncher_content_type_folder (type),
            disabled_name, NULL);
          if (g_lstat (disabled_src, &stat_buf) == 0 && S_ISREG (stat_buf.st_mode))
            {
              g_free (source);
              source = g_steal_pointer (&disabled_src);
              g_free (relative);
              relative = g_build_filename (relative_folder, disabled_name, NULL);
              if (!nuvashalauncher_modpack_path_is_safe (relative))
                continue;
              have_reg = TRUE;
              is_disabled = TRUE;
            }
        }

      if (!have_reg)
        continue;

      /* Verify on-disk size and mtime still match the content index before
       * trusting its cached SHA-1/SHA-512/URL. */
      {
        gint64 disk_mtime_usec =
          (gint64) stat_buf.st_mtime * G_USEC_PER_SEC +
          stat_buf.st_mtim.tv_nsec / 1000;
        if (entry->size != (guint64) stat_buf.st_size ||
            (entry->mtime_usec > 0 && entry->mtime_usec != disk_mtime_usec))
          continue;
      }

      if (sha1 == NULL || *sha1 == '\0' || sha512 == NULL || *sha512 == '\0' ||
          url == NULL || *url == '\0' ||
          !nuvashalauncher_modpack_download_url_allowed (url) ||
          !export_hash_matches (source, sha512, cancellable))
        continue;

      file = json_object_new ();
      hashes = json_object_new ();
      downloads = json_array_new ();
      json_object_set_string_member (file, "path", relative);
      json_object_set_string_member (hashes, "sha1", sha1);
      json_object_set_string_member (hashes, "sha512", sha512);
      json_object_set_object_member (file, "hashes", hashes);
      json_array_add_string_element (downloads, url);
      json_object_set_array_member (file, "downloads", downloads);
      {
        JsonObject *env = json_object_new ();
        json_object_set_string_member (env, "client", is_disabled ? "optional" : env_client);
        json_object_set_string_member (env, "server", env_server);
        json_object_set_object_member (file, "env", env);
      }
      json_object_set_int_member (file, "fileSize", stat_buf.st_size);
      json_array_add_object_element (files, file);
      g_hash_table_add (run->indexed_paths, g_strdup (relative));
    }

  return TRUE;
}

/* Add installed content whose nuvashalauncher index has both hashes and its original
 * Modrinth URL. Files without complete metadata remain overrides, which is
 * still a valid and lossless export. */
static gboolean
export_indexed_files (ExportRun *run, GCancellable *cancellable, GError **error)
{
  static const struct {
    const char *folder;
    NuvashaLauncherContentType type;
  } content_folders[] = {
    { "mods",          NUVASHALAUNCHER_CONTENT_MOD },
    { "resourcepacks", NUVASHALAUNCHER_CONTENT_RESOURCE_PACK },
    { "shaderpacks",   NUVASHALAUNCHER_CONTENT_SHADER_PACK },
    { "datapacks",     NUVASHALAUNCHER_CONTENT_DATAPACK },
  };
  g_autoptr (JsonParser) manifest_parser = json_parser_new ();
  JsonNode *manifest_root = NULL;
  JsonObject *manifest = NULL;
  JsonArray *files = NULL;

  if (!json_parser_load_from_data (manifest_parser, run->manifest, -1, error))
    return FALSE;

  manifest_root = json_parser_get_root (manifest_parser);
  manifest = json_node_get_object (manifest_root);
  files = nuvashalauncher_json_object_get_array (manifest, "files");

  for (guint folder_index = 0; folder_index < G_N_ELEMENTS (content_folders);
       folder_index++)
    {
      if (!export_indexed_folder (run, files, run->instance_directory,
                                  content_folders[folder_index].folder,
                                  content_folders[folder_index].type,
                                  cancellable, error))
        return FALSE;
    }

  if (run->include_transient)
    {
      g_autofree char *saves_dir = g_build_filename (run->instance_directory, "saves", NULL);
    g_autoptr (GDir) saves = g_dir_open (saves_dir, 0, NULL);
    const char *world = NULL;

    while (saves != NULL && (world = g_dir_read_name (saves)) != NULL)
      {
        g_autofree char *world_dir = g_build_filename (saves_dir, world, NULL);
        GStatBuf wst;
        if (g_lstat (world_dir, &wst) != 0 || !S_ISDIR (wst.st_mode))
          continue;

        g_autofree char *rel_datapacks =
          g_build_filename ("saves", world, "datapacks", NULL);
        if (!export_indexed_folder (run, files, world_dir, rel_datapacks,
                                    NUVASHALAUNCHER_CONTENT_DATAPACK,
                                    cancellable, error))
          return FALSE;
      }
  }

  {
    g_autoptr (JsonGenerator) generator = json_generator_new ();
    g_autofree char *data = NULL;

    json_generator_set_root (generator, manifest_root);
    data = json_generator_to_data (generator, NULL);
    g_free (run->manifest);
    run->manifest = g_steal_pointer (&data);
  }

  return TRUE;
}

static guint64
export_count_directory (const char *root, const char *relative,
                        GHashTable *indexed_paths, gboolean include_transient)
{
  g_autofree char *directory = g_build_filename (root, relative, NULL);
  g_autoptr (GDir) dir = g_dir_open (directory, 0, NULL);
  const char *name = NULL;
  guint64 total = 0;

  if (dir == NULL)
    return 0;

  while ((name = g_dir_read_name (dir)) != NULL)
    {
      g_autofree char *source = g_build_filename (directory, name, NULL);
      g_autofree char *child = g_build_filename (relative, name, NULL);
      GStatBuf stat_buf;

      if (mrpack_excludes_path (child, include_transient))
        continue;
      if (g_lstat (source, &stat_buf) != 0)
        continue;
      if (S_ISDIR (stat_buf.st_mode))
        total += export_count_directory (root, child, indexed_paths,
                                         include_transient);
      else if (S_ISREG (stat_buf.st_mode) &&
               !g_hash_table_contains (indexed_paths, child))
        total++;
    }

  return total;
}

static void
export_thread (GTask *task G_GNUC_UNUSED,
                gpointer source_object G_GNUC_UNUSED,
               gpointer task_data, GCancellable *cancellable)
{
  ExportRun *run = task_data;
  g_autoptr (NuvashaLauncherTaskScope) scope = g_steal_pointer (&run->scope);
  g_autoptr (GError) error = NULL;
  struct archive *archive = NULL;
  struct archive_entry *manifest_entry = NULL;
  gsize manifest_length = 0;
  g_autofree char *canonical_root = realpath (run->instance_directory, NULL);
  if (canonical_root == NULL)
    canonical_root = g_canonicalize_filename (run->instance_directory, NULL);
  g_autofree char *archive_parent = g_path_get_dirname (run->archive_path);
  g_autofree char *archive_base = g_path_get_basename (run->archive_path);
  g_autofree char *real_parent = realpath (archive_parent, NULL);
  g_autofree char *canonical_archive =
    real_parent != NULL ? g_build_filename (real_parent, archive_base, NULL)
                        : g_canonicalize_filename (run->archive_path, NULL);
  g_autofree char *root_prefix =
    g_strconcat (canonical_root, G_DIR_SEPARATOR_S, NULL);

  run->active_scope = scope; /* borrowed while export_thread runs */

  if (g_cancellable_is_cancelled (cancellable))
    {
      nuvashalauncher_task_scope_return_error (
        scope,
        g_error_new_literal (NUVASHALAUNCHER_MODPACK_ERROR,
                             NUVASHALAUNCHER_MODPACK_ERROR_CANCELLED, "cancelled"));
      return;
    }

  if (!export_indexed_files (run, cancellable, &error))
    {
      nuvashalauncher_task_scope_return_error (scope, g_steal_pointer (&error));
      return;
    }

  run->total = export_count_directory (canonical_root, "", run->indexed_paths,
                                       run->include_transient) + 1;
  if (run->icon_path != NULL)
    run->total++;
  export_progress (run, 0, run->total, _("Writing archive"));

  manifest_length = strlen (run->manifest);

  if (g_str_has_prefix (canonical_archive, root_prefix))
    {
      nuvashalauncher_task_scope_return_error (
        scope,
        g_error_new_literal (NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_IO,
                             "the export file cannot be inside the instance"));
      return;
    }

  int archive_fd = -1;
  {
    g_autofree char *parent = g_path_get_dirname (run->archive_path);

    g_autoptr (GError) temporary_error = NULL;
    archive_fd = nuvashalauncher_fs_open_temporary_file (parent, ".nuvashalauncher-modpack-XXXXXX",
                                             &run->temporary_archive,
                                             &temporary_error);
    if (archive_fd < 0)
      {
        nuvashalauncher_task_scope_return_error (
          scope,
          g_error_new (NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_IO,
                       "cannot create a temporary archive: %s",
                       temporary_error->message));
        return;
      }
  }

  archive = archive_write_new ();
  archive_write_set_format_zip (archive);
  archive_write_set_bytes_per_block (archive, 64 * 1024);

  if (archive_write_open_fd (archive, archive_fd) != ARCHIVE_OK)
    {
      g_set_error (&error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_ARCHIVE,
                   "cannot create \"%s\": %s", run->archive_path,
                   archive_error_string (archive));
      archive_write_free (archive);
      close (archive_fd);
      nuvashalauncher_fs_unlink (run->temporary_archive, NULL);
      nuvashalauncher_task_scope_return_error (scope, g_steal_pointer (&error));
      return;
    }

  manifest_entry = archive_entry_new ();
  archive_entry_set_pathname (manifest_entry, NUVASHALAUNCHER_MODRINTH_INDEX_FILE);
  archive_entry_set_size (manifest_entry, (la_int64_t) manifest_length);
  archive_entry_set_filetype (manifest_entry, AE_IFREG);
  archive_entry_set_perm (manifest_entry, 0644);

  if (archive_write_header (archive, manifest_entry) != ARCHIVE_OK ||
      archive_write_data (archive, run->manifest, manifest_length) !=
        (la_ssize_t) manifest_length)
    {
      g_set_error (&error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_ARCHIVE,
                   "cannot write the modpack manifest: %s",
                   archive_error_string (archive));
      archive_entry_free (manifest_entry);
      archive_write_fail (archive);
      archive_write_free (archive);
      close (archive_fd);
      nuvashalauncher_fs_unlink (run->temporary_archive, NULL);
      nuvashalauncher_task_scope_return_error (scope, g_steal_pointer (&error));
      return;
    }

  run->done = 1;
      export_progress (run, run->done, run->total, _("Writing archive"));

  if (!export_directory (run, archive, canonical_root, "", run->indexed_paths,
                         run->include_transient, cancellable, &error) ||
      (run->icon_path != NULL &&
       !export_file (run, archive, run->icon_path, "overrides/icon.png",
                     cancellable,
                     &error)) ||
      g_cancellable_is_cancelled (cancellable) ||
      archive_write_close (archive) != ARCHIVE_OK)
    {
      if (error == NULL)
        g_set_error (&error, NUVASHALAUNCHER_MODPACK_ERROR,
                     g_cancellable_is_cancelled (cancellable)
                       ? NUVASHALAUNCHER_MODPACK_ERROR_CANCELLED
                       : NUVASHALAUNCHER_MODPACK_ERROR_ARCHIVE,
                     g_cancellable_is_cancelled (cancellable)
                       ? "cancelled" : "cannot finish the modpack archive");
      archive_entry_free (manifest_entry);
      archive_write_fail (archive);
      archive_write_free (archive);
      close (archive_fd);
      nuvashalauncher_fs_unlink (run->temporary_archive, NULL);
      nuvashalauncher_task_scope_return_error (scope, g_steal_pointer (&error));
      return;
    }

  archive_entry_free (manifest_entry);
  archive_write_free (archive);
  close (archive_fd);

  if (!nuvashalauncher_fs_rename (run->temporary_archive, run->archive_path, &error))
    {
      g_prefix_error (&error, "cannot publish \"%s\": ",
                      run->archive_path);
      nuvashalauncher_fs_unlink (run->temporary_archive, NULL);
      nuvashalauncher_task_scope_return_error (scope, g_steal_pointer (&error));
      return;
    }

  export_progress (run, run->total, run->total, _("Export complete"));
  nuvashalauncher_task_scope_return_boolean (scope, TRUE);
}

static char *
export_manifest (NuvashaLauncherInstance *instance, const char *pack_name,
                 const char *summary, const char *version_id, GError **error)
{
  g_autofree char *name = NULL;
  g_autofree char *directory = NULL;
  g_autofree char *version = NULL;
  g_autofree char *loader_version = NULL;
  g_autofree char *icon = NULL;
  g_autoptr (JsonBuilder) builder = json_builder_new ();
  g_autoptr (JsonGenerator) generator = json_generator_new ();
  g_autoptr (JsonNode) root = NULL;
  g_autofree char *result = NULL;
  NuvashaLauncherLoader loader = NUVASHALAUNCHER_LOADER_VANILLA;
  gsize length = 0;

  g_object_get (instance, "name", &name, "directory", &directory,
                "minecraft-version", &version,
                "loader", &loader, "loader-version", &loader_version,
                "icon", &icon, NULL);

  g_autoptr (NuvashaLauncherModpackMetadata) mp =
    directory != NULL ? nuvashalauncher_modpack_metadata_read (directory) : NULL;
  const char *stored_pack_name = mp != NULL ? mp->name : NULL;
  const char *stored_summary = mp != NULL ? mp->summary : NULL;
  const char *stored_version_id = mp != NULL
    ? (mp->version_name != NULL && *mp->version_name != '\0' ? mp->version_name : mp->version_id)
    : NULL;

  const char *effective_name = pack_name != NULL && *pack_name != '\0'
                                 ? pack_name
                                 : (stored_pack_name != NULL && *stored_pack_name != '\0')
                                   ? stored_pack_name : name;
  const char *effective_summary = summary != NULL && *summary != '\0'
                                    ? summary : stored_summary;
  const char *effective_version_id = version_id != NULL && *version_id != '\0'
                                      ? version_id : stored_version_id;

  if (version == NULL || *version == '\0')
    {
      g_set_error_literal (error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_FORMAT,
                           "the instance has no Minecraft version");
      return NULL;
    }

  json_builder_begin_object (builder);
  json_builder_set_member_name (builder, "formatVersion");
  json_builder_add_int_value (builder, NUVASHALAUNCHER_MODPACK_FORMAT_VERSION);
  json_builder_set_member_name (builder, "game");
  json_builder_add_string_value (builder, "minecraft");
  json_builder_set_member_name (builder, "name");
  json_builder_add_string_value (builder,
                                 effective_name != NULL && *effective_name != '\0'
                                   ? effective_name : "Nuvasha Launcher Instance");
  if (effective_summary != NULL && *effective_summary != '\0')
    {
      json_builder_set_member_name (builder, "summary");
      json_builder_add_string_value (builder, effective_summary);
    }
  json_builder_set_member_name (builder, "versionId");
  json_builder_add_string_value (
    builder,
    (effective_version_id != NULL && *effective_version_id != '\0')
      ? effective_version_id : "1.0.0");
  json_builder_set_member_name (builder, "dependencies");
  json_builder_begin_object (builder);
  json_builder_set_member_name (builder, "minecraft");
  json_builder_add_string_value (builder, version);
  if (loader != NUVASHALAUNCHER_LOADER_VANILLA && loader_version != NULL)
    {
      const char *loader_name = nuvashalauncher_loader_to_string (loader);
      const char *dep_version =
        nuvashalauncher_loader_version_strip_mc (loader, version, loader_version);

      if (loader == NUVASHALAUNCHER_LOADER_FABRIC)
        loader_name = "fabric-loader";
      else if (loader == NUVASHALAUNCHER_LOADER_QUILT)
        loader_name = "quilt-loader";

      json_builder_set_member_name (builder, loader_name);
      json_builder_add_string_value (builder, dep_version);
    }
  json_builder_end_object (builder);
  json_builder_set_member_name (builder, "files");
  json_builder_begin_array (builder);
  json_builder_end_array (builder);
  json_builder_end_object (builder);
  root = json_builder_get_root (builder);
  json_generator_set_pretty (generator, TRUE);
  json_generator_set_indent (generator, 2);
  json_generator_set_root (generator, root);
  result = json_generator_to_data (generator, &length);
  return g_steal_pointer (&result);
}

NuvashaLauncherTaskScope *
nuvashalauncher_modpack_export_async (NuvashaLauncherInstance *instance, const char *path,
                          const char *pack_name, const char *summary,
                          const char *version_id, gboolean include_transient,
                          NuvashaLauncherModpackExportProgressFunc progress,
                          gpointer progress_data,
                          GAsyncReadyCallback callback, gpointer user_data)
{
  g_autoptr (NuvashaLauncherTaskScope) scope =
    nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
  GTask *task = nuvashalauncher_task_scope_task (scope);
  NuvashaLauncherTaskScope *task_scope = scope;
  g_autoptr (GError) error = NULL;
  g_autofree char *directory = NULL;
  ExportRun *run = NULL;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE (instance), NULL);
  g_return_val_if_fail (path != NULL && g_path_is_absolute (path), NULL);

  run = g_new0 (ExportRun, 1);
  g_object_get (instance, "directory", &directory, NULL);
  run->instance_directory = g_strdup (directory);
  run->archive_path = g_strdup (path);
  run->include_transient = include_transient;
  run->progress = progress;
  run->progress_data = progress_data;
  run->indexed_paths = g_hash_table_new_full (g_str_hash, g_str_equal, g_free,
                                              NULL);
  g_object_get (instance, "icon", &run->icon_path, NULL);
  if (run->icon_path != NULL &&
      !g_file_test (run->icon_path, G_FILE_TEST_IS_REGULAR))
    g_clear_pointer (&run->icon_path, g_free);
  else if (run->icon_path != NULL)
    {
      char *real_icon = realpath (run->icon_path, NULL);
      if (real_icon != NULL)
        {
          g_free (run->icon_path);
          run->icon_path = real_icon;
        }
      else
        {
          g_autofree char *canonical_icon =
            g_canonicalize_filename (run->icon_path, NULL);
          g_free (run->icon_path);
          run->icon_path = g_steal_pointer (&canonical_icon);
        }
    }
  run->manifest = export_manifest (instance, pack_name, summary, version_id,
                                   &error);

  if (run->instance_directory == NULL || run->manifest == NULL)
    {
      if (error == NULL)
        g_set_error_literal (&error, NUVASHALAUNCHER_MODPACK_ERROR,
                             NUVASHALAUNCHER_MODPACK_ERROR_IO,
                             "the instance has no directory");
      export_run_free (run);
      nuvashalauncher_task_scope_return_error_deferred (task_scope,
                                            g_steal_pointer (&error));
      return nuvashalauncher_task_scope_ref (task_scope);
    }

  run->scope = nuvashalauncher_task_scope_ref (task_scope);
  g_task_set_task_data (task, run, (GDestroyNotify) export_run_free);
  g_task_run_in_thread (task, export_thread);
  return nuvashalauncher_task_scope_ref (task_scope);
}

gboolean
nuvashalauncher_modpack_export_finish (GAsyncResult *result, GError **error)
{
  g_return_val_if_fail (
    nuvashalauncher_task_result_is_valid (result, NULL),
    FALSE);

  return g_task_propagate_boolean (G_TASK (result), error);
}
