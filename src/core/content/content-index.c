/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "content-index.h"
#include "util/task.h"
#include "util/fs.h"
#include "content-files.h"

#include <errno.h>
#include <glib/gstdio.h>
#include <json-glib/json-glib.h>

#define INDEX_FILENAME ".index.json"
#define INDEX_PROVIDER "Modrinth"
#define CONTENT_INDEX_SCHEMA_VERSION 1

static GMutex index_io_mutex;

static char *
index_file_path_for_folder (const char *folder)
{
  return g_build_filename (folder, INDEX_FILENAME, NULL);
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

static NuvashaLauncherContentIndexEntry *
entry_deep_copy (const NuvashaLauncherContentIndexEntry *src)
{
  NuvashaLauncherContentIndexEntry *copy = g_new0 (NuvashaLauncherContentIndexEntry, 1);

  copy->filename = g_strdup (src->filename);
  copy->size = src->size;
  copy->mtime_usec = src->mtime_usec;
  copy->hash = g_strdup (src->hash);
  copy->hash512 = g_strdup (src->hash512);
  copy->download_url = g_strdup (src->download_url);
  copy->env_client = g_strdup (src->env_client);
  copy->env_server = g_strdup (src->env_server);
  copy->provider = g_strdup (src->provider);
  copy->project_id = g_strdup (src->project_id);
  copy->local_id = g_strdup (src->local_id);
  copy->local_version = g_strdup (src->local_version);
  copy->project_name = g_strdup (src->project_name);
  copy->description = g_strdup (src->description);
  copy->authors = g_strdup (src->authors);
  copy->homepage = g_strdup (src->homepage);
  copy->license = g_strdup (src->license);
  copy->update_locked = src->update_locked;
  copy->murmur2 = src->murmur2;
  copy->icon_url = g_strdup (src->icon_url);
  copy->metadata_checked = src->metadata_checked;
  copy->local_icon_member = g_strdup (src->local_icon_member);
  copy->local_icon_path = g_strdup (src->local_icon_path);
  copy->version_id = g_strdup (src->version_id);
  copy->version_name = g_strdup (src->version_name);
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

  g_free (entry->filename);
  g_free (entry->hash);
  g_free (entry->hash512);
  g_free (entry->download_url);
  g_free (entry->env_client);
  g_free (entry->env_server);
  g_free (entry->provider);
  g_free (entry->project_id);
  g_free (entry->local_id);
  g_free (entry->local_version);
  g_free (entry->project_name);
  g_free (entry->description);
  g_free (entry->authors);
  g_free (entry->homepage);
  g_free (entry->license);
  g_free (entry->icon_url);
  g_free (entry->local_icon_member);
  g_free (entry->local_icon_path);
  g_free (entry->version_id);
  g_free (entry->version_name);
  g_clear_pointer (&entry->provided_ids, g_ptr_array_unref);
  g_clear_pointer (&entry->required_dependencies, g_ptr_array_unref);
  g_clear_pointer (&entry->optional_dependencies, g_ptr_array_unref);
  g_clear_pointer (&entry->incompatible_dependencies, g_ptr_array_unref);
  g_free (entry);
}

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

  {
    JsonNode *node = json_object_get_member (object, "size");
    if (node != NULL && JSON_NODE_HOLDS_VALUE (node) &&
        json_node_get_value_type (node) == G_TYPE_INT64)
      {
        gint64 val = json_node_get_int (node);
        if (val >= 0)
          entry->size = (guint64) val;
      }
    node = json_object_get_member (object, "mtime_usec");
    if (node != NULL && JSON_NODE_HOLDS_VALUE (node) &&
        json_node_get_value_type (node) == G_TYPE_INT64)
      entry->mtime_usec = json_node_get_int (node);

    JsonNode *hashes_node = json_object_get_member (object, "hashes");
    if (hashes_node != NULL && JSON_NODE_HOLDS_OBJECT (hashes_node))
      {
        JsonObject *hashes = json_node_get_object (hashes_node);
        entry->hash = g_strdup (json_object_get_string_member_with_default (
          hashes, "sha1", ""));
        entry->hash512 = g_strdup (json_object_get_string_member_with_default (
          hashes, "sha512", ""));
        node = json_object_get_member (hashes, "murmur2");
        if (node != NULL && JSON_NODE_HOLDS_VALUE (node) &&
            json_node_get_value_type (node) == G_TYPE_INT64)
          {
            gint64 fp = json_node_get_int (node);
            if (fp > 0 && fp <= G_MAXUINT32)
              entry->murmur2 = (guint32) fp;
          }
      }
    else
      {
        entry->hash = g_strdup ("");
        entry->hash512 = g_strdup ("");
      }
  }
  entry->download_url = g_strdup (json_object_get_string_member_with_default (
    object, "download_url", ""));
  entry->env_client = g_strdup (json_object_get_string_member_with_default (
    object, "env_client", "required"));
  if (entry->env_client == NULL || *entry->env_client == '\0')
    {
      g_free (entry->env_client);
      entry->env_client = g_strdup ("required");
    }
  entry->env_server = g_strdup (json_object_get_string_member_with_default (
    object, "env_server", "required"));
  if (entry->env_server == NULL || *entry->env_server == '\0')
    {
      g_free (entry->env_server);
      entry->env_server = g_strdup ("required");
    }
  entry->project_id = g_strdup (json_object_get_string_member_with_default (
    object, "project_id", ""));
  {
    const char *prov = json_object_get_string_member_with_default (object, "provider", "");
    if (*prov != '\0')
      entry->provider = g_strdup (prov);
    else if (entry->project_id != NULL && *entry->project_id != '\0')
      entry->provider = g_strdup (INDEX_PROVIDER);
    else
      entry->provider = g_strdup ("");
  }
  entry->local_id = g_strdup (json_object_get_string_member_with_default (
    object, "local_id", ""));
  entry->local_version = g_strdup (json_object_get_string_member_with_default (
    object, "local_version", ""));
  entry->project_name = g_strdup (json_object_get_string_member_with_default (
    object, "project_name", ""));
  entry->icon_url = g_strdup (json_object_get_string_member_with_default (
    object, "icon_url", ""));
  entry->description = g_strdup (json_object_get_string_member_with_default (
    object, "description", ""));
  entry->authors = g_strdup (json_object_get_string_member_with_default (
    object, "authors", ""));
  entry->homepage = g_strdup (json_object_get_string_member_with_default (
    object, "homepage", ""));
  entry->license = g_strdup (json_object_get_string_member_with_default (
    object, "license", ""));
  entry->update_locked = json_object_get_boolean_member_with_default (
    object, "update_locked", FALSE);
  entry->metadata_checked = json_object_get_boolean_member_with_default (
    object, "metadata_checked", FALSE);
  entry->local_icon_member = g_strdup (
    json_object_get_string_member_with_default (object, "local_icon_member", ""));
  {
    const char *raw_icon = json_object_get_string_member_with_default (
      object, "local_icon_path", "");
    if (*raw_icon != '\0' && !g_path_is_absolute (raw_icon) &&
        strstr (raw_icon, "..") == NULL && folder != NULL)
      entry->local_icon_path = g_build_filename (folder, raw_icon, NULL);
    else
      entry->local_icon_path = g_strdup (raw_icon);
  }
  entry->version_id = g_strdup (json_object_get_string_member_with_default (
    object, "version_id", ""));
  entry->version_name = g_strdup (json_object_get_string_member_with_default (
    object, "version_name", ""));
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
entry_to_builder (JsonBuilder *builder, const char *folder,
                  NuvashaLauncherContentIndexEntry *entry)
{
  json_builder_begin_object (builder);
#define ADD_OPT_STRING(name, value) \
  G_STMT_START { \
    const char *_v = (value); \
    if (_v != NULL && *_v != '\0') \
      { \
        json_builder_set_member_name (builder, name); \
        json_builder_add_string_value (builder, _v); \
      } \
  } G_STMT_END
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
        ADD_OPT_STRING ("sha1", entry->hash);
        ADD_OPT_STRING ("sha512", entry->hash512);
        if (has_murmur2)
          {
            json_builder_set_member_name (builder, "murmur2");
            json_builder_add_int_value (builder, (gint64) entry->murmur2);
          }
        json_builder_end_object (builder);
      }
  }
  ADD_OPT_STRING ("download_url", entry->download_url);
  if (entry->env_client != NULL && *entry->env_client != '\0' &&
      g_strcmp0 (entry->env_client, "required") != 0)
    ADD_OPT_STRING ("env_client", entry->env_client);
  if (entry->env_server != NULL && *entry->env_server != '\0' &&
      g_strcmp0 (entry->env_server, "required") != 0)
    ADD_OPT_STRING ("env_server", entry->env_server);
  {
    const char *prov = (entry->provider != NULL && *entry->provider != '\0')
      ? entry->provider
      : ((entry->project_id != NULL && *entry->project_id != '\0')
           ? INDEX_PROVIDER : NULL);
    ADD_OPT_STRING ("provider", prov);
  }
  ADD_OPT_STRING ("project_id", entry->project_id);
  ADD_OPT_STRING ("local_id", entry->local_id);
  ADD_OPT_STRING ("local_version", entry->local_version);
  ADD_OPT_STRING ("project_name", entry->project_name);
  ADD_OPT_STRING ("description", entry->description);
  ADD_OPT_STRING ("authors", entry->authors);
  ADD_OPT_STRING ("homepage", entry->homepage);
  ADD_OPT_STRING ("license", entry->license);
  if (entry->update_locked)
    {
      json_builder_set_member_name (builder, "update_locked");
      json_builder_add_boolean_value (builder, TRUE);
    }
  ADD_OPT_STRING ("icon_url", entry->icon_url);
  if (entry->metadata_checked)
    {
      json_builder_set_member_name (builder, "metadata_checked");
      json_builder_add_boolean_value (builder, TRUE);
    }
  ADD_OPT_STRING ("local_icon_member", entry->local_icon_member);
  /* Only persist local_icon_path when it lives inside the content folder
   * (stored relatively for portability). Cache paths are ephemeral and
   * re-extracted on demand from local_icon_member. */
  if (entry->local_icon_path != NULL && *entry->local_icon_path != '\0' && folder != NULL)
    {
      gsize flen = strlen (folder);
      if (strncmp (entry->local_icon_path, folder, flen) == 0 &&
          entry->local_icon_path[flen] == '/' && entry->local_icon_path[flen + 1] != '\0')
        ADD_OPT_STRING ("local_icon_path", entry->local_icon_path + flen + 1);
      else if (!g_path_is_absolute (entry->local_icon_path) &&
               strstr (entry->local_icon_path, "..") == NULL)
        ADD_OPT_STRING ("local_icon_path", entry->local_icon_path);
    }
  ADD_OPT_STRING ("version_id", entry->version_id);
  ADD_OPT_STRING ("version_name", entry->version_name);
#undef ADD_OPT_STRING
  add_string_array (builder, "provided_ids", entry->provided_ids);
  add_string_array (builder, "required_dependencies", entry->required_dependencies);
  add_string_array (builder, "optional_dependencies", entry->optional_dependencies);
  add_string_array (builder, "incompatible_dependencies", entry->incompatible_dependencies);
  json_builder_end_object (builder);
}

static gint
compare_filenames (gconstpointer a, gconstpointer b)
{
  const char *sa = *(const char *const *) a;
  const char *sb = *(const char *const *) b;
  return g_strcmp0 (sa, sb);
}

static char *
map_to_json (const char *folder, GHashTable *map, gsize *length)
{
  g_autoptr (JsonBuilder) builder = json_builder_new ();
  g_autoptr (JsonGenerator) generator = json_generator_new ();
  g_autoptr (JsonNode) root = NULL;
  g_autoptr (GPtrArray) keys = g_ptr_array_new ();

  json_builder_begin_object (builder);
  json_builder_set_member_name (builder, "schema_version");
  json_builder_add_int_value (builder, CONTENT_INDEX_SCHEMA_VERSION);
  json_builder_set_member_name (builder, "entries");
  json_builder_begin_object (builder);

  GHashTableIter iter;
  gpointer key = NULL;
  gpointer value = NULL;
  g_hash_table_iter_init (&iter, map);
  while (g_hash_table_iter_next (&iter, &key, &value))
    {
      if (key != NULL && value != NULL)
        g_ptr_array_add (keys, key);
    }
  g_ptr_array_sort (keys, compare_filenames);

  for (guint i = 0; i < keys->len; i++)
    {
      const char *filename = g_ptr_array_index (keys, i);
      NuvashaLauncherContentIndexEntry *entry = g_hash_table_lookup (map, filename);
      if (entry == NULL)
        continue;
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
  if (!g_file_set_contents_full (index_path, data, (gssize) length,
                                 G_FILE_SET_CONTENTS_CONSISTENT, 0644,
                                 &local_error))
    {
      g_set_error (error, NUVASHALAUNCHER_CONTENT_INDEX_ERROR,
                   NUVASHALAUNCHER_CONTENT_INDEX_ERROR_INVALID,
                   "cannot write content index \"%s\": %s",
                   index_path, local_error->message);
      return FALSE;
    }

  return TRUE;
}

static void
quarantine_corrupt_index (const char *index_path, const char *reason)
{
  g_autofree char *backup = g_strconcat (index_path, ".corrupt", NULL);
  g_message ("Quarantining corrupt content index \"%s\" (%s) to \"%s\"",
             index_path, reason != NULL ? reason : "invalid format", backup);
  g_remove (backup);
  if (g_rename (index_path, backup) != 0)
    g_remove (index_path);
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
        quarantine_corrupt_index (index_path, local_error->message);
        *out_map = g_steal_pointer (&map);
        return TRUE;
      }

    JsonNode *root = json_parser_get_root (parser);
    if (root == NULL || !JSON_NODE_HOLDS_OBJECT (root))
      {
        quarantine_corrupt_index (index_path, "root is not an object");
        *out_map = g_steal_pointer (&map);
        return TRUE;
      }

    JsonObject *root_obj = json_node_get_object (root);
    JsonNode *ver = json_object_get_member (root_obj, "schema_version");
    if (ver == NULL || !JSON_NODE_HOLDS_VALUE (ver) ||
        json_node_get_value_type (ver) != G_TYPE_INT64 ||
        json_node_get_int (ver) != CONTENT_INDEX_SCHEMA_VERSION)
      {
        quarantine_corrupt_index (index_path, "unsupported schema_version");
        *out_map = g_steal_pointer (&map);
        return TRUE;
      }

    JsonNode *entries_node = json_object_get_member (root_obj, "entries");
    if (entries_node == NULL || !JSON_NODE_HOLDS_OBJECT (entries_node))
      {
        quarantine_corrupt_index (index_path, "entries field is not an object");
        *out_map = g_steal_pointer (&map);
        return TRUE;
      }

    JsonObject *entries_obj = json_node_get_object (entries_node);
    JsonObjectIter iter;
    const char *key = NULL;
    JsonNode *val_node = NULL;
    json_object_iter_init (&iter, entries_obj);
    while (json_object_iter_next (&iter, &key, &val_node))
      {
        if (val_node == NULL || !JSON_NODE_HOLDS_OBJECT (val_node))
          {
            quarantine_corrupt_index (index_path, "entry is not an object");
            g_hash_table_remove_all (map);
            *out_map = g_steal_pointer (&map);
            return TRUE;
          }
        g_autoptr (GError) entry_err = NULL;
        NuvashaLauncherContentIndexEntry *entry =
          entry_from_object (key, folder, json_node_get_object (val_node), &entry_err);
        if (entry == NULL)
          {
            quarantine_corrupt_index (index_path,
                                      entry_err != NULL ? entry_err->message : "invalid entry");
            g_hash_table_remove_all (map);
            *out_map = g_steal_pointer (&map);
            return TRUE;
          }
        g_hash_table_replace (map, g_strdup (entry->filename), entry);
      }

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
  g_task_run_in_thread (task, load_thread);

  return g_steal_pointer (&scope);
}

GPtrArray *
nuvashalauncher_content_index_load_finish (GAsyncResult *result, GError **error)
{
  g_return_val_if_fail (
    nuvashalauncher_task_result_is_valid (result, "nuvashalauncher-task-scope"),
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
  GError *error;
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
  g_clear_error (&run->error);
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
      run->error = g_error_copy (error);
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  for (guint i = 0; i < run->batch->len; i++)
    {
      IndexWriteOp *op = g_ptr_array_index (run->batch, i);
      if (op->is_remove)
        g_hash_table_remove (map, op->filename);
      else if (op->entry != NULL && op->entry->filename != NULL)
        g_hash_table_replace (map, g_strdup (op->entry->filename),
                              entry_deep_copy (op->entry));
    }

  write_map_sync (run->folder, map, &error);
  g_mutex_unlock (&index_io_mutex);

  if (error != NULL)
    run->error = g_steal_pointer (&error);
  g_task_return_boolean (task, run->error == NULL);
}

static void
folder_batch_write_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                          gpointer user_data)
{
  BatchRun *run = user_data;
  FolderWriteQueue *queue = run->queue;

  g_task_propagate_boolean (G_TASK (result), NULL);

  for (guint i = 0; i < run->batch->len; i++)
    {
      IndexWriteOp *op = g_ptr_array_index (run->batch, i);
      if (run->error != NULL)
        {
          if (!nuvashalauncher_task_scope_return_error_if_cancelled (op->scope))
            nuvashalauncher_task_scope_return_error (op->scope, g_error_copy (run->error));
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

  g_autoptr (GTask) task = g_task_new (NULL, NULL, folder_batch_write_ready, run);
  g_task_set_task_data (task, run, batch_run_free);
  g_task_run_in_thread (task, folder_batch_write_thread);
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
