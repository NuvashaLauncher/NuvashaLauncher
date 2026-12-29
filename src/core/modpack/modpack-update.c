/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#define _GNU_SOURCE
#include "modpack-install-private.h"
#include "curseforge/curseforge.h"
#include "instance/instance-components.h"
#include "instance/instance-manager.h"
#include "util/fs.h"
#include "util/json.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>

void
nuvashalauncher_modpack_metadata_free (NuvashaLauncherModpackMetadata *meta)
{
  if (meta == NULL)
    return;
  g_free (meta->provider);
  g_free (meta->name);
  g_free (meta->summary);
  g_free (meta->project_id);
  g_free (meta->version_id);
  g_free (meta->version_name);
  g_free (meta->channel);
  g_free (meta->archive_sha1);
  g_clear_pointer (&meta->files, g_ptr_array_unref);
  g_free (meta);
}

static char *
normalize_provider (const char *raw)
{
  if (raw == NULL || *raw == '\0')
    return NULL;
  if (g_ascii_strcasecmp (raw, "CurseForge") == 0)
    return g_strdup ("CurseForge");
  if (g_ascii_strcasecmp (raw, "Modrinth") == 0)
    return g_strdup ("Modrinth");
  return g_strdup (raw);
}

NuvashaLauncherModpackMetadata *
nuvashalauncher_modpack_metadata_read (const char *directory)
{
  if (directory == NULL || *directory == '\0')
    return NULL;

  g_autofree char *path = g_build_filename (directory, NUVASHALAUNCHER_MODPACK_INVENTORY_FILE, NULL);
  g_autoptr (GFile) file = g_file_new_for_path (path);
  if (g_file_query_file_type (file, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL) != G_FILE_TYPE_REGULAR)
    return NULL;

  g_autofree char *contents = NULL;
  gsize length = 0;
  if (!nuvashalauncher_fs_get_contents_within (path, 16 * 1024 * 1024, &contents, &length, NULL))
    return NULL;

  g_autoptr (JsonNode) root = nuvashalauncher_json_parse_root (contents, (gssize) length, NULL);
  JsonObject *obj = nuvashalauncher_json_object_of (root);
  if (nuvashalauncher_json_object_get_int (obj, "schema_version", 0) != 1)
    return NULL;

  NuvashaLauncherModpackMetadata *meta = g_new0 (NuvashaLauncherModpackMetadata, 1);
  meta->provider = normalize_provider (nuvashalauncher_json_object_get_string (obj, "provider"));
  meta->name = nuvashalauncher_json_object_dup_string (obj, "name");
  meta->summary = nuvashalauncher_json_object_dup_string (obj, "summary");
  meta->project_id = nuvashalauncher_json_object_dup_string (obj, "project_id");
  meta->version_id = nuvashalauncher_json_object_dup_string (obj, "version_id");
  meta->version_name = nuvashalauncher_json_object_dup_string (obj, "version_name");
  meta->channel = nuvashalauncher_json_object_dup_string (obj, "channel");

  const char *published = nuvashalauncher_json_nonempty_string (obj, "published_at");
  if (published != NULL)
    {
      g_autoptr (GDateTime) dt = g_date_time_new_from_iso8601 (published, NULL);
      if (dt != NULL)
        meta->published_usec = g_date_time_to_unix_usec (dt);
    }

  JsonObject *hashes = nuvashalauncher_json_object_get_object (obj, "hashes");
  meta->archive_sha1 = nuvashalauncher_json_object_dup_string (hashes, "sha1");
  gint64 fingerprint = nuvashalauncher_json_object_get_int (hashes, "murmur2", 0);
  if (fingerprint > 0 && fingerprint <= G_MAXUINT32)
    meta->archive_murmur2 = (guint32) fingerprint;

  meta->files = g_ptr_array_new_with_free_func (g_free);
  JsonArray *files = nuvashalauncher_json_object_get_array (obj, "files");
  for (guint i = 0; files && i < json_array_get_length (files); i++)
    {
      JsonNode *item = json_array_get_element (files, i);
      if (!JSON_NODE_HOLDS_VALUE (item) || json_node_get_value_type (item) != G_TYPE_STRING)
        continue;
      const char *value = json_node_get_string (item);
      if (value && *value)
        g_ptr_array_add (meta->files, g_strdup (value));
    }
  return meta;
}

static void
add_opt_str (JsonBuilder *b, const char *key, const char *val)
{
  if (val == NULL || *val == '\0')
    return;
  json_builder_set_member_name (b, key);
  json_builder_add_string_value (b, val);
}

gboolean
nuvashalauncher_modpack_metadata_write (const char                           *directory,
                                        const NuvashaLauncherModpackMetadata *meta,
                                        GError                              **error)
{
  g_return_val_if_fail (directory != NULL && *directory != '\0', FALSE);
  g_return_val_if_fail (meta != NULL, FALSE);

  g_autoptr (JsonBuilder) b = json_builder_new ();
  json_builder_begin_object (b);
  json_builder_set_member_name (b, "schema_version");
  json_builder_add_int_value (b, 1);

  g_autofree char *prov = normalize_provider (meta->provider);
  add_opt_str (b, "provider", prov != NULL ? prov : "Modrinth");
  add_opt_str (b, "name", meta->name);
  add_opt_str (b, "summary", meta->summary);
  add_opt_str (b, "project_id", meta->project_id);
  add_opt_str (b, "version_id", meta->version_id);
  add_opt_str (b, "version_name", meta->version_name);
  add_opt_str (b, "channel", meta->channel);

  if (meta->published_usec > 0)
    {
      g_autoptr (GDateTime) dt =
        g_date_time_new_from_unix_utc (meta->published_usec / G_USEC_PER_SEC);
      if (dt != NULL)
        {
          g_autofree char *iso = g_date_time_format_iso8601 (dt);
          add_opt_str (b, "published_at", iso);
        }
    }

  {
    gboolean has_sha1 = meta->archive_sha1 != NULL && *meta->archive_sha1 != '\0';
    gboolean has_murmur2 = meta->archive_murmur2 != 0;
    if (has_sha1 || has_murmur2)
      {
        json_builder_set_member_name (b, "hashes");
        json_builder_begin_object (b);
        add_opt_str (b, "sha1", meta->archive_sha1);
        if (has_murmur2)
          {
            json_builder_set_member_name (b, "murmur2");
            json_builder_add_int_value (b, (gint64) meta->archive_murmur2);
          }
        json_builder_end_object (b);
      }
  }

  if (meta->files != NULL && meta->files->len > 0)
    {
      g_autoptr (GPtrArray) sorted = g_ptr_array_new ();
      for (guint i = 0; i < meta->files->len; i++)
        {
          const char *s = g_ptr_array_index (meta->files, i);
          if (s != NULL && *s != '\0')
            g_ptr_array_add (sorted, (gpointer) s);
        }
      g_ptr_array_sort (sorted, nuvashalauncher_str_ptr_compare);

      json_builder_set_member_name (b, "files");
      json_builder_begin_array (b);
      const char *prev = NULL;
      for (guint i = 0; i < sorted->len; i++)
        {
          const char *cur = g_ptr_array_index (sorted, i);
          if (prev != NULL && g_strcmp0 (prev, cur) == 0)
            continue;
          json_builder_add_string_value (b, cur);
          prev = cur;
        }
      json_builder_end_array (b);
    }

  json_builder_end_object (b);

  g_autoptr (JsonNode) root = json_builder_get_root (b);
  g_autoptr (JsonGenerator) gen = json_generator_new ();
  json_generator_set_pretty (gen, TRUE);
  json_generator_set_indent (gen, 2);
  json_generator_set_root (gen, root);
  gsize len = 0;
  g_autofree char *json = json_generator_to_data (gen, &len);
  g_autofree char *path = g_build_filename (directory, NUVASHALAUNCHER_MODPACK_INVENTORY_FILE, NULL);
  return nuvashalauncher_fs_replace_contents (path, json, (gssize) len, 0644, error);
}

gboolean
nuvashalauncher_modpack_link_publication (const char                           *directory,
                                          const char                           *archive_hash,
                                          const NuvashaLauncherCatalogVersion *version,
                                          GError                              **error)
{
  g_autoptr (NuvashaLauncherModpackMetadata) meta =
    nuvashalauncher_modpack_metadata_read (directory);

  if (meta == NULL || meta->archive_sha1 == NULL ||
      g_ascii_strcasecmp (meta->archive_sha1, archive_hash) != 0 ||
      !nuvashalauncher_catalog_version_has_hash (version, meta->archive_sha1) ||
      version->project_id == NULL || version->version_id == NULL ||
      version->version_type == NULL || version->version_number == NULL || !version->has_published_usec)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                           "the installed archive could not be matched to this publication");
      return FALSE;
    }

  g_free (meta->provider);
  meta->provider = g_strdup ("Modrinth");
  g_free (meta->project_id);
  meta->project_id = g_strdup (version->project_id);
  g_free (meta->version_id);
  meta->version_id = g_strdup (version->version_id);
  g_free (meta->version_name);
  meta->version_name = g_strdup (version->version_number);
  g_free (meta->channel);
  meta->channel = g_strdup (version->version_type);
  meta->published_usec = version->published_usec;
  return nuvashalauncher_modpack_metadata_write (directory, meta, error);
}

static void
on_publication_identified (GObject *source G_GNUC_UNUSED,
                           GAsyncResult *result, gpointer user_data)
{
  g_autoptr (NuvashaLauncherInstance) instance = user_data;
  g_autoptr (NuvashaLauncherCatalogVersion) version =
    nuvashalauncher_modrinth_version_by_hash_finish (result, NULL);
  if (version == NULL || nuvashalauncher_instance_is_updating_modpack (instance))
    return;

  g_autofree char *directory = NULL;
  g_object_get (instance, "directory", &directory, NULL);
  g_autoptr (NuvashaLauncherModpackMetadata) meta =
    nuvashalauncher_modpack_metadata_read (directory);
  if (meta != NULL && meta->archive_sha1 != NULL)
    nuvashalauncher_modpack_link_publication (directory, meta->archive_sha1, version, NULL);
}

static void
on_cf_publication_identified (GObject *source G_GNUC_UNUSED,
                              GAsyncResult *result, gpointer user_data)
{
  g_autoptr (NuvashaLauncherInstance) instance = user_data;
  g_autoptr (GPtrArray) matches =
    nuvashalauncher_curseforge_fingerprints_finish (result, NULL);
  if (matches == NULL || matches->len == 0 ||
      nuvashalauncher_instance_is_updating_modpack (instance))
    return;

  NuvashaLauncherCurseforgeFingerprintMatch *m = g_ptr_array_index (matches, 0);
  if (m == NULL || m->file == NULL || m->mod_id == 0 || m->file->file_id == 0)
    return;

  g_autofree char *directory = NULL;
  g_object_get (instance, "directory", &directory, NULL);
  g_autoptr (NuvashaLauncherModpackMetadata) meta =
    nuvashalauncher_modpack_metadata_read (directory);
  if (meta == NULL || meta->archive_murmur2 != m->fingerprint)
    return;

  g_free (meta->provider);
  meta->provider = g_strdup ("CurseForge");
  g_free (meta->project_id);
  meta->project_id = g_strdup_printf ("%u", m->mod_id);
  g_free (meta->version_id);
  meta->version_id = g_strdup_printf ("%u", m->file->file_id);
  if (m->file->display_name != NULL && *m->file->display_name != '\0')
    {
      g_free (meta->version_name);
      meta->version_name = g_strdup (m->file->display_name);
    }
  if (m->file->has_published_usec)
    meta->published_usec = m->file->published_usec;
  nuvashalauncher_modpack_metadata_write (directory, meta, NULL);
}

void
nuvashalauncher_modpack_identify_publication (NuvashaLauncherInstance *instance)
{
  g_autofree char *directory = NULL;
  g_object_get (instance, "directory", &directory, NULL);
  g_autoptr (NuvashaLauncherModpackMetadata) meta =
    nuvashalauncher_modpack_metadata_read (directory);
  if (meta == NULL || (meta->project_id != NULL && *meta->project_id != '\0'))
    return;

  if (g_strcmp0 (meta->provider, "CurseForge") == 0)
    {
      if (meta->archive_murmur2 != 0 && nuvashalauncher_curseforge_has_api_key ())
        {
          guint32 fp = meta->archive_murmur2;
          nuvashalauncher_task_scope_release_when_done (
            nuvashalauncher_curseforge_fingerprints_async (
              &fp, 1, on_cf_publication_identified, g_object_ref (instance)), NULL);
        }
    }
  else if (meta->archive_sha1 != NULL && *meta->archive_sha1 != '\0')
    {
      nuvashalauncher_task_scope_release_when_done (
        nuvashalauncher_modrinth_version_by_hash_async (
          meta->archive_sha1, on_publication_identified, g_object_ref (instance)), NULL);
    }
}

static gboolean
is_personal_path (const char *relative)
{
  static const char *const personal_files[] = {
    "options.txt", "optionsof.txt", "optionsshaders.txt",
    "servers.dat", "servers.dat_old", "hotbar.nbt",
    "command_history.txt", "usercache.json", "realms_persistence.json", NULL
  };
  static const char *const personal_dirs[] = {
    "saves", "screenshots", "logs", "crash-reports", NULL
  };

  if (relative == NULL || *relative == '\0')
    return FALSE;
  if (g_strv_contains (personal_files, relative))
    return TRUE;
  for (gsize i = 0; personal_dirs[i] != NULL; i++)
    {
      gsize len = strlen (personal_dirs[i]);
      if (g_str_equal (relative, personal_dirs[i]) ||
          (strncmp (relative, personal_dirs[i], len) == 0 && relative[len] == '/'))
        return TRUE;
    }
  return FALSE;
}

static gboolean
omit_update_file (GHashTable *omit, const char *relative)
{
  static const char *const reserved[] = {
    NUVASHALAUNCHER_MODPACK_INVENTORY_FILE, NUVASHALAUNCHER_MODPACK_RECOVERY_FILE,
    NUVASHALAUNCHER_INSTANCE_FILE, NULL
  };
  if (g_strv_contains (reserved, relative))
    return TRUE;
  if (is_personal_path (relative))
    return FALSE;
  return g_hash_table_contains (omit, relative);
}

static gboolean
ensure_target_dir (GFile *target, GFileType target_type, const char *relative,
                   GCancellable *cancellable, GError **error)
{
  if (target == NULL || target_type == G_FILE_TYPE_DIRECTORY)
    return TRUE;
  if (target_type == G_FILE_TYPE_UNKNOWN)
    return g_file_make_directory (target, cancellable, error);

  g_set_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS,
               "modpack file conflicts with directory %s", relative);
  return FALSE;
}

static gboolean
merge_tree_file (GFile *child, GFile *target, GFileType target_type,
                 const char *relative, GCancellable *cancellable, GError **error)
{
  if (target_type == G_FILE_TYPE_UNKNOWN)
    return nuvashalauncher_fs_copy_file (child, target, G_FILE_COPY_NOFOLLOW_SYMLINKS,
                                         cancellable, error);
  if (!is_personal_path (relative))
    return TRUE;

  if (target_type == G_FILE_TYPE_DIRECTORY)
    {
      g_autofree char *target_path = g_file_get_path (target);
      nuvashalauncher_fs_remove_tree (target_path);
    }
  return nuvashalauncher_fs_copy_file (child, target,
                                       G_FILE_COPY_OVERWRITE | G_FILE_COPY_NOFOLLOW_SYMLINKS,
                                       cancellable, error);
}

static gboolean
visit_tree (GFile *directory, const char *prefix, GPtrArray *inventory,
            GHashTable *omit, GFile *destination, guint depth,
            GCancellable *cancellable, GError **error)
{
  GFileInfo *entry = NULL;
  g_autoptr (GFileEnumerator) entries = NULL;

  if (depth > 128)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_TOO_MANY_LINKS,
                           "modpack directory exceeds maximum depth");
      return FALSE;
    }

  entries = g_file_enumerate_children (
    directory, G_FILE_ATTRIBUTE_STANDARD_NAME "," G_FILE_ATTRIBUTE_STANDARD_TYPE,
    G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, cancellable, error);
  if (entries == NULL)
    return FALSE;

  while (g_file_enumerator_iterate (entries, &entry, NULL, cancellable, error))
    {
      if (!entry)
        return TRUE;
      const char *name = g_file_info_get_name (entry);
      g_autofree char *relative = g_build_filename (prefix, name, NULL);
      g_autoptr (GFile) child = g_file_get_child (directory, name);
      g_autoptr (GFile) target = destination != NULL ? g_file_get_child (destination, name) : NULL;
      GFileType type = g_file_info_get_file_type (entry);
      GFileType target_type = target != NULL
        ? g_file_query_file_type (target, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, cancellable)
        : G_FILE_TYPE_UNKNOWN;

      if (destination && omit_update_file (omit, relative))
        continue;

      if (type == G_FILE_TYPE_DIRECTORY)
        {
          if (!ensure_target_dir (target, target_type, relative, cancellable, error) ||
              !visit_tree (child, relative, inventory, omit, target, depth + 1, cancellable, error))
            return FALSE;
        }
      else if (inventory != NULL)
        g_ptr_array_add (inventory, g_steal_pointer (&relative));
      else if (!merge_tree_file (child, target, target_type, relative, cancellable, error))
        return FALSE;
    }

  return FALSE;
}

gboolean
nuvashalauncher_modpack_write_inventory (NuvashaLauncherModpack *pack, const char *directory,
                                         GCancellable *cancellable, GError **error)
{
  g_autoptr (GFile) root = g_file_new_for_path (directory);
  g_autoptr (GPtrArray) files = g_ptr_array_new_with_free_func (g_free);
  g_autofree char *path = g_build_filename (directory, NUVASHALAUNCHER_MODPACK_INVENTORY_FILE, NULL);

  if (!visit_tree (root, "", files, NULL, NULL, 0, cancellable, error))
    return FALSE;

  g_autofree char *pending = g_build_filename (directory, NUVASHALAUNCHER_MODPACK_RECOVERY_FILE, NULL);
  g_autofree char *inst_json = g_build_filename (directory, NUVASHALAUNCHER_INSTANCE_FILE, NULL);
  if (g_file_test (path, G_FILE_TEST_EXISTS) ||
      g_file_test (pending, G_FILE_TEST_EXISTS) ||
      g_file_test (inst_json, G_FILE_TEST_EXISTS))
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_EXISTS,
                           "the pack contains a reserved launcher path");
      return FALSE;
    }

  g_autofree char *sha1 = NULL;
  if (pack->archive_path != NULL)
    {
      g_autoptr (GFile) archive = g_file_new_for_path (pack->archive_path);
      g_autoptr (GFileInputStream) stream = g_file_read (archive, cancellable, error);
      g_autoptr (GChecksum) checksum = g_checksum_new (G_CHECKSUM_SHA1);
      guint8 buffer[65536];
      gssize length;

      if (stream == NULL)
        return FALSE;
      while ((length = g_input_stream_read (G_INPUT_STREAM (stream), buffer,
                                            sizeof buffer, cancellable, error)) > 0)
        g_checksum_update (checksum, buffer, length);
      if (length < 0)
        return FALSE;
      sha1 = g_strdup (g_checksum_get_string (checksum));
    }

  NuvashaLauncherModpackMetadata meta = {
    .provider = (char *) "Modrinth",
    .name = pack->name,
    .summary = pack->summary,
    .version_name = pack->version_id,
    .archive_sha1 = sha1,
    .files = files,
  };
  return nuvashalauncher_modpack_metadata_write (directory, &meta, error);
}

static gboolean
collect_collisions (GFile *directory, const char *prefix, GHashTable *omit,
                    GFile *stage, GPtrArray *collisions, guint depth,
                    GCancellable *cancellable, GError **error)
{
  if (depth > 128)
    return TRUE;
  g_autoptr (GFileEnumerator) entries = g_file_enumerate_children (
    directory, G_FILE_ATTRIBUTE_STANDARD_NAME "," G_FILE_ATTRIBUTE_STANDARD_TYPE,
    G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, cancellable, error);
  if (entries == NULL)
    return FALSE;

  GFileInfo *entry = NULL;
  while (g_file_enumerator_iterate (entries, &entry, NULL, cancellable, error))
    {
      if (entry == NULL)
        return TRUE;
      const char *name = g_file_info_get_name (entry);
      g_autofree char *relative = g_build_filename (prefix, name, NULL);
      if (omit_update_file (omit, relative) || is_personal_path (relative))
        continue;

      g_autoptr (GFile) child = g_file_get_child (directory, name);
      g_autoptr (GFile) target = g_file_get_child (stage, name);
      GFileType type = g_file_info_get_file_type (entry);
      GFileType target_type =
        g_file_query_file_type (target, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, cancellable);
      if (type == G_FILE_TYPE_DIRECTORY)
        {
          if (target_type == G_FILE_TYPE_DIRECTORY &&
              !collect_collisions (child, relative, omit, target, collisions, depth + 1,
                                   cancellable, error))
            return FALSE;
        }
      else if (target_type != G_FILE_TYPE_UNKNOWN)
        g_ptr_array_add (collisions, g_steal_pointer (&relative));
    }
  return FALSE;
}

GPtrArray *
nuvashalauncher_modpack_list_collisions (const char *directory, const char *stage,
                                         GCancellable *cancellable, GError **error)
{
  g_autoptr (NuvashaLauncherModpackMetadata) meta =
    nuvashalauncher_modpack_metadata_read (directory);
  g_autoptr (GHashTable) omit = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  g_autoptr (GPtrArray) collisions = g_ptr_array_new_with_free_func (g_free);

  if (meta != NULL && meta->files != NULL)
    for (guint i = 0; i < meta->files->len; i++)
      {
        const char *p = g_ptr_array_index (meta->files, i);
        g_hash_table_add (omit, g_strdup (p));
        if (g_str_has_suffix (p, ".jar"))
          g_hash_table_add (omit, g_strconcat (p, ".disabled", NULL));
      }

  g_autoptr (GFile) source = g_file_new_for_path (directory);
  g_autoptr (GFile) destination = g_file_new_for_path (stage);
  if (!collect_collisions (source, "", omit, destination, collisions, 0, cancellable, error))
    return NULL;
  g_ptr_array_sort (collisions, nuvashalauncher_str_ptr_compare);
  return g_steal_pointer (&collisions);
}

gboolean
nuvashalauncher_modpack_merge_instance (const char *directory, const char *stage,
                                        GCancellable *cancellable, GError **error)
{
  g_autoptr (NuvashaLauncherModpackMetadata) meta =
    nuvashalauncher_modpack_metadata_read (directory);
  g_autoptr (GHashTable) omit = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  g_autoptr (GFile) source = g_file_new_for_path (directory);
  g_autoptr (GFile) destination = g_file_new_for_path (stage);

  if (meta == NULL || meta->files == NULL)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                           "the installed modpack inventory is unavailable");
      return FALSE;
    }

  for (guint i = 0; i < meta->files->len; i++)
    {
      const char *p = g_ptr_array_index (meta->files, i);
      g_hash_table_add (omit, g_strdup (p));
      if (g_str_has_suffix (p, ".jar"))
        g_hash_table_add (omit, g_strconcat (p, ".disabled", NULL));
    }

  if (g_file_query_file_type (source, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, cancellable) !=
      G_FILE_TYPE_DIRECTORY)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NOT_DIRECTORY,
                           "the instance path is not a real directory");
      return FALSE;
    }
  return visit_tree (source, "", NULL, omit, destination, 0, cancellable, error);
}

static gboolean
exchange_directories (const char *directory, const char *stage, GError **error)
{
  if (renameat2 (AT_FDCWD, directory, AT_FDCWD, stage, RENAME_EXCHANGE) == 0)
    return TRUE;

  int code = errno;
  g_set_error (error, G_IO_ERROR, g_io_error_from_errno (code),
               "cannot exchange instance and staged modpack: %s", g_strerror (code));
  return FALSE;
}

gboolean
nuvashalauncher_modpack_commit_update (NuvashaLauncherInstanceManager *manager,
                                       NuvashaLauncherInstance *instance,
                                       NuvashaLauncherModpack *pack,
                                       const char *directory, const char *stage,
                                       GError **error)
{
  g_autofree char *game = NULL;
  g_autofree char *loader_version = NULL;
  NuvashaLauncherLoader loader;

  g_object_get (instance, "minecraft-version", &game, "loader", &loader,
                "loader-version", &loader_version, NULL);

  /* Preserve instance.json inside stage before swapping directories so a crash
   * between exchange_directories() and save() never hides the instance on restart. */
  {
    g_autofree char *src_meta = g_build_filename (directory, NUVASHALAUNCHER_INSTANCE_FILE, NULL);
    g_autofree char *dst_meta = g_build_filename (stage, NUVASHALAUNCHER_INSTANCE_FILE, NULL);
    g_autofree char *meta_bytes = NULL;
    gsize meta_len = 0;
    if (g_file_get_contents (src_meta, &meta_bytes, &meta_len, NULL))
      {
        if (!nuvashalauncher_fs_replace_contents (dst_meta, meta_bytes, (gssize) meta_len, 0644, error))
          {
            nuvashalauncher_fs_remove_tree (stage);
            return FALSE;
          }
      }
  }

  g_autofree char *marker = g_build_filename (stage, NUVASHALAUNCHER_MODPACK_RECOVERY_FILE, NULL);
  g_autoptr (JsonBuilder) mb = json_builder_new ();
  json_builder_begin_object (mb);
  json_builder_set_member_name (mb, "schema_version");
  json_builder_add_int_value (mb, 1);
  json_builder_set_member_name (mb, "instance_id");
  json_builder_add_string_value (mb, nuvashalauncher_instance_get_id (instance));
  json_builder_set_member_name (mb, "minecraft_version");
  json_builder_add_string_value (mb, pack->minecraft_version != NULL ? pack->minecraft_version : "");
  json_builder_set_member_name (mb, "loader");
  json_builder_add_string_value (mb, nuvashalauncher_loader_to_string (pack->loader));
  if (pack->loader_version != NULL && *pack->loader_version != '\0')
    {
      json_builder_set_member_name (mb, "loader_version");
      json_builder_add_string_value (mb, pack->loader_version);
    }
  json_builder_end_object (mb);

  g_autoptr (JsonNode) mroot = json_builder_get_root (mb);
  g_autoptr (JsonGenerator) mgen = json_generator_new ();
  json_generator_set_pretty (mgen, TRUE);
  json_generator_set_indent (mgen, 2);
  json_generator_set_root (mgen, mroot);
  gsize marker_length = 0;
  g_autofree char *marker_text = json_generator_to_data (mgen, &marker_length);
  if (!nuvashalauncher_fs_replace_contents (marker, marker_text, (gssize) marker_length, 0600, error) ||
      !exchange_directories (directory, stage, error))
    {
      nuvashalauncher_fs_remove_tree (stage);
      return FALSE;
    }

  g_object_freeze_notify (G_OBJECT (instance));
  gboolean updated = nuvashalauncher_instance_component_set_version (
    instance, NUVASHALAUNCHER_COMPONENT_MINECRAFT, pack->minecraft_version, error) &&
    nuvashalauncher_instance_set_loader (instance, pack->loader, pack->loader_version, error);

  if (updated)
    {
      updated = nuvashalauncher_instance_manager_save (manager, error) &&
                nuvashalauncher_instance_manager_flush_sync (manager, error);
    }
  if (!updated)
    {
      g_autoptr (GError) rollback_error = NULL;
      if (!exchange_directories (directory, stage, &rollback_error))
        {
          g_prefix_error (error, "Rollback failed (%s). Original instance is at %s. ",
                          rollback_error->message, stage);
          g_object_thaw_notify (G_OBJECT (instance));
          return FALSE;
        }

      nuvashalauncher_instance_component_set_version (
        instance, NUVASHALAUNCHER_COMPONENT_MINECRAFT, game, NULL);
      nuvashalauncher_instance_set_loader (instance, loader, loader_version, NULL);
      nuvashalauncher_instance_manager_save (manager, NULL);
    }
  g_object_thaw_notify (G_OBJECT (instance));
  if (updated)
    nuvashalauncher_modpack_clear_recovery (instance);
  nuvashalauncher_task_scope_release_when_done (
    nuvashalauncher_fs_remove_tree_async (stage, NULL, NULL), NULL);
  return updated;
}

gboolean
nuvashalauncher_modpack_recover_update (NuvashaLauncherInstance *instance, gboolean *recovered, GError **error)
{
  *recovered = FALSE;
  g_autofree char *directory = NULL;
  g_object_get (instance, "directory", &directory, NULL);
  g_autofree char *path = g_build_filename (directory, NUVASHALAUNCHER_MODPACK_RECOVERY_FILE, NULL);
  g_autoptr (GFile) file = g_file_new_for_path (path);

  if (g_file_query_file_type (file, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL) !=
      G_FILE_TYPE_REGULAR)
    return TRUE;

  g_autofree char *contents = NULL;
  gsize length = 0;
  if (!nuvashalauncher_fs_get_contents_within (path, 1024 * 1024, &contents, &length, error))
    return FALSE;

  g_autoptr (JsonParser) parser = json_parser_new ();
  if (!json_parser_load_from_data (parser, contents, (gssize) length, error))
    return FALSE;

  JsonNode *root = json_parser_get_root (parser);
  if (root == NULL || !JSON_NODE_HOLDS_OBJECT (root))
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                           "modpack recovery record is not a JSON object");
      return FALSE;
    }

  JsonObject *obj = json_node_get_object (root);
  JsonNode *sv = json_object_get_member (obj, "schema_version");
  if (sv == NULL || !JSON_NODE_HOLDS_VALUE (sv) ||
      json_node_get_value_type (sv) != G_TYPE_INT64 ||
      json_node_get_int (sv) != 1)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                           "modpack recovery record has unsupported schema_version");
      return FALSE;
    }

  g_autofree char *id = nuvashalauncher_json_object_dup_string (obj, "instance_id");
  if (g_strcmp0 (id, nuvashalauncher_instance_get_id (instance)) != 0)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                           "modpack recovery record belongs to a different instance");
      return FALSE;
    }

  g_autofree char *game = nuvashalauncher_json_object_dup_string (obj, "minecraft_version");
  g_autofree char *loader_str = nuvashalauncher_json_object_dup_string (obj, "loader");
  g_autofree char *loader_version = nuvashalauncher_json_object_dup_string (obj, "loader_version");
  NuvashaLauncherLoader loader = NUVASHALAUNCHER_LOADER_VANILLA;
  if (loader_str == NULL || !nuvashalauncher_loader_from_string (loader_str, &loader))
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                           "modpack recovery record has invalid loader");
      return FALSE;
    }

  if (!nuvashalauncher_instance_component_set_version (
        instance, NUVASHALAUNCHER_COMPONENT_MINECRAFT, game, error) ||
      !nuvashalauncher_instance_set_loader (instance, loader,
          loader_version != NULL && *loader_version != '\0' ? loader_version : NULL, error))
    return FALSE;
  *recovered = TRUE;
  return TRUE;
}

void
nuvashalauncher_modpack_clear_recovery (NuvashaLauncherInstance *instance)
{
  g_autofree char *directory = NULL;
  g_object_get (instance, "directory", &directory, NULL);
  g_autofree char *path = g_build_filename (directory, NUVASHALAUNCHER_MODPACK_RECOVERY_FILE, NULL);
  nuvashalauncher_fs_unlink (path, NULL);
}
