#define _GNU_SOURCE
/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Per-instance <dir>/instance.json persistence and discovery. */
#include "instance-manager-private.h"
#include "util/task.h"
#include "instance-private.h"
#include "util/json.h"
#include "java/java.h"
#include "util/i18n.h"
#include "util/fs.h"
#include <glib/gstdio.h>
#include <json-glib/json-glib.h>
#include <string.h>

#define EXTERNAL_REGISTRY_SCHEMA_VERSION 1
#define CORRUPT_SUFFIX ".corrupt"
#define BACKUP_SUFFIX ".bak"
#define SAVE_DEBOUNCE_MS 200

typedef struct {
  char *directory;
  char *json;
  char *instance_id;
  char *icon_instance_id;
  gboolean is_external;
} InstanceSaveItem;

static void
instance_save_item_free (InstanceSaveItem *item)
{
  if (item == NULL)
    return;
  g_free (item->directory);
  g_free (item->json);
  g_free (item->instance_id);
  g_free (item->icon_instance_id);
  g_free (item);
}

typedef struct {
  char *data_dir;
  char *external_path;
  char *external_json; /* NULL when no external instances exist */
  gboolean skip_external_write;
  GPtrArray *items;    /* InstanceSaveItem* */
  guint64 generation;
} SaveBatch;

static void
save_batch_free (gpointer ptr)
{
  SaveBatch *batch = ptr;
  if (batch == NULL)
    return;
  g_free (batch->data_dir);
  g_free (batch->external_path);
  g_free (batch->external_json);
  g_clear_pointer (&batch->items, g_ptr_array_unref);
  g_free (batch);
}

static gboolean
dir_is_direct_child_of (const char *dir, const char *parent)
{
  if (dir == NULL || parent == NULL)
    return FALSE;
  g_autofree char *dirname = g_path_get_dirname (dir);
  return g_strcmp0 (dirname, parent) == 0;
}

static SaveBatch *
build_save_batch (NuvashaLauncherInstanceManager *self, GError **error)
{
  guint n_items = g_list_model_get_n_items (G_LIST_MODEL (self->instances));
  g_autoptr (GPtrArray) items =
    g_ptr_array_new_with_free_func ((GDestroyNotify) instance_save_item_free);
  g_autoptr (JsonObject) known = json_object_new ();
  g_autoptr (GPtrArray) external_dirs = g_ptr_array_new_with_free_func (g_free);

  for (guint i = 0; i < n_items; i++)
    {
      g_autoptr (NuvashaLauncherInstance) instance =
        g_list_model_get_item (G_LIST_MODEL (self->instances), i);

      if (!nuvashalauncher_instance_validate (instance, error))
        return NULL;

      const char *dir = instance->directory;
      gboolean is_ext = !dir_is_direct_child_of (dir, self->instances_dir);
      if (is_ext)
        {
          g_ptr_array_add (external_dirs, g_strdup (dir));
          if (!instance->unknown_identity)
            {
              JsonObject *record = json_object_new ();
              json_object_set_string_member (record, "id", instance->id);
              json_object_set_string_member (record, "name", instance->name);
              json_object_set_string_member (record, "version", instance->minecraft_version);
              json_object_set_object_member (known, dir, record);
            }
        }
      if (instance->unavailable)
        continue;

      g_autoptr (JsonNode) node = nuvashalauncher_instance_to_json_portable (instance, FALSE);
      if (node == NULL)
        return NULL;

      g_autoptr (JsonGenerator) gen = json_generator_new ();
      json_generator_set_pretty (gen, TRUE);
      json_generator_set_indent (gen, 2);
      json_generator_set_root (gen, node);

      InstanceSaveItem *item = g_new0 (InstanceSaveItem, 1);
      item->instance_id = g_strdup (instance->id);
      item->directory = g_strdup (dir);
      item->json = json_generator_to_data (gen, NULL);
      item->is_external = is_ext;
      if (instance->pending_default_icon)
        {
          g_autofree char *icon = g_build_filename (dir, NUVASHALAUNCHER_INSTANCE_ICON_FILE, NULL);
          if (g_strcmp0 (instance->icon, icon) == 0)
            item->icon_instance_id = g_strdup (instance->id);
          else
            instance->pending_default_icon = FALSE;
        }
      g_ptr_array_add (items, item);
    }

  SaveBatch *batch = g_new0 (SaveBatch, 1);
  batch->data_dir = g_strdup (self->data_dir);
  batch->external_path = g_strdup (self->metadata_path);
  batch->skip_external_write = self->external_registry_unsupported;
  batch->items = g_steal_pointer (&items);

  if (self->preserved_external_dirs != NULL)
    {
      for (guint i = 0; i < self->preserved_external_dirs->len; i++)
        g_ptr_array_add (external_dirs,
                         g_strdup (g_ptr_array_index (self->preserved_external_dirs, i)));
    }

  if (!batch->skip_external_write && external_dirs->len > 0)
    {
      g_ptr_array_sort (external_dirs, nuvashalauncher_str_ptr_compare);
      g_autoptr (JsonBuilder) b = json_builder_new ();
      json_builder_begin_object (b);
      json_builder_set_member_name (b, "schema_version");
      json_builder_add_int_value (b, EXTERNAL_REGISTRY_SCHEMA_VERSION);
      json_builder_set_member_name (b, "directories");
      json_builder_begin_array (b);
      for (guint i = 0; i < external_dirs->len; i++)
        json_builder_add_string_value (b, g_ptr_array_index (external_dirs, i));
      json_builder_end_array (b);
      json_builder_set_member_name (b, "known");
      json_builder_add_value (b, json_node_init_object (json_node_alloc (), known));
      json_builder_end_object (b);

      g_autoptr (JsonNode) root = json_builder_get_root (b);
      g_autoptr (JsonGenerator) gen = json_generator_new ();
      json_generator_set_pretty (gen, TRUE);
      json_generator_set_indent (gen, 2);
      json_generator_set_root (gen, root);
      batch->external_json = json_generator_to_data (gen, NULL);
    }

  return batch;
}

static JsonNode *parse_versioned_metadata_file (const char *path, gint64 schema_version,
                                                 gboolean *unsupported, gboolean *corrupt,
                                                 GBytes **bytes);

static gboolean
valid_backup (JsonNode *root, const char *path, gboolean registry)
{
  if (!root)
    return FALSE;
  if (registry)
    {
      JsonArray *dirs = nuvashalauncher_json_object_get_array (json_node_get_object (root), "directories");
      if (!dirs)
        return FALSE;
      for (guint i = 0; i < json_array_get_length (dirs); i++)
        {
          JsonNode *entry = json_array_get_element (dirs, i);
          if (json_node_get_value_type (entry) != G_TYPE_STRING ||
              !g_path_is_absolute (json_node_get_string (entry)))
            return FALSE;
        }
      return TRUE;
    }
  g_autofree char *dir = g_path_get_dirname (path);
  g_autoptr (NuvashaLauncherInstance) candidate =
    nuvashalauncher_instance_new_from_json_in_dir (root, dir, NULL);
  return candidate != NULL;
}

static gboolean
backup_previous_valid_file (const char *path, gboolean registry, const char *replacement, GError **error)
{
  GStatBuf st;
  if (g_lstat (path, &st) != 0)
    {
      if (errno == ENOENT)
        return TRUE;
      g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (errno),
                   "Cannot inspect %s: %s", path, g_strerror (errno));
      return FALSE;
    }
  if (S_ISDIR (st.st_mode))
    {
      g_set_error (error, G_FILE_ERROR, G_FILE_ERROR_ISDIR, "%s is a directory", path);
      return FALSE;
    }

  g_autoptr (GBytes) bytes = NULL;
  g_autoptr (JsonNode) root = parse_versioned_metadata_file (
    path, registry ? EXTERNAL_REGISTRY_SCHEMA_VERSION : INSTANCE_SCHEMA_VERSION,
    NULL, NULL, &bytes);
  if (root == NULL)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                   "Cannot verify %s. The original was kept.", path);
      return FALSE;
    }
  if (registry)
    {
      if (nuvashalauncher_json_object_get_array (json_node_get_object (root), "directories") == NULL)
        {
          g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "Invalid registry: %s", path);
          return FALSE;
        }
    }
  else
    {
      g_autofree char *dir = g_path_get_dirname (path);
      g_autoptr (NuvashaLauncherInstance) previous =
        nuvashalauncher_instance_new_from_json_in_dir (root, dir, error);
      if (previous == NULL)
        return FALSE;
    }

  g_autofree char *backup = g_strconcat (path, BACKUP_SUFFIX, NULL);
  if (replacement && g_file_test (backup, G_FILE_TEST_IS_REGULAR) &&
      strlen (replacement) == g_bytes_get_size (bytes) &&
      memcmp (replacement, g_bytes_get_data (bytes, NULL), strlen (replacement)) == 0)
    {
      g_autoptr (JsonNode) existing = parse_versioned_metadata_file (
        backup, registry ? EXTERNAL_REGISTRY_SCHEMA_VERSION : INSTANCE_SCHEMA_VERSION, NULL, NULL, NULL);
      if (valid_backup (existing, path, registry))
        return TRUE;
    }
  return nuvashalauncher_fs_replace_contents (backup, g_bytes_get_data (bytes, NULL),
                                              g_bytes_get_size (bytes), registry ? 0600 : 0644, error);
}

static gboolean
write_save_batch_disk (NuvashaLauncherInstanceManager *self,
                       const SaveBatch                *batch,
                       GError                        **error)
{
  g_autoptr (GError) local_error = NULL;

  g_autoptr (GMutexLocker) lock = g_mutex_locker_new (&self->save_io_mutex);

  if (batch->generation != 0 && batch->generation < self->save_generation)
    return TRUE;

  if (!nuvashalauncher_fs_make_directory (batch->data_dir, 0700, &local_error))
    {
      g_set_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                   NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_IO,
                   "cannot create \"%s\": %s",
                   batch->data_dir, local_error->message);
      return FALSE;
    }

  for (guint i = 0; batch->items != NULL && i < batch->items->len; i++)
    {
      InstanceSaveItem *item = g_ptr_array_index (batch->items, i);
      if (item->is_external && !g_file_test (item->directory, G_FILE_TEST_IS_DIR))
        continue;
      if (!nuvashalauncher_fs_make_directory (item->directory, 0755, &local_error))
        {
          g_set_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                       NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_IO,
                       "cannot create \"%s\": %s",
                       item->directory, local_error->message);
          return FALSE;
        }
      g_autofree char *path = g_build_filename (item->directory, NUVASHALAUNCHER_INSTANCE_FILE, NULL);
      if (item->is_external && g_file_test (path, G_FILE_TEST_EXISTS) &&
          !instance_directory_matches_id (item->directory, item->instance_id))
        {
          g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                       _("Could not verify the instance in “%s”."), item->directory);
          return FALSE;
        }
      if (item->icon_instance_id)
        {
          g_autofree char *icon = g_build_filename (item->directory, NUVASHALAUNCHER_INSTANCE_ICON_FILE, NULL);
          instance_manager_write_icon (batch->data_dir, icon);
        }
      if (!backup_previous_valid_file (path, FALSE, item->json, error))
        return FALSE;
      if (!nuvashalauncher_fs_replace_contents (path, item->json, -1, 0644, &local_error))
        {
          g_prefix_error (&local_error, "cannot save \"%s\": ", path);
          g_propagate_error (error, g_steal_pointer (&local_error));
          return FALSE;
        }
    }

  if (!batch->skip_external_write)
    {
      if (!backup_previous_valid_file (batch->external_path, TRUE, batch->external_json, error))
        return FALSE;
      if (batch->external_json != NULL)
        {
          if (!nuvashalauncher_fs_replace_contents (batch->external_path, batch->external_json,
                                                    -1, 0600, &local_error))
            {
              g_prefix_error (&local_error, "cannot save \"%s\": ", batch->external_path);
              g_propagate_error (error, g_steal_pointer (&local_error));
              return FALSE;
            }
        }
      else if (!nuvashalauncher_fs_unlink (batch->external_path, error))
        return FALSE;
    }

  return TRUE;
}

static void start_deferred_save_write (NuvashaLauncherInstanceManager *self);

static void
notify_saves_idle_if_done (NuvashaLauncherInstanceManager *self)
{
  if (nuvashalauncher_instance_manager_has_pending_saves (self))
    return;

  self->flush_requested = FALSE;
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
  SaveBatch *batch = task_data;
  GError *error = NULL;

  if (!write_save_batch_disk (self, batch, &error))
    {
      g_task_return_error (task, error);
      return;
    }

  g_task_return_boolean (task, TRUE);
}

/* Publish the finished thumbnail on the main thread. The worker only
 * receives paths and IDs, never a live instance or GTK object. */
static void
publish_saved_icons (NuvashaLauncherInstanceManager *self, SaveBatch *batch)
{
  for (guint i = 0; i < batch->items->len; i++)
    {
      InstanceSaveItem *item = g_ptr_array_index (batch->items, i);
      if (!item->icon_instance_id)
        continue;
      NuvashaLauncherInstance *instance =
        nuvashalauncher_instance_manager_get_by_id (self, item->icon_instance_id);
      if (instance && instance->pending_default_icon &&
          g_str_equal (instance->directory, item->directory))
        {
          instance->pending_default_icon = FALSE;
          g_object_notify (G_OBJECT (instance), "icon");
        }
    }
}

static void
on_deferred_write_done (GObject      *source,
                        GAsyncResult *result,
                        gpointer      user_data G_GNUC_UNUSED)
{
  NuvashaLauncherInstanceManager *self = NUVASHALAUNCHER_INSTANCE_MANAGER (source);
  g_autoptr (GError) error = NULL;

  /* Keep failed data available for an explicit flush or shutdown. Only
   * newer edits should cause another automatic write. */
  self->save_failed = !g_task_propagate_boolean (G_TASK (result), &error);
  if (error != NULL)
    g_warning ("%s", error->message);

  if (self->save_failed)
    g_signal_emit_by_name (self, "save-failed");
  else
    publish_saved_icons (self, g_task_get_task_data (G_TASK (result)));
  self->save_in_flight = FALSE;
  if (self->save_dirty && (self->save_debounce_source == 0 || self->flush_requested))
    {
      g_clear_handle_id (&self->save_debounce_source, g_source_remove);
      start_deferred_save_write (self);
      return;
    }

  notify_saves_idle_if_done (self);
}

static void
start_deferred_save_write (NuvashaLauncherInstanceManager *self)
{
  g_autoptr (GError) error = NULL;
  SaveBatch *batch = NULL;

  if (self->save_in_flight || !self->save_dirty || self->instances == NULL)
    return;

  batch = build_save_batch (self, &error);
  self->save_dirty = FALSE;

  if (batch == NULL)
    {
      if (error != NULL)
        g_warning ("cannot serialize instance.json: %s", error->message);
      self->save_failed = TRUE;
      g_signal_emit_by_name (self, "save-failed");
      notify_saves_idle_if_done (self);
      return;
    }

  self->save_in_flight = TRUE;

  g_mutex_lock (&self->save_io_mutex);
  batch->generation = ++self->save_generation;
  g_mutex_unlock (&self->save_io_mutex);

  nuvashalauncher_task_scope_run_worker (
    nuvashalauncher_task_scope_new (self, NULL, on_deferred_write_done, NULL),
    deferred_save_worker, batch, save_batch_free);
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
nuvashalauncher_instance_manager_request_flush (NuvashaLauncherInstanceManager *self)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (self));

  if (!nuvashalauncher_instance_manager_has_pending_saves (self))
    return;

  g_clear_handle_id (&self->save_debounce_source, g_source_remove);
  self->flush_requested = TRUE;
  if (!self->save_in_flight)
    start_deferred_save_write (self);
}

static gboolean
write_current_instances (NuvashaLauncherInstanceManager *self, GError **error)
{
  g_clear_handle_id (&self->save_debounce_source, g_source_remove);
  self->save_dirty = FALSE;

  SaveBatch *batch = build_save_batch (self, error);
  if (batch == NULL)
    return FALSE;

  g_mutex_lock (&self->save_io_mutex);
  batch->generation = ++self->save_generation;
  g_mutex_unlock (&self->save_io_mutex);

  gboolean ok = write_save_batch_disk (self, batch, error);
  if (ok)
    publish_saved_icons (self, batch);
  save_batch_free (batch);
  return ok;
}

gboolean
nuvashalauncher_instance_manager_flush_sync (NuvashaLauncherInstanceManager *self,
                                             GError **error)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (self), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  g_clear_handle_id (&self->save_debounce_source, g_source_remove);

  if ((!self->save_dirty && !self->save_in_flight && !self->save_failed) ||
      self->instances == NULL)
    return TRUE;

  self->save_failed = !write_current_instances (self, error);
  return !self->save_failed;
}

void
instance_manager_dispose_saves (NuvashaLauncherInstanceManager *self)
{
  g_autoptr (GError) error = NULL;

  g_clear_handle_id (&self->save_debounce_source, g_source_remove);

  if ((self->save_dirty || self->save_failed) && self->instances != NULL)
    {
      if (!nuvashalauncher_instance_manager_flush_sync (self, &error) && error != NULL)
        g_warning ("cannot flush pending instance saves on exit: %s", error->message);
    }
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

  gboolean ok = write_current_instances (self, error);
  if (ok)
    self->save_failed = FALSE;
  return ok;
}

/* Preserve an unreadable file for recovery or reporting. */
static gboolean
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

  if (corrupt_path && nuvashalauncher_fs_rename_new (path, corrupt_path, &rename_error))
    return TRUE;
  g_warning ("Could not preserve %s: %s", path, rename_error ? rename_error->message : "No free backup name");
  return FALSE;
}

static JsonNode *
parse_versioned_metadata_file (const char *path, gint64 schema_version,
                               gboolean *out_unsupported, gboolean *out_corrupt,
                               GBytes **out_bytes)
{
  g_autofree char *contents = NULL;
  gsize length = 0;
  g_autoptr (GError) error = NULL;

  if (out_unsupported != NULL)
    *out_unsupported = FALSE;
  if (out_corrupt != NULL)
    *out_corrupt = FALSE;

  if (!nuvashalauncher_fs_get_contents_within (path,
                                               NUVASHALAUNCHER_FS_MAX_INSTANCE_METADATA_SIZE,
                                               &contents, &length, NULL))
    return NULL;

  g_autoptr (JsonNode) root =
    nuvashalauncher_json_parse_root (contents, (gssize) length, &error);
  JsonObject *object = nuvashalauncher_json_object_of (root);
  if (object == NULL)
    {
      if (error != NULL)
        g_message ("corrupt %s: %s", path, error->message);
      else
        g_message ("invalid %s: root is not an object", path);
      if (out_corrupt != NULL)
        *out_corrupt = TRUE;
      return NULL;
    }

  JsonNode *version = json_object_get_member (object, "schema_version");
  if (version == NULL || !JSON_NODE_HOLDS_VALUE (version) ||
      json_node_get_value_type (version) != G_TYPE_INT64)
    {
      g_message ("invalid %s: missing or non-integer schema_version", path);
      if (out_corrupt != NULL)
        *out_corrupt = TRUE;
      return NULL;
    }

  gint64 found = json_node_get_int (version);
  if (found != schema_version)
    {
      g_message ("%s uses unsupported schema version %" G_GINT64_FORMAT
                 " (this launcher supports version %" G_GINT64_FORMAT "); leaving it untouched",
                 path, found, schema_version);
      if (out_unsupported != NULL)
        *out_unsupported = TRUE;
      return NULL;
    }
  if (out_bytes != NULL)
    *out_bytes = g_bytes_new_take (g_steal_pointer (&contents), length);
  return g_steal_pointer (&root);
}

static JsonNode *
recover_from_backup (const char *path, gint64 schema_version, int mode)
{
  g_autofree char *backup_path = g_strconcat (path, BACKUP_SUFFIX, NULL);
  g_autoptr (GBytes) bytes = NULL;
  g_autoptr (JsonNode) root =
    parse_versioned_metadata_file (backup_path, schema_version, NULL, NULL, &bytes);
  if (!valid_backup (root, path, mode == 0600))
    return NULL;

  g_autoptr (GError) error = NULL;
  gsize length = 0;
  const void *contents = g_bytes_get_data (bytes, &length);
  if (nuvashalauncher_fs_replace_contents (path, contents, (gssize) length, mode, &error))
    g_message ("recovered %s from previous valid backup %s", path, backup_path);
  else
    {
      g_warning ("could not restore %s from %s: %s", path, backup_path, error->message);
      return NULL;
    }
  return g_steal_pointer (&root);
}

/* Interactive loads leave damaged files in place until the user accepts
 * recovery. The second load checks the original and the backup again. */
static gboolean
defer_recovery (GString *offer, const char *path, gint64 schema, int mode)
{
  if (!offer)
    return FALSE;
  g_autofree char *backup = g_strconcat (path, BACKUP_SUFFIX, NULL);
  g_autoptr (JsonNode) root = parse_versioned_metadata_file (backup, schema, NULL, NULL, NULL);
  if (!valid_backup (root, path, mode == 0600))
    return FALSE;
  g_string_append_printf (offer, "\n%s", path);
  return TRUE;
}

static JsonNode *
load_versioned_metadata (const char *path, gint64 schema_version, int mode, GString *offer,
                         gboolean *out_unsupported)
{
  gboolean corrupt = FALSE;
  JsonNode *root = parse_versioned_metadata_file (path, schema_version, out_unsupported, &corrupt, NULL);
  if (root != NULL || !corrupt)
    return root;

  if (defer_recovery (offer, path, schema_version, mode) || !quarantine_corrupt_file (path))
    return NULL;
  return recover_from_backup (path, schema_version, mode);
}

static NuvashaLauncherInstance *
load_single_instance_json (const char *dir, gboolean *out_unsupported, GString *offer)
{
  g_autofree char *path = g_build_filename (dir, NUVASHALAUNCHER_INSTANCE_FILE, NULL);
  g_autoptr (JsonNode) root =
    load_versioned_metadata (path, INSTANCE_SCHEMA_VERSION, 0644, offer, out_unsupported);
  g_autoptr (GError) local_error = NULL;
  if (root == NULL)
    return NULL;

  NuvashaLauncherInstance *inst = nuvashalauncher_instance_new_from_json_in_dir (
    root, dir, &local_error);
  if (inst == NULL)
    {
      g_message ("invalid %s: %s", path, local_error != NULL ? local_error->message : "unknown");
      if (defer_recovery (offer, path, INSTANCE_SCHEMA_VERSION, 0644) || !quarantine_corrupt_file (path))
        return NULL;
      g_autoptr (JsonNode) backup_root = recover_from_backup (path, INSTANCE_SCHEMA_VERSION, 0644);
      if (backup_root != NULL)
        inst = nuvashalauncher_instance_new_from_json_in_dir (backup_root, dir, NULL);
      return inst;
    }

  return inst;
}

gboolean
instance_directory_matches_id (const char *directory, const char *id)
{
  g_autofree char *path = g_build_filename (directory, NUVASHALAUNCHER_INSTANCE_FILE, NULL);
  g_autoptr (JsonNode) root =
    parse_versioned_metadata_file (path, INSTANCE_SCHEMA_VERSION, NULL, NULL, NULL);
  if (root == NULL)
    return FALSE;
  g_autoptr (NuvashaLauncherInstance) candidate =
    nuvashalauncher_instance_new_from_json_in_dir (root, directory, NULL);
  return candidate != NULL && g_strcmp0 (candidate->id, id) == 0;
}

static void
collect_external_directories (const char *external_path, GString *offer,
                              JsonObject **known,
                              GPtrArray  *dirs,
                              gboolean   *needs_resave,
                              gboolean   *out_unsupported)
{
  g_autoptr (JsonNode) root =
    load_versioned_metadata (external_path, EXTERNAL_REGISTRY_SCHEMA_VERSION, 0600, offer, out_unsupported);
  if (root == NULL)
    return;

  JsonArray *arr = nuvashalauncher_json_object_get_array (json_node_get_object (root), "directories");
  if (arr == NULL)
    {
      if (defer_recovery (offer, external_path, EXTERNAL_REGISTRY_SCHEMA_VERSION, 0600) ||
          !quarantine_corrupt_file (external_path))
        return;
      g_clear_pointer (&root, json_node_unref);
      root = recover_from_backup (external_path, EXTERNAL_REGISTRY_SCHEMA_VERSION, 0600);
      if (!root)
        return;
      arr = nuvashalauncher_json_object_get_array (json_node_get_object (root), "directories");
    }
  JsonObject *saved = nuvashalauncher_json_object_get_object (json_node_get_object (root), "known");
  if (saved != NULL)
    *known = json_object_ref (saved);

  for (guint i = 0; i < json_array_get_length (arr); i++)
    {
      JsonNode *elem = json_array_get_element (arr, i);
      if (elem == NULL || !JSON_NODE_HOLDS_VALUE (elem) ||
          json_node_get_value_type (elem) != G_TYPE_STRING)
        {
          if (needs_resave != NULL)
            *needs_resave = TRUE;
          continue;
        }
      const char *p = json_node_get_string (elem);
      if (p != NULL && g_path_is_absolute (p))
        g_ptr_array_add (dirs, g_canonicalize_filename (p, NULL));
      else if (needs_resave != NULL)
        *needs_resave = TRUE;
    }
}

static NuvashaLauncherInstance *
load_registered_instance (const char *dir, gboolean external, JsonObject *record, gboolean *unsupported, GString *offer)
{
  const char *id = record ? nuvashalauncher_json_nonempty_string (record, "id") : NULL;
  g_autoptr (NuvashaLauncherInstance) item = load_single_instance_json (dir, unsupported, offer);
  if (!external || *unsupported || (item && (!id || g_str_equal (id, item->id))))
    return g_steal_pointer (&item);

  g_autofree char *base = g_path_get_basename (dir);
  const char *name = record ? nuvashalauncher_json_nonempty_string (record, "name") : NULL;
  const char *version = record ? nuvashalauncher_json_nonempty_string (record, "version") : NULL;
  NuvashaLauncherInstance *missing = nuvashalauncher_instance_new (
    id, name ? name : base, dir, version ? version : "unknown", NUVASHALAUNCHER_LOADER_VANILLA, NULL);
  if (missing)
    {
      missing->unavailable = TRUE;
      missing->unknown_identity = id == NULL;
    }
  return missing;
}

static const char *
instance_order_key (gpointer item)
{
  return nuvashalauncher_instance_get_id (item);
}

gboolean
nuvashalauncher_instance_manager_save_order (NuvashaLauncherInstanceManager *self, GError **error)
{
  g_autofree char *path = g_build_filename (self->data_dir, "instance-order", NULL);
  GListModel *items = G_LIST_MODEL (self->instances);
  guint count = g_list_model_get_n_items (items);
  g_auto (GStrv) ids = g_new0 (char *, count + 1);
  for (guint i = 0; i < count; i++)
    {
      g_autoptr (NuvashaLauncherInstance) item = g_list_model_get_item (items, i);
      ids[i] = g_strdup (instance_order_key (item));
    }
  return nuvashalauncher_save_order (path, (const char *const *) ids, error);
}

static gint
compare_instances_stable (gconstpointer a, gconstpointer b)
{
  NuvashaLauncherInstance *ia = *(NuvashaLauncherInstance *const *) a;
  NuvashaLauncherInstance *ib = *(NuvashaLauncherInstance *const *) b;
  if (ia->created_at != ib->created_at)
    return ia->created_at < ib->created_at ? -1 : 1;
  return g_strcmp0 (ia->name, ib->name);
}

typedef struct {
  char *metadata_path;
  char *instances_dir;
  GPtrArray *instances; /* NuvashaLauncherInstance* */
  GPtrArray *preserved_external_dirs; /* char* */
  gboolean external_registry_unsupported;
  gboolean needs_resave;
  GString *offer;
} LoadWorkResult;

static void
load_work_result_free (gpointer ptr)
{
  LoadWorkResult *res = ptr;

  if (res == NULL)
    return;
  if (res->offer)
    g_string_free (res->offer, TRUE);
  g_free (res->metadata_path);
  g_free (res->instances_dir);
  g_clear_pointer (&res->instances, g_ptr_array_unref);
  g_clear_pointer (&res->preserved_external_dirs, g_ptr_array_unref);
  g_free (res);
}

static gboolean
registered_location_matches (JsonObject *known, const char *directory)
{
  JsonObject *record = known ? nuvashalauncher_json_object_get_object (known, directory) : NULL;
  const char *id = record ? nuvashalauncher_json_nonempty_string (record, "id") : NULL;
  return id && instance_directory_matches_id (directory, id);
}

static void
perform_load_from_disk (LoadWorkResult *res)
{
  g_autoptr (GPtrArray) candidate_dirs = g_ptr_array_new_with_free_func (g_free);
  g_autoptr (GHashTable) seen_dirs =
    g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);

  g_autofree char *data_dir = g_path_get_dirname (res->instances_dir);
  instance_manager_seed_icons (data_dir);

  /* 1. Discover every instance under instances/<dir>/instance.json. */
  g_autoptr (GDir) dir = g_dir_open (res->instances_dir, 0, NULL);
  if (dir != NULL)
    {
      const char *name = NULL;
      while ((name = g_dir_read_name (dir)) != NULL)
        {
          if (name[0] == '.')
            continue;
          g_autofree char *sub = g_build_filename (res->instances_dir, name, NULL);
          if (!g_file_test (sub, G_FILE_TEST_IS_DIR))
            continue;
          g_autofree char *canon = g_canonicalize_filename (sub, NULL);
          if (g_hash_table_add (seen_dirs, g_strdup (canon)))
            g_ptr_array_add (candidate_dirs, g_steal_pointer (&canon));
        }
    }

  /* 2. Add any external instance directories from external-instances.json. */
  g_autoptr (GPtrArray) external_dirs = g_ptr_array_new_with_free_func (g_free);
  g_autoptr (GHashTable) external_set =
    g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  g_autoptr (JsonObject) known = NULL;
  collect_external_directories (res->metadata_path, res->offer, &known, external_dirs, &res->needs_resave,
                                &res->external_registry_unsupported);
  if (res->offer && res->offer->len)
    res->external_registry_unsupported = TRUE;
  for (guint i = 0; i < external_dirs->len; i++)
    {
      const char *ext = g_ptr_array_index (external_dirs, i);
      if (g_hash_table_add (seen_dirs, g_strdup (ext)))
        {
          /* A registered move destination outranks a leftover local copy. */
          if (registered_location_matches (known, ext))
            g_ptr_array_insert (candidate_dirs, 0, g_strdup (ext));
          else
            g_ptr_array_add (candidate_dirs, g_strdup (ext));
          g_hash_table_add (external_set, g_strdup (ext));
        }
      else
        {
          res->needs_resave = TRUE;
        }
    }

  res->instances = g_ptr_array_new_with_free_func (g_object_unref);
  g_autoptr (GHashTable) seen_ids =
    g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  g_autoptr (GHashTable) seen_keys =
    g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);

  res->preserved_external_dirs = g_ptr_array_new_with_free_func (g_free);

  for (guint i = 0; i < candidate_dirs->len; i++)
    {
      const char *inst_dir = g_ptr_array_index (candidate_dirs, i);
      gboolean unsupported = FALSE;
      gboolean external = g_hash_table_contains (external_set, inst_dir);
      JsonObject *record = external && known ? nuvashalauncher_json_object_get_object (known, inst_dir) : NULL;
      g_autoptr (NuvashaLauncherInstance) instance =
        load_registered_instance (inst_dir, external, record, &unsupported, res->offer);
      if (instance == NULL)
        {
          if (g_hash_table_contains (external_set, inst_dir))
            {
              g_ptr_array_add (res->preserved_external_dirs, g_strdup (inst_dir));
            }
          continue;
        }

      const char *id = nuvashalauncher_instance_get_id (instance);
      const char *name = instance->name;
      g_autofree char *key = g_utf8_casefold (name, -1);

      if (g_hash_table_contains (seen_ids, id) || g_hash_table_contains (seen_keys, key))
        {
          g_warning ("skipping duplicate instance \"%s\" in %s", name, inst_dir);
          continue;
        }
      g_hash_table_add (seen_ids, g_strdup (id));
      g_hash_table_add (seen_keys, g_steal_pointer (&key));

      g_ptr_array_add (res->instances, g_steal_pointer (&instance));
    }

  g_ptr_array_sort (res->instances, compare_instances_stable);
  g_autofree char *order = g_build_filename (data_dir, "instance-order", NULL);
  nuvashalauncher_restore_order (order, res->instances, instance_order_key);
}

void
nuvashalauncher_instance_manager_set_recovery_hooks (
  NuvashaLauncherInstanceManager           *self,
  NuvashaLauncherInstanceRecoveryFunc       recover_func,
  NuvashaLauncherInstanceRecoveryClearFunc  clear_func)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (self));

  self->recovery_func = recover_func;
  self->recovery_clear_func = clear_func;
}

static GPtrArray *
recover_loaded_instances (NuvashaLauncherInstanceManager *self, GPtrArray *instances)
{
  GPtrArray *recovered = g_ptr_array_new ();

  if (self->recovery_func == NULL || instances == NULL)
    return recovered;

  for (guint i = 0; i < instances->len; i++)
    {
      NuvashaLauncherInstance *instance = g_ptr_array_index (instances, i);
      g_autoptr (GError) error = NULL;
      gboolean changed = FALSE;

      if (instance->unavailable)
        continue;
      if (!self->recovery_func (instance, &changed, &error))
        {
          g_warning ("Could not recover modpack update: %s", error->message);
          nuvashalauncher_instance_set_updating_modpack (instance, TRUE);
        }
      else if (changed)
        g_ptr_array_add (recovered, instance);
    }

  return recovered;
}

static void
apply_loaded_result (NuvashaLauncherInstanceManager *self, LoadWorkResult *res)
{
  if (self->instances == NULL)
    return;

  g_autoptr (GPtrArray) recovered = recover_loaded_instances (self, res->instances);
  guint existing = g_list_model_get_n_items (G_LIST_MODEL (self->instances));

  if (res->instances == NULL || res->instances->len == 0)
    {
      if (existing > 0)
        g_list_store_remove_all (self->instances);
    }
  else
    {
      g_list_store_splice (self->instances, 0, existing,
                           res->instances->pdata, res->instances->len);
    }

  self->external_registry_unsupported = res->external_registry_unsupported;
  g_clear_pointer (&self->preserved_external_dirs, g_ptr_array_unref);
  self->preserved_external_dirs = g_steal_pointer (&res->preserved_external_dirs);

  if (res->needs_resave || recovered->len > 0)
    {
      g_autoptr (GError) resave_error = NULL;
      if (!nuvashalauncher_instance_manager_save (self, &resave_error) ||
          (recovered->len > 0 && !nuvashalauncher_instance_manager_flush_sync (self, &resave_error)))
        g_warning ("Could not resave instances: %s", resave_error->message);
      else if (self->recovery_clear_func != NULL)
        for (guint i = 0; i < recovered->len; i++)
          self->recovery_clear_func (g_ptr_array_index (recovered, i));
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

  perform_load_from_disk (res);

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

  perform_load_from_disk (res);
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
      g_task_return_error (outer, g_steal_pointer (&error));
      return;
    }

  LoadWorkResult *res = g_task_get_task_data (inner);
  if (res->offer && res->offer->len)
    g_object_set_data_full (G_OBJECT (outer), "recovery-offer", g_strdup (res->offer->str), g_free);
  apply_loaded_result (self, res);
  g_task_return_boolean (outer, TRUE);
}

const char *
nuvashalauncher_instance_manager_recovery_offer (GAsyncResult *result)
{
  return g_object_get_data (G_OBJECT (result), "recovery-offer");
}

static void
start_loading (NuvashaLauncherInstanceManager *self, gboolean review, GCancellable *cancellable,
               GAsyncReadyCallback callback, gpointer user_data)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (self));

  g_autoptr (GTask) outer = nuvashalauncher_task_new (self, cancellable, callback, user_data);

  nuvashalauncher_task_scope_attach_task (outer);

  LoadWorkResult *res = g_new0 (LoadWorkResult, 1);
  res->metadata_path = g_strdup (self->metadata_path);
  res->instances_dir = g_strdup (self->instances_dir);
  if (review)
    res->offer = g_string_new (NULL);

  nuvashalauncher_task_scope_run_worker (
    nuvashalauncher_task_scope_new (self, cancellable, on_load_worker_done, g_steal_pointer (&outer)),
    load_worker_thread, res, load_work_result_free);
}

void
nuvashalauncher_instance_manager_load_review_async (NuvashaLauncherInstanceManager *self,
                                                    GAsyncReadyCallback callback, gpointer user_data)
{
  start_loading (self, TRUE, NULL, callback, user_data);
}

void
nuvashalauncher_instance_manager_load_async (NuvashaLauncherInstanceManager *self,
                                             GCancellable *cancellable,
                                             GAsyncReadyCallback callback, gpointer user_data)
{
  start_loading (self, FALSE, cancellable, callback, user_data);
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

gboolean
nuvashalauncher_instance_manager_reconnect (NuvashaLauncherInstanceManager *self,
                                           NuvashaLauncherInstance *instance,
                                           const char *directory,
                                           GError **error)
{
  guint position;
  if (!instance->unavailable || !g_list_store_find (self->instances, instance, &position) ||
      (!directory && instance->unknown_identity))
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED, _("Locate the instance folder to reconnect it."));
      return FALSE;
    }
  g_autofree char *dir = g_canonicalize_filename (directory ? directory : instance->directory, NULL);
  if (!g_str_equal (dir, instance->directory))
    {
      g_autofree char *checked = NULL;
      if (!check_instance_directory (self, dir, instance, &checked, error))
        return FALSE;
    }
  g_autofree char *path = g_build_filename (dir, NUVASHALAUNCHER_INSTANCE_FILE, NULL);
  g_autoptr (JsonNode) root = parse_versioned_metadata_file (path, INSTANCE_SCHEMA_VERSION, NULL, NULL, NULL);
  g_autoptr (NuvashaLauncherInstance) item = root ?
    nuvashalauncher_instance_new_from_json_in_dir (root, dir, NULL) : NULL;
  if (!item || instance_name_is_taken (self, instance, item->name) ||
      (!instance->unknown_identity && !g_str_equal (item->id, instance->id)) ||
      (instance->unknown_identity && nuvashalauncher_instance_manager_get_by_id (self, item->id)))
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Could not verify the instance in “%s”."), dir);
      return FALSE;
    }
  gboolean changed = FALSE;
  if (self->recovery_func && !self->recovery_func (item, &changed, error))
    return FALSE;

  g_autoptr (NuvashaLauncherInstance) original = g_object_ref (instance);
  gpointer replacement = item;
  g_list_store_splice (self->instances, position, 1, &replacement, 1);
  if (nuvashalauncher_instance_manager_save (self, error) &&
      nuvashalauncher_instance_manager_flush_sync (self, error))
    return TRUE;

  replacement = original;
  g_list_store_splice (self->instances, position, 1, &replacement, 1);
  return FALSE;
}
