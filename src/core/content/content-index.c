/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#define _GNU_SOURCE
#include "content-index.h"
#include "curseforge/curseforge.h"
#include "util/task.h"
#include "util/json.h"
#include "util/fs.h"
#include "content-files.h"

#include <errno.h>
#include <glib/gstdio.h>
#include <json-glib/json-glib.h>

#define INDEX_PROVIDER "Modrinth"
#define CONTENT_INDEX_SCHEMA_VERSION 1

static GMutex index_io_mutex;

static char *
index_file_path_for_folder (const char *folder)
{
  return g_build_filename (folder, NUVASHALAUNCHER_CONTENT_INDEX_FILENAME, NULL);
}

char *
nuvashalauncher_content_index_path (const char *instance_directory,
                                    NuvashaLauncherContentType type)
{
  g_return_val_if_fail (instance_directory != NULL, NULL);

  g_autofree char *folder = nuvashalauncher_content_folder_path (instance_directory, type);
  return index_file_path_for_folder (folder);
}

GQuark
nuvashalauncher_content_index_error_quark (void)
{
  return g_quark_from_static_string ("nuvashalauncher-content-index-error");
}

static GPtrArray *
copy_string_array (GPtrArray *src)
{
  GPtrArray *copy = g_ptr_array_new_with_free_func (g_free);
  if (src != NULL)
    {
      for (guint i = 0; i < src->len; i++)
        g_ptr_array_add (copy, g_strdup (g_ptr_array_index (src, i)));
    }
  return copy;
}

/* Copy and release the same owned strings. Arrays have separate ownership rules. */
#define INDEX_STRING_FIELDS(apply) \
  apply (filename) apply (hash) apply (hash512) apply (download_url) \
  apply (env_client) apply (env_server) apply (provider) apply (project_id) \
  apply (local_id) apply (local_version) apply (project_name) apply (description) \
  apply (authors) apply (homepage) apply (license) apply (icon_url) \
  apply (local_icon_member) apply (local_icon_path) apply (version_id) apply (version_name)

static NuvashaLauncherContentIndexEntry *
entry_deep_copy (const NuvashaLauncherContentIndexEntry *src)
{
  NuvashaLauncherContentIndexEntry *copy = g_new0 (NuvashaLauncherContentIndexEntry, 1);

#define COPY_STRING(field) copy->field = g_strdup (src->field);
  INDEX_STRING_FIELDS (COPY_STRING)
#undef COPY_STRING

  copy->size = src->size;
  copy->mtime_usec = src->mtime_usec;
  copy->update_locked = src->update_locked;
  copy->murmur2 = src->murmur2;
  copy->metadata_checked = src->metadata_checked;
  copy->provided_ids = copy_string_array (src->provided_ids);
  copy->required_dependencies = copy_string_array (src->required_dependencies);
  copy->optional_dependencies = copy_string_array (src->optional_dependencies);
  copy->incompatible_dependencies = copy_string_array (src->incompatible_dependencies);
  return copy;
}

void
nuvashalauncher_content_index_entry_free (NuvashaLauncherContentIndexEntry *entry)
{
  if (entry == NULL)
    return;

#define FREE_STRING(field) g_free (entry->field);
  INDEX_STRING_FIELDS (FREE_STRING)
#undef FREE_STRING

  g_clear_pointer (&entry->provided_ids, g_ptr_array_unref);
  g_clear_pointer (&entry->required_dependencies, g_ptr_array_unref);
  g_clear_pointer (&entry->optional_dependencies, g_ptr_array_unref);
  g_clear_pointer (&entry->incompatible_dependencies, g_ptr_array_unref);
  g_free (entry);
}

#undef INDEX_STRING_FIELDS

static void
read_dependencies (JsonObject *object, NuvashaLauncherContentIndexEntry *entry)
{
  const char *names[] = { "provided_ids", "required_dependencies",
                          "optional_dependencies", "incompatible_dependencies" };
  GPtrArray *arrays[] = { entry->provided_ids,
                          entry->required_dependencies,
                          entry->optional_dependencies,
                          entry->incompatible_dependencies };

  for (guint kind = 0; kind < G_N_ELEMENTS (names); kind++)
    {
      JsonNode *node = json_object_get_member (object, names[kind]);
      if (node == NULL || !JSON_NODE_HOLDS_ARRAY (node))
        continue;
      JsonArray *arr = json_node_get_array (node);
      guint n = json_array_get_length (arr);
      for (guint i = 0; i < n; i++)
        {
          JsonNode *item = json_array_get_element (arr, i);
          if (JSON_NODE_HOLDS_VALUE (item) &&
              json_node_get_value_type (item) == G_TYPE_STRING)
            g_ptr_array_add (arrays[kind], json_node_dup_string (item));
        }
    }
}

static char *
index_string (JsonObject *object, const char *key, const char *fallback)
{
  const char *value = nuvashalauncher_json_nonempty_string (object, key);
  return g_strdup (value != NULL ? value : fallback);
}

static NuvashaLauncherContentIndexEntry *
entry_from_object (const char *key, const char *folder, JsonObject *object, GError **error)
{
  NuvashaLauncherContentIndexEntry *entry = g_new0 (NuvashaLauncherContentIndexEntry, 1);

  const char *fname = (key != NULL && *key != '\0')
    ? key
    : json_object_get_string_member_with_default (object, "filename", "");
  entry->filename = g_strdup (fname);
  if (entry->filename == NULL || *entry->filename == '\0')
    {
      g_set_error_literal (error, NUVASHALAUNCHER_CONTENT_INDEX_ERROR,
                           NUVASHALAUNCHER_CONTENT_INDEX_ERROR_INVALID,
                           "content metadata has no filename");
      nuvashalauncher_content_index_entry_free (entry);
      return NULL;
    }

  gint64 size = nuvashalauncher_json_object_get_int (object, "size", 0);
  entry->size = size > 0 ? (guint64) size : 0;
  entry->mtime_usec = nuvashalauncher_json_object_get_int (object, "mtime_usec", 0);

  JsonObject *hashes = nuvashalauncher_json_object_get_object (object, "hashes");
  entry->hash = index_string (hashes, "sha1", "");
  entry->hash512 = index_string (hashes, "sha512", "");
  gint64 fp = nuvashalauncher_json_object_get_int (hashes, "murmur2", 0);
  if (fp > 0 && fp <= G_MAXUINT32)
    entry->murmur2 = (guint32) fp;

  entry->download_url = index_string (object, "download_url", "");
  entry->env_client = index_string (object, "env_client", "required");
  entry->env_server = index_string (object, "env_server", "required");
  entry->project_id = index_string (object, "project_id", "");
  entry->provider = index_string (object, "provider", *entry->project_id ? INDEX_PROVIDER : "");
  entry->local_id = index_string (object, "local_id", "");
  entry->local_version = index_string (object, "local_version", "");
  entry->project_name = index_string (object, "project_name", "");
  entry->icon_url = index_string (object, "icon_url", "");
  entry->description = index_string (object, "description", "");
  entry->authors = index_string (object, "authors", "");
  entry->homepage = index_string (object, "homepage", "");
  entry->license = index_string (object, "license", "");
  entry->update_locked = json_object_get_boolean_member_with_default (
    object, "update_locked", FALSE);
  entry->metadata_checked = json_object_get_boolean_member_with_default (
    object, "metadata_checked", FALSE);
  entry->local_icon_member = index_string (object, "local_icon_member", "");
  {
    const char *raw_icon = json_object_get_string_member_with_default (
      object, "local_icon_path", "");
    if (*raw_icon != '\0' && !g_path_is_absolute (raw_icon) &&
        strstr (raw_icon, "..") == NULL && folder != NULL)
      entry->local_icon_path = g_build_filename (folder, raw_icon, NULL);
    else
      entry->local_icon_path = g_strdup ("");
  }
  entry->version_id = index_string (object, "version_id", "");
  entry->version_name = index_string (object, "version_name", "");
  entry->provided_ids = g_ptr_array_new_with_free_func (g_free);
  entry->required_dependencies = g_ptr_array_new_with_free_func (g_free);
  entry->optional_dependencies = g_ptr_array_new_with_free_func (g_free);
  entry->incompatible_dependencies = g_ptr_array_new_with_free_func (g_free);
  read_dependencies (object, entry);
  return entry;
}

static void
add_string_array (JsonBuilder *builder, const char *name, GPtrArray *values)
{
  if (values == NULL || values->len == 0)
    return;
  json_builder_set_member_name (builder, name);
  json_builder_begin_array (builder);
  for (guint i = 0; i < values->len; i++)
    json_builder_add_string_value (builder, g_ptr_array_index (values, i));
  json_builder_end_array (builder);
}

static void
add_index_string (JsonBuilder *builder, const char *name, const char *value)
{
  if (value && *value)
    {
      json_builder_set_member_name (builder, name);
      json_builder_add_string_value (builder, value);
    }
}

static const char *
portable_icon_path (const char *folder, const char *path)
{
  if (!folder || !path || !*path)
    return NULL;
  gsize len = strlen (folder);
  if (g_str_has_prefix (path, folder) && path[len] == '/' && path[len + 1])
    return path + len + 1;
  if (g_path_is_absolute (path) || strstr (path, ".."))
    return NULL;
  return path;
}

static void
entry_to_builder (JsonBuilder *builder, const char *folder,
                  NuvashaLauncherContentIndexEntry *entry)
{
  json_builder_begin_object (builder);
  json_builder_set_member_name (builder, "size");
  json_builder_add_int_value (builder, (gint64) entry->size);
  json_builder_set_member_name (builder, "mtime_usec");
  json_builder_add_int_value (builder, entry->mtime_usec);
  {
    gboolean has_sha1 = entry->hash != NULL && *entry->hash != '\0';
    gboolean has_sha512 = entry->hash512 != NULL && *entry->hash512 != '\0';
    gboolean has_murmur2 = entry->murmur2 != 0;
    if (has_sha1 || has_sha512 || has_murmur2)
      {
        json_builder_set_member_name (builder, "hashes");
        json_builder_begin_object (builder);
        add_index_string (builder, "sha1", entry->hash);
        add_index_string (builder, "sha512", entry->hash512);
        if (has_murmur2)
          {
            json_builder_set_member_name (builder, "murmur2");
            json_builder_add_int_value (builder, (gint64) entry->murmur2);
          }
        json_builder_end_object (builder);
      }
  }
  add_index_string (builder, "download_url", entry->download_url);
  if (g_strcmp0 (entry->env_client, "required") != 0)
    add_index_string (builder, "env_client", entry->env_client);
  if (g_strcmp0 (entry->env_server, "required") != 0)
    add_index_string (builder, "env_server", entry->env_server);
  {
    const char *prov = (entry->provider != NULL && *entry->provider != '\0')
      ? entry->provider
      : ((entry->project_id != NULL && *entry->project_id != '\0')
           ? INDEX_PROVIDER : NULL);
    add_index_string (builder, "provider", prov);
  }
  add_index_string (builder, "project_id", entry->project_id);
  add_index_string (builder, "local_id", entry->local_id);
  add_index_string (builder, "local_version", entry->local_version);
  add_index_string (builder, "project_name", entry->project_name);
  add_index_string (builder, "description", entry->description);
  add_index_string (builder, "authors", entry->authors);
  add_index_string (builder, "homepage", entry->homepage);
  add_index_string (builder, "license", entry->license);
  if (entry->update_locked)
    {
      json_builder_set_member_name (builder, "update_locked");
      json_builder_add_boolean_value (builder, TRUE);
    }
  add_index_string (builder, "icon_url", entry->icon_url);
  if (entry->metadata_checked)
    {
      json_builder_set_member_name (builder, "metadata_checked");
      json_builder_add_boolean_value (builder, TRUE);
    }
  add_index_string (builder, "local_icon_member", entry->local_icon_member);
  /* Only persist local_icon_path when it lives inside the content folder
   * (stored relatively for portability). Cache paths are ephemeral and
   * re-extracted on demand from local_icon_member. */
  add_index_string (builder, "local_icon_path", portable_icon_path (folder, entry->local_icon_path));
  add_index_string (builder, "version_id", entry->version_id);
  add_index_string (builder, "version_name", entry->version_name);
  add_string_array (builder, "provided_ids", entry->provided_ids);
  add_string_array (builder, "required_dependencies", entry->required_dependencies);
  add_string_array (builder, "optional_dependencies", entry->optional_dependencies);
  add_string_array (builder, "incompatible_dependencies", entry->incompatible_dependencies);
  json_builder_end_object (builder);
}

static char *
map_to_json (const char *folder, GHashTable *map, gsize *length)
{
  g_autoptr (JsonBuilder) builder = json_builder_new ();
  g_autoptr (JsonGenerator) generator = json_generator_new ();
  g_autoptr (JsonNode) root = NULL;
  g_autoptr (GPtrArray) keys = g_hash_table_get_keys_as_ptr_array (map);

  json_builder_begin_object (builder);
  json_builder_set_member_name (builder, "schema_version");
  json_builder_add_int_value (builder, CONTENT_INDEX_SCHEMA_VERSION);
  json_builder_set_member_name (builder, "entries");
  json_builder_begin_object (builder);

  g_ptr_array_sort (keys, nuvashalauncher_str_ptr_compare);

  for (guint i = 0; i < keys->len; i++)
    {
      const char *filename = g_ptr_array_index (keys, i);
      NuvashaLauncherContentIndexEntry *entry = g_hash_table_lookup (map, filename);
      json_builder_set_member_name (builder, filename);
      entry_to_builder (builder, folder, entry);
    }

  json_builder_end_object (builder);
  json_builder_end_object (builder);
  root = json_builder_get_root (builder);
  json_generator_set_pretty (generator, TRUE);
  json_generator_set_indent (generator, 2);
  json_generator_set_root (generator, root);
  return json_generator_to_data (generator, length);
}

static gboolean
write_map_sync (const char *folder, GHashTable *map, GError **error)
{
  g_autofree char *index_path = index_file_path_for_folder (folder);

  if (g_hash_table_size (map) == 0)
    {
      if (g_remove (index_path) != 0 && errno != ENOENT)
        {
          int saved_errno = errno;
          g_set_error (error, NUVASHALAUNCHER_CONTENT_INDEX_ERROR,
                       NUVASHALAUNCHER_CONTENT_INDEX_ERROR_INVALID,
                       "cannot remove content index \"%s\": %s",
                       index_path, g_strerror (saved_errno));
          return FALSE;
        }
      return TRUE;
    }

  if (g_mkdir_with_parents (folder, 0755) != 0)
    {
      int saved_errno = errno;
      g_set_error (error, NUVASHALAUNCHER_CONTENT_INDEX_ERROR,
                   NUVASHALAUNCHER_CONTENT_INDEX_ERROR_INVALID,
                   "cannot create content folder \"%s\": %s",
                   folder, g_strerror (saved_errno));
      return FALSE;
    }

  gsize length = 0;
  g_autofree char *data = map_to_json (folder, map, &length);
  g_autoptr (GError) local_error = NULL;
  if (!nuvashalauncher_fs_replace_contents (index_path, data, (gssize) length,
                                            0644, &local_error))
    {
      g_set_error (error, NUVASHALAUNCHER_CONTENT_INDEX_ERROR,
                   NUVASHALAUNCHER_CONTENT_INDEX_ERROR_INVALID,
                   "cannot write content index \"%s\": %s",
                   index_path, local_error->message);
      return FALSE;
    }

  return TRUE;
}

static gboolean
invalid_count (JsonObject *object, const char *key)
{
  if (object == NULL || !json_object_has_member (object, key))
    return FALSE;
  gint64 value;
  return !nuvashalauncher_json_object_try_get_int (object, key, &value) ||
         json_object_get_double_member (object, key) != (double) value;
}

static gboolean
quarantine_corrupt_index (const char *index_path, const char *reason, GError **error)
{
  g_autofree char *backup = g_strconcat (index_path, ".corrupt", NULL);
  g_message ("Quarantining corrupt content index \"%s\" (%s) to \"%s\"",
             index_path, reason != NULL ? reason : "invalid format", backup);
  if (g_file_test (backup, G_FILE_TEST_EXISTS))
    {
      g_free (backup);
      backup = g_strdup_printf ("%s.corrupt-%" G_GINT64_FORMAT, index_path, g_get_real_time ());
    }
  return nuvashalauncher_fs_rename_new (index_path, backup, error);
}

static gboolean
repair_counts (const char *folder, NuvashaLauncherContentIndexEntry *entry, gboolean fingerprint)
{
  if (strchr (entry->filename, '/') || g_str_equal (entry->filename, ".") ||
      g_str_equal (entry->filename, "..") || !entry->hash || !*entry->hash)
    return FALSE;

  g_autofree char *path = g_build_filename (folder, entry->filename, NULL);
  if (!g_file_test (path, G_FILE_TEST_EXISTS))
    {
      g_autofree char *name = nuvashalauncher_content_disabled_name (entry->filename, FALSE);
      g_free (path);
      path = g_build_filename (folder, name, NULL);
    }
  GStatBuf st;
  g_autoptr (GChecksum) checksum = g_checksum_new (G_CHECKSUM_SHA1);
  if (g_lstat (path, &st) != 0 || !S_ISREG (st.st_mode) ||
      !nuvashalauncher_fs_verify_sha1 (path, entry->hash, -1, checksum, &st))
    return FALSE;
  entry->size = st.st_size;
  entry->mtime_usec = (gint64) st.st_mtim.tv_sec * G_USEC_PER_SEC + st.st_mtim.tv_nsec / 1000;
  return !fingerprint || nuvashalauncher_curseforge_fingerprint_file (path, &entry->murmur2, NULL);
}

static gboolean
read_index_entries (const char *index_path, const char *folder, JsonNode *entries_node,
                    GHashTable *map, GError **error)
{
  JsonObject *entries_obj = json_node_get_object (entries_node);
  JsonObjectIter iter;
  const char *key = NULL;
  JsonNode *val_node = NULL;
  json_object_iter_init (&iter, entries_obj);
  while (json_object_iter_next (&iter, &key, &val_node))
    {
      if (val_node == NULL || !JSON_NODE_HOLDS_OBJECT (val_node))
        {
          if (!quarantine_corrupt_index (index_path, "entry is not an object", error))
            return FALSE;
          g_hash_table_remove_all (map);
          return TRUE;
        }
      JsonObject *record = json_node_get_object (val_node);
      gboolean fingerprint = invalid_count (nuvashalauncher_json_object_get_object (record, "hashes"), "murmur2");
      gboolean invalid = fingerprint || invalid_count (record, "size") || invalid_count (record, "mtime_usec");
      g_autoptr (GError) entry_err = NULL;
      NuvashaLauncherContentIndexEntry *entry =
        entry_from_object (key, folder, json_node_get_object (val_node), &entry_err);
      if (entry == NULL)
        {
          if (!quarantine_corrupt_index (index_path,
                                    entry_err != NULL ? entry_err->message : "invalid entry", error))
            return FALSE;
          g_hash_table_remove_all (map);
          return TRUE;
        }
      if (invalid && !repair_counts (folder, entry, fingerprint))
        {
          entry->needs_rescan = TRUE;
          entry->metadata_checked = FALSE;
          entry->mtime_usec = 0;
          entry->size = 0;
          entry->murmur2 = 0;
        }
      g_hash_table_replace (map, g_strdup (entry->filename), entry);
    }
  return TRUE;
}

static gboolean
load_folder_map_locked (const char *folder,
                        GHashTable **out_map,
                        GError **error)
{
  g_autofree char *index_path = index_file_path_for_folder (folder);
  g_autoptr (GHashTable) map = g_hash_table_new_full (
    g_str_hash, g_str_equal, g_free,
    (GDestroyNotify) nuvashalauncher_content_index_entry_free);

  if (!g_file_test (index_path, G_FILE_TEST_EXISTS))
    {
      *out_map = g_steal_pointer (&map);
      return TRUE;
    }

  {
    g_autofree char *contents = NULL;
    gsize length = 0;
    g_autoptr (GError) local_error = NULL;

    if (!nuvashalauncher_fs_get_contents_within (index_path,
                                                 NUVASHALAUNCHER_FS_MAX_CONTENT_INDEX_SIZE,
                                                 &contents, &length, &local_error))
      {
        g_propagate_error (error, g_steal_pointer (&local_error));
        return FALSE;
      }

    g_autoptr (JsonParser) parser = json_parser_new ();
    if (!json_parser_load_from_data (parser, contents, (gssize) length, &local_error))
      {
        if (!quarantine_corrupt_index (index_path, local_error->message, error))
          return FALSE;
        *out_map = g_steal_pointer (&map);
        return TRUE;
      }

    JsonNode *root = json_parser_get_root (parser);
    if (root == NULL || !JSON_NODE_HOLDS_OBJECT (root))
      {
        if (!quarantine_corrupt_index (index_path, "root is not an object", error))
          return FALSE;
        *out_map = g_steal_pointer (&map);
        return TRUE;
      }

    JsonObject *root_obj = json_node_get_object (root);
    JsonNode *ver = json_object_get_member (root_obj, "schema_version");
    if (ver == NULL || !JSON_NODE_HOLDS_VALUE (ver) ||
        json_node_get_value_type (ver) != G_TYPE_INT64)
      {
        if (!quarantine_corrupt_index (index_path, "missing or invalid schema_version", error))
          return FALSE;
        *out_map = g_steal_pointer (&map);
        return TRUE;
      }

    gint64 schema_ver = json_node_get_int (ver);
    if (schema_ver != CONTENT_INDEX_SCHEMA_VERSION)
      {
        g_message ("%s uses unsupported schema version %" G_GINT64_FORMAT
                   " (supported: %d); leaving file untouched",
                   index_path, schema_ver, CONTENT_INDEX_SCHEMA_VERSION);
        g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                     "Content index uses unsupported schema version %" G_GINT64_FORMAT
                     " (this launcher supports version %d)",
                     schema_ver, CONTENT_INDEX_SCHEMA_VERSION);
        return FALSE;
      }

    JsonNode *entries_node = json_object_get_member (root_obj, "entries");
    if (entries_node == NULL || !JSON_NODE_HOLDS_OBJECT (entries_node))
      {
        if (!quarantine_corrupt_index (index_path, "entries field is not an object", error))
          return FALSE;
        *out_map = g_steal_pointer (&map);
        return TRUE;
      }

    if (!read_index_entries (index_path, folder, entries_node, map, error))
      return FALSE;

    *out_map = g_steal_pointer (&map);
    return TRUE;
  }
}

static GPtrArray *
load_entries_sync (const char *instance_directory, NuvashaLauncherContentType type,
                   GError **error)
{
  g_autofree char *folder = nuvashalauncher_content_folder_path (instance_directory, type);
  g_autoptr (GHashTable) map = NULL;

  g_mutex_lock (&index_io_mutex);
  gboolean ok = load_folder_map_locked (folder, &map, error);
  g_mutex_unlock (&index_io_mutex);

  if (!ok)
    return NULL;

  GPtrArray *entries = g_ptr_array_new_with_free_func (
    (GDestroyNotify) nuvashalauncher_content_index_entry_free);
  GHashTableIter iter;
  gpointer key = NULL;
  gpointer value = NULL;
  g_hash_table_iter_init (&iter, map);
  while (g_hash_table_iter_next (&iter, &key, &value))
    {
      g_hash_table_iter_steal (&iter);
      g_free (key);
      g_ptr_array_add (entries, value);
    }
  return entries;
}

typedef struct {
  char *instance_directory;
  NuvashaLauncherContentType type;
  NuvashaLauncherTaskScope *scope;
} LoadArgs;

static void
load_args_free (LoadArgs *args)
{
  if (args->scope != NULL)
    nuvashalauncher_task_scope_unref (args->scope);
  g_free (args->instance_directory);
  g_free (args);
}

static void
load_thread (GTask *task G_GNUC_UNUSED, gpointer source G_GNUC_UNUSED,
             gpointer task_data,
             GCancellable *cancellable G_GNUC_UNUSED)
{
  LoadArgs *args = task_data;
  g_autoptr (NuvashaLauncherTaskScope) scope = g_steal_pointer (&args->scope);
  g_autoptr (GError) error = NULL;
  GPtrArray *entries = load_entries_sync (args->instance_directory, args->type,
                                          &error);

  if (entries == NULL)
    nuvashalauncher_task_scope_return_error (scope, g_steal_pointer (&error));
  else
    nuvashalauncher_task_scope_return_pointer (scope, entries,
                                               (GDestroyNotify) g_ptr_array_unref);
}

NuvashaLauncherTaskScope *
nuvashalauncher_content_index_load_async (const char *instance_directory,
                                          NuvashaLauncherContentType type,
                                          GAsyncReadyCallback callback, gpointer user_data)
{
  g_autoptr (NuvashaLauncherTaskScope) scope =
    nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
  GTask *task = nuvashalauncher_task_scope_task (scope);
  LoadArgs *args = g_new0 (LoadArgs, 1);

  args->instance_directory = g_strdup (instance_directory);
  args->type = type;
  args->scope = nuvashalauncher_task_scope_ref (scope);
  g_task_set_task_data (task, args, (GDestroyNotify) load_args_free);
  nuvashalauncher_task_run_in_thread (task, load_thread);

  return g_steal_pointer (&scope);
}

GPtrArray *
nuvashalauncher_content_index_load_finish (GAsyncResult *result, GError **error)
{
  g_return_val_if_fail (
    nuvashalauncher_task_result_is_valid (result, NULL),
    NULL);

  return g_task_propagate_pointer (G_TASK (result), error);
}

GPtrArray *
nuvashalauncher_content_index_load_sync (const char *instance_directory,
                                         NuvashaLauncherContentType type,
                                         GError **error)
{
  return load_entries_sync (instance_directory, type, error);
}

gboolean
nuvashalauncher_content_index_apply_batch_sync (const char *instance_directory,
                                                NuvashaLauncherContentType type,
                                                GPtrArray *remove_filenames,
                                                GPtrArray *upsert_entries,
                                                GError **error)
{
  g_return_val_if_fail (instance_directory != NULL, FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  gboolean has_removes = remove_filenames != NULL && remove_filenames->len > 0;
  gboolean has_upserts = upsert_entries != NULL && upsert_entries->len > 0;
  if (!has_removes && !has_upserts)
    return TRUE;

  g_autofree char *folder = nuvashalauncher_content_folder_path (instance_directory, type);
  g_autoptr (GHashTable) map = NULL;
  g_autoptr (GError) local_error = NULL;

  g_mutex_lock (&index_io_mutex);
  if (!load_folder_map_locked (folder, &map, &local_error))
    {
      g_mutex_unlock (&index_io_mutex);
      g_propagate_error (error, g_steal_pointer (&local_error));
      return FALSE;
    }

  if (has_removes)
    {
      for (guint i = 0; i < remove_filenames->len; i++)
        {
          const char *fname = g_ptr_array_index (remove_filenames, i);
          if (fname != NULL && fname[0] != '\0')
            g_hash_table_remove (map, fname);
        }
    }

  if (has_upserts)
    {
      for (guint i = 0; i < upsert_entries->len; i++)
        {
          NuvashaLauncherContentIndexEntry *e = g_ptr_array_index (upsert_entries, i);
          if (e != NULL && e->filename != NULL && e->filename[0] != '\0')
            g_hash_table_replace (map, g_strdup (e->filename), entry_deep_copy (e));
        }
    }

  gboolean ok = write_map_sync (folder, map, error);
  g_mutex_unlock (&index_io_mutex);
  return ok;
}

gboolean
nuvashalauncher_content_index_update_batch_sync (const char *instance_directory,
                                                 NuvashaLauncherContentType type,
                                                 GPtrArray *entries,
                                                 GError **error)
{
  return nuvashalauncher_content_index_apply_batch_sync (
    instance_directory, type, NULL, entries, error);
}

/* ---------------------------------------------------------- *
 * Coalesced, serialized per-folder batch writer
 * ---------------------------------------------------------- */

typedef struct {
  gboolean is_remove;
  char *filename;
  NuvashaLauncherContentIndexEntry *entry;
  NuvashaLauncherTaskScope *scope;
} IndexWriteOp;

static void
index_write_op_free (gpointer data)
{
  IndexWriteOp *op = data;
  if (op == NULL)
    return;
  g_free (op->filename);
  g_clear_pointer (&op->entry, nuvashalauncher_content_index_entry_free);
  g_clear_pointer (&op->scope, nuvashalauncher_task_scope_unref);
  g_free (op);
}

typedef struct {
  char *folder;
  GPtrArray *pending; /* IndexWriteOp* */
  guint idle_id;
  gboolean in_flight;
} FolderWriteQueue;

typedef struct {
  FolderWriteQueue *queue;
  char *folder;
  GPtrArray *batch; /* IndexWriteOp* */
} BatchRun;

static GHashTable *folder_queues; /* folder -> FolderWriteQueue* (main thread only) */

static void
folder_write_queue_free (gpointer data)
{
  FolderWriteQueue *queue = data;
  if (queue == NULL)
    return;
  g_clear_handle_id (&queue->idle_id, g_source_remove);
  g_clear_pointer (&queue->pending, g_ptr_array_unref);
  g_free (queue->folder);
  g_free (queue);
}

static void
batch_run_free (gpointer data)
{
  BatchRun *run = data;
  if (run == NULL)
    return;
  g_free (run->folder);
  g_clear_pointer (&run->batch, g_ptr_array_unref);
  g_free (run);
}

static gboolean folder_queue_flush_idle (gpointer user_data);

static void
folder_batch_write_thread (GTask *task, gpointer source G_GNUC_UNUSED,
                           gpointer task_data, GCancellable *cancellable G_GNUC_UNUSED)
{
  BatchRun *run = task_data;
  g_autoptr (GHashTable) map = NULL;
  g_autoptr (GError) error = NULL;

  g_mutex_lock (&index_io_mutex);
  if (!load_folder_map_locked (run->folder, &map, &error))
    {
      g_mutex_unlock (&index_io_mutex);
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  for (guint i = 0; i < run->batch->len; i++)
    {
      IndexWriteOp *op = g_ptr_array_index (run->batch, i);
      if (op->is_remove)
        g_hash_table_remove (map, op->filename);
      else if (op->entry != NULL && op->entry->filename != NULL)
        g_hash_table_replace (map, g_strdup (op->filename),
                              g_steal_pointer (&op->entry));
    }

  write_map_sync (run->folder, map, &error);
  g_mutex_unlock (&index_io_mutex);

  if (error != NULL)
    g_task_return_error (task, g_steal_pointer (&error));
  else
    g_task_return_boolean (task, TRUE);
}

static void
folder_batch_write_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                          gpointer user_data)
{
  BatchRun *run = user_data;
  FolderWriteQueue *queue = run->queue;

  g_autoptr (GError) error = NULL;

  g_task_propagate_boolean (G_TASK (result), &error);

  for (guint i = 0; i < run->batch->len; i++)
    {
      IndexWriteOp *op = g_ptr_array_index (run->batch, i);
      if (error != NULL)
        {
          if (!nuvashalauncher_task_scope_return_error_if_cancelled (op->scope))
            nuvashalauncher_task_scope_return_error (op->scope, g_error_copy (error));
        }
      else
        nuvashalauncher_task_scope_return_boolean (op->scope, TRUE);
    }

  queue->in_flight = FALSE;
  if (queue->pending->len > 0)
    {
      if (queue->idle_id == 0)
        queue->idle_id = g_idle_add (folder_queue_flush_idle, queue);
    }
  else if (folder_queues != NULL)
    {
      g_hash_table_remove (folder_queues, queue->folder);
    }
}

static gboolean
folder_queue_flush_idle (gpointer user_data)
{
  FolderWriteQueue *queue = user_data;
  queue->idle_id = 0;

  if (queue->in_flight)
    return G_SOURCE_REMOVE;

  GPtrArray *batch = g_ptr_array_new_with_free_func (index_write_op_free);
  for (guint i = 0; i < queue->pending->len; i++)
    {
      IndexWriteOp *op = g_ptr_array_index (queue->pending, i);
      g_ptr_array_index (queue->pending, i) = NULL;
      if (nuvashalauncher_task_scope_return_error_if_cancelled (op->scope))
        index_write_op_free (op);
      else
        g_ptr_array_add (batch, op);
    }
  g_ptr_array_set_size (queue->pending, 0);

  if (batch->len == 0)
    {
      g_ptr_array_unref (batch);
      if (folder_queues != NULL)
        g_hash_table_remove (folder_queues, queue->folder);
      return G_SOURCE_REMOVE;
    }

  queue->in_flight = TRUE;
  BatchRun *run = g_new0 (BatchRun, 1);
  run->queue = queue;
  run->folder = g_strdup (queue->folder);
  run->batch = batch;

  nuvashalauncher_task_scope_run_worker (
    nuvashalauncher_task_scope_new (NULL, NULL, folder_batch_write_ready, run),
    folder_batch_write_thread, run, batch_run_free);
  return G_SOURCE_REMOVE;
}

static NuvashaLauncherTaskScope *
enqueue_index_op (const char *instance_directory, NuvashaLauncherContentType type,
                  gboolean is_remove, const char *filename,
                  const NuvashaLauncherContentIndexEntry *entry,
                  GAsyncReadyCallback callback, gpointer user_data)
{
  g_autoptr (NuvashaLauncherTaskScope) scope =
    nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
  nuvashalauncher_task_scope_set_check_cancellable (scope, FALSE);

  g_autofree char *folder = nuvashalauncher_content_folder_path (instance_directory, type);

  if (folder_queues == NULL)
    folder_queues = g_hash_table_new_full (g_str_hash, g_str_equal,
                                           g_free, folder_write_queue_free);

  FolderWriteQueue *queue = g_hash_table_lookup (folder_queues, folder);
  if (queue == NULL)
    {
      queue = g_new0 (FolderWriteQueue, 1);
      queue->folder = g_strdup (folder);
      queue->pending = g_ptr_array_new_with_free_func (index_write_op_free);
      g_hash_table_insert (folder_queues, g_strdup (folder), queue);
    }

  IndexWriteOp *op = g_new0 (IndexWriteOp, 1);
  op->is_remove = is_remove;
  op->filename = g_strdup (filename);
  op->entry = entry != NULL ? entry_deep_copy (entry) : NULL;
  op->scope = nuvashalauncher_task_scope_ref (scope);
  g_ptr_array_add (queue->pending, op);

  if (!queue->in_flight && queue->idle_id == 0)
    queue->idle_id = g_idle_add (folder_queue_flush_idle, queue);

  return g_steal_pointer (&scope);
}

NuvashaLauncherTaskScope *
nuvashalauncher_content_index_update_async (const char *instance_directory,
                                            NuvashaLauncherContentType type,
                                            NuvashaLauncherContentIndexEntry *entry,
                                            GAsyncReadyCallback callback,
                                            gpointer user_data)
{
  g_return_val_if_fail (entry != NULL, NULL);

  return enqueue_index_op (instance_directory, type, FALSE, entry->filename,
                           entry, callback, user_data);
}

NuvashaLauncherTaskScope *
nuvashalauncher_content_index_remove_async (const char *instance_directory,
                                            NuvashaLauncherContentType type,
                                            const char *filename,
                                            GAsyncReadyCallback callback,
                                            gpointer user_data)
{
  g_return_val_if_fail (filename != NULL, NULL);

  return enqueue_index_op (instance_directory, type, TRUE, filename,
                           NULL, callback, user_data);
}

gboolean
nuvashalauncher_content_index_modify_finish (GAsyncResult *result, GError **error)
{
  g_return_val_if_fail (G_IS_TASK (result), FALSE);
  return g_task_propagate_boolean (G_TASK (result), error);
}

gint64
nuvashalauncher_content_index_numeric_id (const char *text)
{
  if (text == NULL)
    return 0;
  char *end = NULL;
  gint64 id = g_ascii_strtoll (text, &end, 10);
  return id > 0 && *end == '\0' ? id : 0;
}
