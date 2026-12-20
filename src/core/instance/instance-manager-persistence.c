/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Loading and saving instances.json. */
#include "instance-manager-private.h"
#include "modpack/modpack.h"
#include "util/i18n.h"
#include "util/fs.h"
#include <glib/gstdio.h>
#include <json-glib/json-glib.h>
#include <string.h>

#define INSTANCES_FORMAT_VERSION 2
#define CORRUPT_SUFFIX ".corrupt"
#define SAVE_DEBOUNCE_MS 200

static char *
build_metadata_json (NuvashaLauncherInstanceManager *self, GError **error)
{
  g_autoptr (JsonBuilder) builder = json_builder_new ();
  guint n_items = g_list_model_get_n_items (G_LIST_MODEL (self->instances));

  json_builder_begin_object (builder);

  json_builder_set_member_name (builder, "version");
  json_builder_add_int_value (builder, INSTANCES_FORMAT_VERSION);

  json_builder_set_member_name (builder, "instances");
  json_builder_begin_array (builder);

  for (guint i = 0; i < n_items; i++)
    {
      g_autoptr (NuvashaLauncherInstance) instance =
        g_list_model_get_item (G_LIST_MODEL (self->instances), i);

      if (!nuvashalauncher_instance_validate (instance, error))
        return NULL;

      /* The builder takes ownership of the node. */
      json_builder_add_value (builder, nuvashalauncher_instance_to_json (instance));
    }

  json_builder_end_array (builder);
  json_builder_end_object (builder);

  g_autoptr (JsonNode) root = json_builder_get_root (builder);
  g_autoptr (JsonGenerator) generator = json_generator_new ();

  json_generator_set_pretty (generator, TRUE);
  json_generator_set_root (generator, root);

  return json_generator_to_data (generator, NULL);
}

static gboolean
write_metadata_disk (NuvashaLauncherInstanceManager *self,
                     const char                     *data_dir,
                     const char                     *metadata_path,
                     const char                     *json,
                     guint64                         generation,
                     GError                        **error)
{
  g_autoptr (GError) directory_error = NULL;
  g_autoptr (GError) local_error = NULL;

  g_mutex_lock (&self->save_io_mutex);

  /* Skip stale deferred writes superseded by a newer save. */
  if (generation != 0 && generation < self->save_generation)
    {
      g_mutex_unlock (&self->save_io_mutex);
      return TRUE;
    }

  if (!nuvashalauncher_fs_make_directory (data_dir, 0700, &directory_error))
    {
      g_mutex_unlock (&self->save_io_mutex);
      g_set_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                   NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_IO,
                   "cannot create \"%s\": %s",
                   data_dir, directory_error->message);
      return FALSE;
    }

  /* The data goes to a temporary file in the same directory, is flushed
   * and fsynced and then renamed over instances.json, so a save that
   * fails or is interrupted can never leave a half written file. */
  if (!nuvashalauncher_fs_replace_contents (metadata_path, json, -1, 0600,
                                            &local_error))
    {
      g_mutex_unlock (&self->save_io_mutex);
      g_prefix_error (&local_error, "cannot save \"%s\": ", metadata_path);
      g_propagate_error (error, g_steal_pointer (&local_error));
      return FALSE;
    }

  g_mutex_unlock (&self->save_io_mutex);
  return TRUE;
}

typedef struct {
  char *data_dir;
  char *metadata_path;
  char *json;
  guint64 generation;
} DeferredSaveData;

static void
deferred_save_data_free (gpointer ptr)
{
  DeferredSaveData *data = ptr;

  if (data == NULL)
    return;
  g_free (data->data_dir);
  g_free (data->metadata_path);
  g_free (data->json);
  g_free (data);
}

static void start_deferred_save_write (NuvashaLauncherInstanceManager *self);

static void
complete_save_flush_tasks (NuvashaLauncherInstanceManager *self, const GError *error)
{
  if (self->flush_tasks == NULL || self->flush_tasks->len == 0)
    return;

  g_autoptr (GPtrArray) tasks = g_steal_pointer (&self->flush_tasks);
  for (guint i = 0; i < tasks->len; i++)
    {
      GTask *task = g_ptr_array_index (tasks, i);
      if (error != NULL)
        g_task_return_error (task, g_error_copy (error));
      else
        g_task_return_boolean (task, TRUE);
    }
}

static void
notify_saves_idle_if_done (NuvashaLauncherInstanceManager *self)
{
  if (nuvashalauncher_instance_manager_has_pending_saves (self))
    return;

  complete_save_flush_tasks (self, NULL);
  g_signal_emit (
    self,
    nuvashalauncher_instance_manager_signals[NUVASHALAUNCHER_INSTANCE_MANAGER_SIGNAL_SAVES_IDLE],
    0);
}

static void
deferred_save_worker (GTask        *task,
                      gpointer      source_object,
                      gpointer      task_data,
                      GCancellable *cancellable G_GNUC_UNUSED)
{
  NuvashaLauncherInstanceManager *self = NUVASHALAUNCHER_INSTANCE_MANAGER (source_object);
  DeferredSaveData *data = task_data;
  GError *error = NULL;

  if (!write_metadata_disk (self, data->data_dir, data->metadata_path,
                            data->json, data->generation, &error))
    {
      g_task_return_error (task, error);
      return;
    }

  g_task_return_boolean (task, TRUE);
}

static void
on_deferred_write_done (GObject      *source,
                        GAsyncResult *result,
                        gpointer      user_data G_GNUC_UNUSED)
{
  NuvashaLauncherInstanceManager *self = NUVASHALAUNCHER_INSTANCE_MANAGER (source);
  g_autoptr (GError) error = NULL;

  if (!g_task_propagate_boolean (G_TASK (result), &error) && error != NULL)
    {
      g_warning ("%s", error->message);
      self->save_dirty = TRUE;
    }

  self->save_in_flight = FALSE;

  if (self->save_dirty &&
      (self->save_debounce_source == 0 ||
       (self->flush_tasks != NULL && self->flush_tasks->len > 0)))
    {
      g_clear_handle_id (&self->save_debounce_source, g_source_remove);
      start_deferred_save_write (self);
      return;
    }

  if (self->save_debounce_source == 0 && !self->save_dirty)
    {
      if (error != NULL)
        complete_save_flush_tasks (self, error);
      notify_saves_idle_if_done (self);
    }
}

static void
start_deferred_save_write (NuvashaLauncherInstanceManager *self)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *json = NULL;

  if (self->save_in_flight || !self->save_dirty || self->instances == NULL)
    return;

  json = build_metadata_json (self, &error);
  self->save_dirty = FALSE;

  if (json == NULL)
    {
      if (error != NULL)
        g_warning ("cannot serialize instances.json: %s", error->message);
      complete_save_flush_tasks (self, error);
      notify_saves_idle_if_done (self);
      return;
    }

  self->save_in_flight = TRUE;

  DeferredSaveData *data = g_new0 (DeferredSaveData, 1);
  data->data_dir = g_strdup (self->data_dir);
  data->metadata_path = g_strdup (self->metadata_path);
  data->json = g_steal_pointer (&json);
  g_mutex_lock (&self->save_io_mutex);
  data->generation = ++self->save_generation;
  g_mutex_unlock (&self->save_io_mutex);

  g_autoptr (GTask) task = g_task_new (self, NULL, on_deferred_write_done, NULL);
  g_task_set_task_data (task, data, deferred_save_data_free);
  g_task_run_in_thread (task, deferred_save_worker);
}

static gboolean
on_save_debounce_timeout (gpointer user_data)
{
  NuvashaLauncherInstanceManager *self = NUVASHALAUNCHER_INSTANCE_MANAGER (user_data);

  self->save_debounce_source = 0;
  start_deferred_save_write (self);
  return G_SOURCE_REMOVE;
}

void
nuvashalauncher_instance_manager_set_deferred_save (NuvashaLauncherInstanceManager *self,
                                                    gboolean                        deferred)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (self));

  self->deferred_save = deferred;
}

gboolean
nuvashalauncher_instance_manager_has_pending_saves (NuvashaLauncherInstanceManager *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (self), FALSE);

  return self->save_debounce_source != 0 || self->save_in_flight || self->save_dirty;
}

void
nuvashalauncher_instance_manager_flush_async (NuvashaLauncherInstanceManager *self,
                                              GCancellable                   *cancellable,
                                              GAsyncReadyCallback             callback,
                                              gpointer                        user_data)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (self));

  g_autoptr (GTask) task = g_task_new (self, cancellable, callback, user_data);

  if (!nuvashalauncher_instance_manager_has_pending_saves (self))
    {
      g_task_return_boolean (task, TRUE);
      return;
    }

  g_clear_handle_id (&self->save_debounce_source, g_source_remove);

  if (self->flush_tasks == NULL)
    self->flush_tasks = g_ptr_array_new_with_free_func (g_object_unref);
  g_ptr_array_add (self->flush_tasks, g_steal_pointer (&task));

  if (!self->save_in_flight)
    {
      if (self->save_dirty)
        start_deferred_save_write (self);
      else
        notify_saves_idle_if_done (self);
    }
}

gboolean
nuvashalauncher_instance_manager_flush_finish (NuvashaLauncherInstanceManager  *self,
                                               GAsyncResult                    *result,
                                               GError                         **error)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (self), FALSE);
  g_return_val_if_fail (g_task_is_valid (result, self), FALSE);

  return g_task_propagate_boolean (G_TASK (result), error);
}

gboolean
instance_manager_flush_sync (NuvashaLauncherInstanceManager *self,
                             GError **error)
{
  g_clear_handle_id (&self->save_debounce_source, g_source_remove);

  if ((!self->save_dirty && !self->save_in_flight) || self->instances == NULL)
    return TRUE;

  g_autofree char *json = build_metadata_json (self, error);
  if (json == NULL)
    return FALSE;

  g_mutex_lock (&self->save_io_mutex);
  guint64 gen = ++self->save_generation;
  g_mutex_unlock (&self->save_io_mutex);

  if (!write_metadata_disk (self, self->data_dir, self->metadata_path,
                            json, gen, error))
    return FALSE;

  self->save_dirty = FALSE;
  return TRUE;
}

void
instance_manager_dispose_saves (NuvashaLauncherInstanceManager *self)
{
  g_autoptr (GError) error = NULL;

  g_clear_handle_id (&self->save_debounce_source, g_source_remove);

  if (self->save_dirty && self->instances != NULL)
    {
      if (!instance_manager_flush_sync (self, &error) && error != NULL)
        g_warning ("cannot flush pending instance saves on exit: %s", error->message);
    }

  complete_save_flush_tasks (self, error);
  g_clear_pointer (&self->flush_tasks, g_ptr_array_unref);
}

gboolean
nuvashalauncher_instance_manager_save (NuvashaLauncherInstanceManager *self, GError **error)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (self), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  if (self->deferred_save)
    {
      self->save_dirty = TRUE;
      g_clear_handle_id (&self->save_debounce_source, g_source_remove);
      self->save_debounce_source = g_timeout_add (SAVE_DEBOUNCE_MS,
                                                  on_save_debounce_timeout, self);
      return TRUE;
    }

  g_autofree char *json = build_metadata_json (self, error);

  if (json == NULL)
    return FALSE;

  g_mutex_lock (&self->save_io_mutex);
  guint64 gen = ++self->save_generation;
  g_mutex_unlock (&self->save_io_mutex);

  return write_metadata_disk (self, self->data_dir, self->metadata_path, json, gen, error);
}

static gboolean
get_metadata_version (JsonObject *object, GError **error)
{
  JsonNode *node = json_object_get_member (object, "version");

  if (node != NULL && JSON_NODE_HOLDS_VALUE (node) &&
      json_node_get_value_type (node) == G_TYPE_INT64)
    {
      if (json_node_get_int (node) == INSTANCES_FORMAT_VERSION)
        return TRUE;

      g_set_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                   NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_CORRUPT,
                   "unsupported instances.json version %" G_GINT64_FORMAT,
                   json_node_get_int (node));
      return FALSE;
    }

  g_set_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
               NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_CORRUPT,
               "instances.json has no integer \"version\"");
  return FALSE;
}

/* Parses the whole file into a list of instances. Any problem fails
 * with a GError and returns NULL: a file is either fully understood or
 * treated as corrupt. */
static GList *
parse_instances_json (const char  *instances_dir,
                      const char  *contents,
                      gssize       length,
                      GError     **error)
{
  g_autoptr (JsonParser) parser = json_parser_new ();

  if (!json_parser_load_from_data (parser, contents, length, error))
    return NULL;

  JsonNode *root = json_parser_get_root (parser);

  if (root == NULL || !JSON_NODE_HOLDS_OBJECT (root))
    {
      g_set_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                   NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_CORRUPT,
                   "instances.json is not a JSON object");
      return NULL;
    }

  JsonObject *object = json_node_get_object (root);

  if (!get_metadata_version (object, error))
    return NULL;

  JsonNode *array_node = json_object_get_member (object, "instances");

  if (array_node == NULL || !JSON_NODE_HOLDS_ARRAY (array_node))
    {
      g_set_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                   NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_CORRUPT,
                   "instances.json has no \"instances\" array");
      return NULL;
    }

  JsonArray *array = json_node_get_array (array_node);
  guint n_items = json_array_get_length (array);
  g_autoptr (GHashTable) seen_ids = g_hash_table_new (g_str_hash, g_str_equal);
  g_autoptr (GHashTable) seen_keys =
    g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  GList *list = NULL;

  for (guint i = 0; i < n_items; i++)
    {
      JsonNode *elem_node = json_array_get_element (array, i);
      if (elem_node != NULL && JSON_NODE_HOLDS_OBJECT (elem_node))
        {
          JsonObject *elem_obj = json_node_get_object (elem_node);
          const char *dir_val = NULL;

          if (json_object_has_member (elem_obj, "directory"))
            {
              JsonNode *dir_node = json_object_get_member (elem_obj, "directory");
              if (JSON_NODE_HOLDS_VALUE (dir_node) &&
                  json_node_get_value_type (dir_node) == G_TYPE_STRING)
                dir_val = json_node_get_string (dir_node);
            }

          if (dir_val != NULL && !g_path_is_absolute (dir_val))
            {
              g_auto (GStrv) parts = g_strsplit (dir_val, "/", -1);
              gboolean safe_rel = (*dir_val != '\0' && strchr (dir_val, '\\') == NULL);

              for (guint p = 0; safe_rel && parts[p] != NULL; p++)
                {
                  if (parts[p][0] == '\0' ||
                      g_strcmp0 (parts[p], ".") == 0 ||
                      g_strcmp0 (parts[p], "..") == 0)
                    safe_rel = FALSE;
                }

              if (!safe_rel)
                {
                  g_set_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                               NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_CORRUPT,
                               "instances.json contains an unsafe relative directory \"%s\"",
                               dir_val);
                  g_list_free_full (list, g_object_unref);
                  return NULL;
                }

              g_autofree char *abs_path = g_build_filename (instances_dir, dir_val, NULL);
              json_object_set_string_member (elem_obj, "directory", abs_path);
            }
        }

      NuvashaLauncherInstance *instance =
        nuvashalauncher_instance_new_from_json (elem_node, error);

      if (instance == NULL)
        {
          g_list_free_full (list, g_object_unref);
          return NULL;
        }

      const char *id = nuvashalauncher_instance_get_id (instance);
      g_autofree char *instance_name_value = instance_name (instance);
      g_autofree char *instance_key =
        instance_name_key (instance_name_value);

      if (g_hash_table_contains (seen_ids, id))
        {
          g_set_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                       NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_CORRUPT,
                       "instances.json lists the id \"%s\" twice", id);
          g_object_unref (instance);
          g_list_free_full (list, g_object_unref);
          return NULL;
        }

      if (g_hash_table_contains (seen_keys, instance_key))
        {
          g_set_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                       NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_CORRUPT,
                       "instances.json lists the normalized name \"%s\" "
                       "more than once",
                       instance_name_value);
          g_object_unref (instance);
          g_list_free_full (list, g_object_unref);
          return NULL;
        }

      g_hash_table_add (seen_ids, (gpointer) id);
      g_hash_table_add (seen_keys, g_steal_pointer (&instance_key));
      list = g_list_prepend (list, instance);
    }

  return g_list_reverse (list);
}

/* Preserve an unreadable file for recovery or reporting. */
static void
quarantine_corrupt_file (const char *path)
{
  g_autofree char *base = g_strconcat (path, CORRUPT_SUFFIX, NULL);
  g_autofree char *corrupt_path = NULL;

  for (guint i = 0; i < 1000; i++)
    {
      corrupt_path = i == 0 ? g_strdup (base)
                            : g_strdup_printf ("%s.%u", base, i);
      if (!g_file_test (corrupt_path, G_FILE_TEST_EXISTS))
        break;
      g_clear_pointer (&corrupt_path, g_free);
    }

  g_autoptr (GError) rename_error = NULL;

  if (corrupt_path == NULL || !nuvashalauncher_fs_rename (path, corrupt_path, &rename_error))
    g_warning ("could not rename the corrupt file to \"%s\": %s",
               corrupt_path, rename_error != NULL ? rename_error->message : "unknown error");
}

typedef struct {
  char *metadata_path;
  char *instances_dir;
  GPtrArray *instances; /* NuvashaLauncherInstance* */
  gboolean needs_resave;
  gboolean file_missing;
} LoadWorkResult;

static void
load_work_result_free (gpointer ptr)
{
  LoadWorkResult *res = ptr;

  if (res == NULL)
    return;
  g_free (res->metadata_path);
  g_free (res->instances_dir);
  g_clear_pointer (&res->instances, g_ptr_array_unref);
  g_free (res);
}

static gboolean
perform_load_from_disk (LoadWorkResult *res, GError **error)
{
  g_autofree char *contents = NULL;
  gsize length = 0;
  g_autoptr (GError) local_error = NULL;

  if (!nuvashalauncher_fs_get_contents_within (res->metadata_path,
                                   NUVASHALAUNCHER_FS_MAX_INSTANCE_METADATA_SIZE,
                                   &contents, &length, &local_error))
    {
      if (g_error_matches (local_error, G_FILE_ERROR, G_FILE_ERROR_NOENT))
        {
          res->file_missing = TRUE;
          return TRUE;
        }

      g_propagate_error (error, g_steal_pointer (&local_error));
      return FALSE;
    }

  GList *list = parse_instances_json (res->instances_dir, contents, (gssize) length, &local_error);

  /* A failure is signalled by the error, not by the list: a file with
   * an empty "instances" array parses to a NULL list just fine. */
  if (local_error != NULL)
    {
      /* Never delete what we do not understand: keep it as
       * instances.json.corrupt and start empty. */
      quarantine_corrupt_file (res->metadata_path);

      g_prefix_error (&local_error, "instances.json is unusable: ");
      g_propagate_error (error, g_steal_pointer (&local_error));
      return FALSE;
    }

  g_autoptr (GHashTable) used_dirs =
    g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  for (GList *l = list; l != NULL; l = l->next)
    g_hash_table_add (used_dirs, instance_directory (l->data));

  res->instances = g_ptr_array_new_with_free_func (g_object_unref);
  for (GList *l = list; l != NULL; l = l->next)
    {
      NuvashaLauncherInstance *instance = l->data;
      g_autofree char *dir = instance_directory (instance);
      g_autofree char *java_path = NULL;

      if (!g_file_test (dir, G_FILE_TEST_IS_DIR))
        {
          g_autofree char *base = g_path_get_basename (dir);
          g_autofree char *candidate = g_build_filename (res->instances_dir, base, NULL);
          gboolean candidate_taken =
            g_strcmp0 (dir, candidate) != 0 && g_hash_table_contains (used_dirs, candidate);

          if (!candidate_taken && g_file_test (candidate, G_FILE_TEST_IS_DIR))
            {
              nuvashalauncher_instance_set_directory (instance, candidate, NULL);
              g_hash_table_add (used_dirs, g_strdup (candidate));
              res->needs_resave = TRUE;
            }
          else
            {
              gsize root_len = strlen (res->instances_dir);
              gboolean managed = g_strcmp0 (dir, res->instances_dir) == 0 ||
                                 (g_str_has_prefix (dir, res->instances_dir) &&
                                  dir[root_len] == '/');
              if (managed)
                {
                  /* A managed directory removed while nuvashalauncher was not running
                   * means the instance was removed outside nuvashalauncher. */
                  res->needs_resave = TRUE;
                  g_debug ("removed instance whose directory disappeared: %s", dir);
                  continue;
                }
            }
        }

      g_object_get (instance, "java-path", &java_path, NULL);
      if (java_path != NULL &&
          !(g_file_test (java_path, G_FILE_TEST_IS_REGULAR) &&
            g_file_test (java_path, G_FILE_TEST_IS_EXECUTABLE)))
        {
          nuvashalauncher_instance_set_string (instance, "java-path", NULL, NULL);
          res->needs_resave = TRUE;
        }

      g_ptr_array_add (res->instances, g_object_ref (instance));
    }

  g_list_free_full (list, g_object_unref);
  return TRUE;
}

static void
apply_loaded_result (NuvashaLauncherInstanceManager *self, const LoadWorkResult *res)
{
  if (self->instances == NULL)
    return;

  g_autoptr (GPtrArray) recovered = g_ptr_array_new ();
  for (guint i = 0; res->instances != NULL && i < res->instances->len; i++)
    {
      NuvashaLauncherInstance *instance = g_ptr_array_index (res->instances, i);
      g_autoptr (GError) error = NULL;
      gboolean changed;
      if (!nuvashalauncher_modpack_recover_update (instance, &changed, &error))
        {
          g_warning ("Could not recover modpack update: %s", error->message);
          nuvashalauncher_instance_set_updating_modpack (instance, TRUE);
        }
      else if (changed)
        g_ptr_array_add (recovered, instance);
    }

  guint existing = g_list_model_get_n_items (G_LIST_MODEL (self->instances));

  if (res->file_missing || res->instances == NULL || res->instances->len == 0)
    {
      if (existing > 0)
        g_list_store_remove_all (self->instances);
    }
  else
    {
      g_list_store_splice (self->instances, 0, existing,
                           res->instances->pdata, res->instances->len);
    }

  if (res->needs_resave || recovered->len > 0)
    {
      g_autoptr (GError) resave_error = NULL;
      if (!nuvashalauncher_instance_manager_save (self, &resave_error) ||
          (recovered->len > 0 && !instance_manager_flush_sync (self, &resave_error)))
        g_warning ("Could not resave instances: %s", resave_error->message);
      else
        for (guint i = 0; i < recovered->len; i++)
          nuvashalauncher_modpack_clear_recovery (g_ptr_array_index (recovered, i));
    }
}

gboolean
nuvashalauncher_instance_manager_load (NuvashaLauncherInstanceManager *self, GError **error)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (self), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  LoadWorkResult *res = g_new0 (LoadWorkResult, 1);
  res->metadata_path = g_strdup (self->metadata_path);
  res->instances_dir = g_strdup (self->instances_dir);

  g_autoptr (GError) local_error = NULL;
  if (!perform_load_from_disk (res, &local_error))
    {
      if (g_error_matches (local_error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                           NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_CORRUPT) ||
          local_error->domain == NUVASHALAUNCHER_INSTANCE_ERROR ||
          local_error->domain == JSON_PARSER_ERROR)
        g_list_store_remove_all (self->instances);
      load_work_result_free (res);
      g_propagate_error (error, g_steal_pointer (&local_error));
      return FALSE;
    }

  apply_loaded_result (self, res);
  load_work_result_free (res);
  return TRUE;
}

static void
load_worker_thread (GTask        *task,
                    gpointer      source_object G_GNUC_UNUSED,
                    gpointer      task_data,
                    GCancellable *cancellable G_GNUC_UNUSED)
{
  LoadWorkResult *res = task_data;
  GError *error = NULL;

  if (!perform_load_from_disk (res, &error))
    {
      g_task_return_error (task, error);
      return;
    }

  g_task_return_boolean (task, TRUE);
}

static void
on_load_worker_done (GObject      *source,
                     GAsyncResult *result,
                     gpointer      user_data)
{
  NuvashaLauncherInstanceManager *self = NUVASHALAUNCHER_INSTANCE_MANAGER (source);
  g_autoptr (GTask) outer = G_TASK (user_data);
  GTask *inner = G_TASK (result);
  g_autoptr (GError) error = NULL;

  if (g_task_return_error_if_cancelled (outer))
    return;

  if (!g_task_propagate_boolean (inner, &error))
    {
      if (self->instances != NULL &&
          error != NULL &&
          (g_error_matches (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                            NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_CORRUPT) ||
           error->domain == NUVASHALAUNCHER_INSTANCE_ERROR ||
           error->domain == JSON_PARSER_ERROR))
        g_list_store_remove_all (self->instances);

      g_task_return_error (outer, g_steal_pointer (&error));
      return;
    }

  LoadWorkResult *res = g_task_get_task_data (inner);
  apply_loaded_result (self, res);
  g_task_return_boolean (outer, TRUE);
}

void
nuvashalauncher_instance_manager_load_async (NuvashaLauncherInstanceManager *self,
                                             GCancellable                   *cancellable,
                                             GAsyncReadyCallback             callback,
                                             gpointer                        user_data)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (self));

  g_autoptr (GTask) outer = g_task_new (self, cancellable, callback, user_data);

  LoadWorkResult *res = g_new0 (LoadWorkResult, 1);
  res->metadata_path = g_strdup (self->metadata_path);
  res->instances_dir = g_strdup (self->instances_dir);

  g_autoptr (GTask) inner = g_task_new (self, cancellable, on_load_worker_done,
                                        g_steal_pointer (&outer));
  g_task_set_task_data (inner, res, load_work_result_free);
  g_task_run_in_thread (inner, load_worker_thread);
}

gboolean
nuvashalauncher_instance_manager_load_finish (NuvashaLauncherInstanceManager  *self,
                                              GAsyncResult                    *result,
                                              GError                         **error)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (self), FALSE);
  g_return_val_if_fail (g_task_is_valid (result, self), FALSE);

  return g_task_propagate_boolean (G_TASK (result), error);
}
