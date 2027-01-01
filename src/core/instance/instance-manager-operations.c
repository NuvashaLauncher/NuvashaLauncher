/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Asynchronous instance directory operations. Metadata and validation stay
 * in nuvashalauncher-instance-manager.c. */

#include "instance-manager-private.h"
#include "modpack/modpack.h"
#include "util/fs.h"
#include "util/i18n.h"
#include "util/task.h"

#include <errno.h>
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <json-glib/json-glib.h>
#include <string.h>

/* ---------------------------------------------------------- *
 * Duplicate
 * ---------------------------------------------------------- */

typedef struct
{
  NuvashaLauncherInstanceManager *self;
  NuvashaLauncherTaskScope *scope;
  NuvashaLauncherTaskScope *copy_scope;
  NuvashaLauncherInstance *copy;
  char *stage;
} DuplicateData;

static void
duplicate_data_free (DuplicateData *data)
{
  nuvashalauncher_task_scope_unref (data->scope);
  if (data->copy_scope != NULL)
    nuvashalauncher_task_scope_unref (data->copy_scope);
  g_clear_object (&data->self);
  g_clear_object (&data->copy);
  if (data->stage != NULL)
    nuvashalauncher_fs_remove_tree (data->stage);
  g_free (data->stage);
  g_free (data);
}

static void
duplicate_data_return_error (DuplicateData *data, GError *error)
{
  nuvashalauncher_task_scope_return_error_deferred (data->scope, error);
  duplicate_data_free (data);
}

static void
duplicate_copy_ready (GObject *source G_GNUC_UNUSED,
                      GAsyncResult *result, gpointer user_data)
{
  DuplicateData *data = user_data;
  g_autoptr (GError) error = NULL;
  g_autofree char *copy_dir = instance_directory (data->copy);
  g_autofree char *copy_name = instance_name (data->copy);

  if (!nuvashalauncher_fs_copy_tree_finish (result, &error))
    {
      duplicate_data_return_error (data, g_steal_pointer (&error));
      return;
    }

  /* Re-check uniqueness in case another instance claimed the name/path during the copy. */
  if (instance_name_is_taken (data->self, NULL, copy_name))
    {
      g_autofree char *fresh_name = unique_instance_name (data->self, copy_name);
      nuvashalauncher_instance_set_name (data->copy, fresh_name, NULL);
    }

  if (instance_directory_is_used (data->self, NULL, copy_dir))
    {
      duplicate_data_return_error (
        data,
        g_error_new (NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                     NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_DIRECTORY_IN_USE,
                     "the directory \"%s\" is already used by another instance",
                     copy_dir));
      return;
    }

  g_autofree char *staged = g_build_filename (data->stage, "instance", NULL);
  GCancellable *cancellable = nuvashalauncher_task_scope_get_cancellable (data->scope);

  /* Write the copy's own instance.json into staged before moving into place
   * so there is never a window with a missing or duplicate UUID on disk. */
  {
    g_autoptr (JsonNode) node = nuvashalauncher_instance_to_json_portable (data->copy, FALSE);
    if (node != NULL)
      {
        g_autoptr (JsonGenerator) gen = json_generator_new ();
        json_generator_set_pretty (gen, TRUE);
        json_generator_set_indent (gen, 2);
        json_generator_set_root (gen, node);
        g_autofree char *json = json_generator_to_data (gen, NULL);
        g_autofree char *staged_meta = g_build_filename (staged, NUVASHALAUNCHER_INSTANCE_FILE, NULL);
        if (!nuvashalauncher_fs_replace_contents (staged_meta, json, -1, 0644, &error))
          {
            duplicate_data_return_error (data, g_steal_pointer (&error));
            return;
          }
      }
  }

  if (g_cancellable_set_error_if_cancelled (cancellable, &error) ||
      !nuvashalauncher_fs_rename_new (staged, copy_dir, &error))
    {
      duplicate_data_return_error (data, g_steal_pointer (&error));
      return;
    }

  g_list_store_append (data->self->instances, data->copy);

  if (!nuvashalauncher_instance_manager_save (data->self, &error))
    {
      guint position = 0;

      /* The file on disk never knew about the copy. */
      if (g_list_store_find (data->self->instances, data->copy, &position))
        g_list_store_remove (data->self->instances, position);

      if (copy_dir != NULL)
        nuvashalauncher_fs_remove_tree (copy_dir);

      duplicate_data_return_error (data, g_steal_pointer (&error));
      return;
    }

  nuvashalauncher_task_scope_return_pointer (
    data->scope, g_steal_pointer (&data->copy), g_object_unref);
  duplicate_data_free (data);
}

static gboolean
duplicate_copy_filter (const char *name, guint depth, gpointer user_data)
{
  NuvashaLauncherDuplicateFlags flags = (NuvashaLauncherDuplicateFlags) GPOINTER_TO_UINT (user_data);

  if (depth != 0 || name == NULL)
    return TRUE;

  static const char *const excluded[] = {
    NUVASHALAUNCHER_INSTANCE_FILE, NUVASHALAUNCHER_INSTANCE_CORRUPT_FILE,
    NUVASHALAUNCHER_MODPACK_RECOVERY_FILE, NUVASHALAUNCHER_MODPACK_PENDING_FILE, NULL
  };
  if (g_strv_contains (excluded, name))
    return FALSE;

  static const struct { const char *name; NuvashaLauncherDuplicateFlags required; } rules[] = {
    { NUVASHALAUNCHER_MODPACK_INVENTORY_FILE, NUVASHALAUNCHER_DUPLICATE_MODS | NUVASHALAUNCHER_DUPLICATE_CONFIGS },
    { "saves", NUVASHALAUNCHER_DUPLICATE_SAVES },
    { "screenshots", NUVASHALAUNCHER_DUPLICATE_SCREENSHOTS },
    { "mods", NUVASHALAUNCHER_DUPLICATE_MODS },
    { "resourcepacks", NUVASHALAUNCHER_DUPLICATE_RESOURCEPACKS },
    { "texturepacks", NUVASHALAUNCHER_DUPLICATE_RESOURCEPACKS },
    { "shaderpacks", NUVASHALAUNCHER_DUPLICATE_SHADERPACKS },
    { "config", NUVASHALAUNCHER_DUPLICATE_CONFIGS },
    { "defaultconfigs", NUVASHALAUNCHER_DUPLICATE_CONFIGS },
    { "options.txt", NUVASHALAUNCHER_DUPLICATE_CONFIGS },
    { "optionsof.txt", NUVASHALAUNCHER_DUPLICATE_CONFIGS },
    { "optionsshaders.txt", NUVASHALAUNCHER_DUPLICATE_CONFIGS },
    { NUVASHALAUNCHER_SERVERS_FILE, NUVASHALAUNCHER_DUPLICATE_CONFIGS },
    { "logs", NUVASHALAUNCHER_DUPLICATE_LOGS },
    { "crash-reports", NUVASHALAUNCHER_DUPLICATE_LOGS },
  };
  for (guint i = 0; i < G_N_ELEMENTS (rules); i++)
    if (g_str_equal (name, rules[i].name))
      return (flags & rules[i].required) == rules[i].required;
  return TRUE;
}

static gboolean
require_registered (NuvashaLauncherInstanceManager *self, NuvashaLauncherInstance *instance,
                    NuvashaLauncherTaskScope *scope)
{
  g_autoptr (GError) error = NULL;
  if (instance_manager_check_registered (self, instance, NULL, &error))
    return TRUE;

  nuvashalauncher_task_scope_return_error (scope, g_steal_pointer (&error));
  return FALSE;
}

static gboolean
can_start_operation (NuvashaLauncherInstance *instance, NuvashaLauncherTaskScope *scope)
{
  /* A late cancellation must not override a committed filesystem change. */
  nuvashalauncher_task_scope_set_check_cancellable (scope, FALSE);
  if (nuvashalauncher_instance_is_unavailable (instance))
    {
      nuvashalauncher_task_scope_return_error (scope,
        g_error_new_literal (G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "The instance folder is unavailable"));
      return FALSE;
    }
  if (!nuvashalauncher_instance_is_updating_modpack (instance))
    return TRUE;

  nuvashalauncher_task_scope_return_error (scope,
    g_error_new_literal (G_IO_ERROR, G_IO_ERROR_BUSY, "the instance is updating its modpack"));
  return FALSE;
}

NuvashaLauncherTaskScope *
nuvashalauncher_instance_manager_duplicate_with_options_async (
                                      NuvashaLauncherInstanceManager *self,
                                      NuvashaLauncherInstance *source_instance,
                                      const char *new_name,
                                      NuvashaLauncherDuplicateFlags flags,
                                      GAsyncReadyCallback callback,
                                      gpointer user_data)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (self), NULL);
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE (source_instance), NULL);

  NuvashaLauncherTaskScope *task_scope =
    nuvashalauncher_task_scope_new (self, NULL, callback, user_data);
  if (!can_start_operation (source_instance, task_scope) || !require_registered (self, source_instance, task_scope))
    return task_scope;

  g_autofree char *source_name = instance_name (source_instance);
  g_autofree char *source_directory = instance_directory (source_instance);
  g_autofree char *minecraft_version = NULL;
  g_autofree char *icon = NULL;
  guint64 play_seconds = 0;
  gint64 last_played_at = 0;
  guint launch_count = 0;
  guint crash_count = 0;
  NuvashaLauncherLoader loader = NUVASHALAUNCHER_LOADER_VANILLA;

  g_object_get (source_instance,
                "minecraft-version", &minecraft_version,
                "loader", &loader,
                "icon", &icon,
                "play-seconds", &play_seconds,
                "last-played-at", &last_played_at,
                "launch-count", &launch_count,
                "crash-count", &crash_count,
                NULL);

  g_autofree char *id = g_uuid_string_random ();
  g_autofree char *raw_name = (new_name != NULL && new_name[0] != '\0')
    ? g_strdup (new_name)
    : g_strdup_printf (_("Copy of %s"), source_name);
  g_autofree char *name = nuvashalauncher_instance_sanitize_display_name (raw_name);
  g_autofree char *unique_name = unique_instance_name (self, name);
  g_autofree char *directory = unused_instance_directory (self, unique_name);
  g_autofree char *canonical = NULL;
  g_autoptr (GError) local_error = NULL;

   if (!check_instance_directory (self, directory, NULL, &canonical, &local_error))
     {
       nuvashalauncher_task_scope_return_error (task_scope, g_steal_pointer (&local_error));
       return task_scope;
     }

  g_free (directory);
  directory = g_steal_pointer (&canonical);

  g_autoptr (NuvashaLauncherInstance) copy =
     nuvashalauncher_instance_new (id, unique_name, directory, minecraft_version, loader,
                      &local_error);

   if (copy == NULL)
     {
       nuvashalauncher_task_scope_return_error (task_scope, g_steal_pointer (&local_error));
        return task_scope;
     }

  if (icon != NULL && source_directory != NULL && g_str_has_prefix (icon, source_directory))
    {
      const char *rel = icon + strlen (source_directory);
      if (*rel == G_DIR_SEPARATOR)
        {
          while (*rel == G_DIR_SEPARATOR)
            rel++;
          const char *slash = strchr (rel, G_DIR_SEPARATOR);
          g_autofree char *top = slash != NULL
            ? g_strndup (rel, (gsize) (slash - rel))
            : g_strdup (rel);
          if (duplicate_copy_filter (top, 0, GUINT_TO_POINTER ((guint) flags)))
            {
              g_autofree char *new_icon = g_build_filename (directory, rel, NULL);
              g_free (icon);
              icon = g_steal_pointer (&new_icon);
            }
          else
            {
              g_clear_pointer (&icon, g_free);
            }
        }
    }

  /* Copy launch settings by property name. Identity, paths and history have
   * separate duplication rules. */
  static const char *const settings[] = {
    "loader-version", "java-path", "jvm-args", "memory-mib", "min-memory-mib",
    "permgen-mib", "account-id", "game-width", "game-height", "game-fullscreen",
    "use-dedicated-gpu", "use-gamemode", "use-mangohud"
  };
  for (gsize i = 0; i < G_N_ELEMENTS (settings); i++)
    {
      GValue value = G_VALUE_INIT;
      g_object_get_property (G_OBJECT (source_instance), settings[i], &value);
      g_object_set_property (G_OBJECT (copy), settings[i], &value);
      g_value_unset (&value);
    }
  g_object_set (copy, "icon", icon, "created-at", g_get_real_time () / G_USEC_PER_SEC, NULL);
  if ((flags & NUVASHALAUNCHER_DUPLICATE_STATS) != 0)
    g_object_set (copy,
                  "play-seconds", play_seconds,
                  "last-played-at", last_played_at,
                  "launch-count", launch_count,
                  "crash-count", crash_count,
                  NULL);

  g_autoptr (GError) instances_error = NULL;
  if (!nuvashalauncher_fs_make_directory (self->instances_dir, 0755,
                              &instances_error))
    {
      nuvashalauncher_task_scope_return_error (
        task_scope,
        g_error_new (NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                     NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_IO,
                     "cannot create \"%s\": %s",
                     self->instances_dir, instances_error->message));
        return task_scope;
    }

  char *stage = nuvashalauncher_fs_make_temporary_directory (
    self->instances_dir, ".nuvashalauncher-copy-XXXXXX", &local_error);
  if (stage == NULL)
    {
      nuvashalauncher_task_scope_return_error (task_scope, g_steal_pointer (&local_error));
      return task_scope;
    }

  DuplicateData *data = g_new0 (DuplicateData, 1);
  data->self = g_object_ref (self);
  data->scope = nuvashalauncher_task_scope_ref (task_scope);
  data->copy = g_steal_pointer (&copy);
  data->stage = stage;

  g_autoptr (GFile) source_file = g_file_new_for_path (source_directory);
  g_autoptr (GFile) copy_file = g_file_new_build_filename (stage, "instance", NULL);

  data->copy_scope = nuvashalauncher_fs_copy_tree_filtered_async (
    source_file, copy_file,
    duplicate_copy_filter,
    GUINT_TO_POINTER ((guint) flags),
    duplicate_copy_ready, data);
  nuvashalauncher_task_scope_follow_cancellable (
    data->copy_scope, nuvashalauncher_task_scope_get_cancellable (task_scope));
  return task_scope;
}

NuvashaLauncherInstance *
nuvashalauncher_instance_manager_duplicate_finish (NuvashaLauncherInstanceManager *self,
                                       GAsyncResult *result,
                                       GError **error)
{
  g_return_val_if_fail (g_task_is_valid (result, self), NULL);

  return g_task_propagate_pointer (G_TASK (result), error);
}

/* ---------------------------------------------------------- *
 * Delete
 * ---------------------------------------------------------- */

typedef struct
{
  NuvashaLauncherInstanceManager *self;
  NuvashaLauncherTaskScope *scope;
  NuvashaLauncherTaskScope *tree_scope;
  NuvashaLauncherInstance *instance;
} DeleteData;

static void
delete_data_free (DeleteData *data)
{
  nuvashalauncher_task_scope_unref (data->scope);
  if (data->tree_scope != NULL)
    nuvashalauncher_task_scope_unref (data->tree_scope);
  g_clear_object (&data->self);
  nuvashalauncher_instance_track_file_change (data->instance, FALSE);
  g_clear_object (&data->instance);
  g_free (data);
}

static void
delete_data_return_error (DeleteData *data, GError *error)
{
  nuvashalauncher_task_scope_return_error_deferred (data->scope, error);
  delete_data_free (data);
}

static void
delete_directory_ready (GObject *source G_GNUC_UNUSED,
                        GAsyncResult *result, gpointer user_data)
{
  DeleteData *data = user_data;
  g_autoptr (GError) error = NULL;

  if (!nuvashalauncher_fs_remove_tree_finish (result, &error))
    {
      /* The directory is still there, so keep the instance. */
      delete_data_return_error (data, g_steal_pointer (&error));
      return;
    }

  if (!remove_instance_and_save (data->self, data->instance, &error) &&
      !g_error_matches (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                        NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_NOT_FOUND))
    {
      delete_data_return_error (data, g_steal_pointer (&error));
      return;
    }

  g_autoptr (NuvashaLauncherTaskScope) scope = g_steal_pointer (&data->scope);
  delete_data_free (data);
  nuvashalauncher_task_scope_return_boolean (scope, TRUE);
}

NuvashaLauncherTaskScope *
nuvashalauncher_instance_manager_delete_async (NuvashaLauncherInstanceManager *self,
                                   NuvashaLauncherInstance *instance,
                                   gboolean delete_directory,
                                   GAsyncReadyCallback callback,
                                   gpointer user_data)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (self), NULL);
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE (instance), NULL);

  NuvashaLauncherTaskScope *task_scope =
    nuvashalauncher_task_scope_new (self, NULL, callback, user_data);
  if (!can_start_operation (instance, task_scope) || !require_registered (self, instance, task_scope))
    return task_scope;

  if (!delete_directory)
    {
      g_autoptr (GError) error = NULL;

      if (!remove_instance_and_save (self, instance, &error))
         nuvashalauncher_task_scope_return_error (task_scope, g_steal_pointer (&error));
       else
         nuvashalauncher_task_scope_return_boolean (task_scope, TRUE);

       return task_scope;
    }

  g_autofree char *directory = instance_directory (instance);

  DeleteData *data = g_new0 (DeleteData, 1);
  data->self = g_object_ref (self);
  data->scope = nuvashalauncher_task_scope_ref (task_scope);
  nuvashalauncher_instance_track_file_change (instance, TRUE);
  data->instance = g_object_ref (instance);

  data->tree_scope = nuvashalauncher_fs_remove_tree_async (directory, delete_directory_ready, data);
  nuvashalauncher_task_scope_set_check_cancellable (data->tree_scope, FALSE);
  nuvashalauncher_task_scope_follow_cancellable (
    data->tree_scope, nuvashalauncher_task_scope_get_cancellable (task_scope));
  return task_scope;
}

gboolean
nuvashalauncher_instance_manager_delete_finish (NuvashaLauncherInstanceManager *self,
                                    GAsyncResult *result,
                                    GError **error)
{
  g_return_val_if_fail (g_task_is_valid (result, self), FALSE);

  return g_task_propagate_boolean (G_TASK (result), error);
}

/* ---------------------------------------------------------- *
 * Change directory
 *
 * Rename on the same filesystem. For a copy, save the new path before
 * removing the old files.
 * ---------------------------------------------------------- */

gboolean
nuvashalauncher_instance_manager_check_new_directory (NuvashaLauncherInstanceManager  *self,
                                          NuvashaLauncherInstance         *instance,
                                          const char          *directory,
                                          char               **canonical,
                                          GError             **error)
{
  g_autofree char *path = NULL;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (self), FALSE);
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE (instance), FALSE);
  g_return_val_if_fail (canonical == NULL || *canonical == NULL, FALSE);

  if (!instance_manager_check_registered (self, instance, NULL, error))
    return FALSE;

  if (!check_instance_directory (self, directory, instance, &path, error))
    return FALSE;

  /* An existing directory is not touched: something else put it there
     and the files of this instance must not land on top of it. */
  if (g_file_test (path, G_FILE_TEST_EXISTS | G_FILE_TEST_IS_SYMLINK))
    {
      g_set_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                   NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_INVALID_PATH,
                   "\"%s\" already exists", path);
      return FALSE;
    }

  g_autofree char *parent = g_path_get_dirname (path);
  if (!g_file_test (parent, G_FILE_TEST_IS_DIR))
    {
      g_set_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                   NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_INVALID_PATH,
                   "the directory \"%s\" does not exist", parent);
      return FALSE;
    }

  if (canonical != NULL)
    *canonical = g_steal_pointer (&path);

  return TRUE;
}

typedef struct
{
  NuvashaLauncherInstanceManager *self;
  NuvashaLauncherTaskScope *scope;
  NuvashaLauncherTaskScope *copy_scope;
  NuvashaLauncherTaskScope *tree_scope;
  NuvashaLauncherInstance *instance;

  char *old_directory;
  char *new_directory;
  char *old_icon;
  char *new_icon;
  GPtrArray *verified;
  GError *undo_error; /* the failure the undo is cleaning up after */
} MoveData;

static void
move_data_free (MoveData *data)
{
  nuvashalauncher_task_scope_unref (data->scope);
  if (data->copy_scope != NULL)
    nuvashalauncher_task_scope_unref (data->copy_scope);
  if (data->tree_scope != NULL)
    nuvashalauncher_task_scope_unref (data->tree_scope);
  g_clear_object (&data->self);
  nuvashalauncher_instance_track_file_change (data->instance, FALSE);
  g_clear_object (&data->instance);
  g_clear_pointer (&data->verified, g_ptr_array_unref);
  g_free (data->old_directory);
  g_free (data->new_directory);
  g_free (data->old_icon);
  g_free (data->new_icon);
  g_clear_error (&data->undo_error);
  g_free (data);
}

static void
move_return_error (MoveData *data, GError *error)
{
  nuvashalauncher_task_scope_return_error_deferred (data->scope, error);
  move_data_free (data);
}

/* Puts @instance back to the directory it had and drops whatever landed
 * in the new one. Nothing about the old directory is touched: it was
 * never modified. The destination may hold a partial copy, so it is
 * removed recursively, and @error is returned once that is done. */
static void
move_undo_deleted (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                   gpointer user_data)
{
  MoveData *data = user_data;
  g_autoptr (GError) ignored = NULL;

  /* Preserve the original error if cleanup also fails. */
  nuvashalauncher_fs_remove_tree_finish (result, &ignored);

  move_return_error (data, g_steal_pointer (&data->undo_error));
}

static gboolean
save_move (MoveData *data, GError **error)
{
  if (!nuvashalauncher_instance_set_directory (data->instance, data->new_directory, error))
    return FALSE;

  if ((data->new_icon == NULL ||
       nuvashalauncher_instance_set_string (data->instance, "icon", data->new_icon, error)) &&
      nuvashalauncher_instance_manager_save (data->self, error) &&
      nuvashalauncher_instance_manager_flush_sync (data->self, error))
    return TRUE;

  nuvashalauncher_instance_set_directory (data->instance, data->old_directory, NULL);
  if (data->new_icon != NULL)
    nuvashalauncher_instance_set_string (data->instance, "icon", data->old_icon, NULL);
  return FALSE;
}

static void
move_undo (MoveData *data, GError *error)
{
  data->undo_error = error;

  data->tree_scope = nuvashalauncher_fs_remove_tree_async (data->new_directory, move_undo_deleted, data);
}

/* Remove the old directory after a successful move. Cleanup failure does not
 * undo the completed move. */
static void
move_old_removed (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                  gpointer user_data)
{
  MoveData *data = user_data;
  g_autoptr (GError) error = NULL;

  if (!g_task_propagate_boolean (G_TASK (result), &error))
    {
      g_message ("Move cleanup failed: %s", error->message);
      move_return_error (data, g_error_new (NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                                            NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_MOVE_CLEANUP,
                                            _("Using “%s”. Could not finish removing “%s”."),
                                            data->new_directory, data->old_directory));
      return;
    }

  g_autoptr (NuvashaLauncherTaskScope) scope = g_steal_pointer (&data->scope);
  move_data_free (data);
  nuvashalauncher_task_scope_return_boolean (scope, TRUE);
}

static void
remove_original_thread (GTask *task, gpointer source G_GNUC_UNUSED,
                        gpointer task_data, GCancellable *cancel G_GNUC_UNUSED)
{
  MoveData *data = task_data;
  g_autoptr (GError) error = NULL;
  if (!instance_finish_move (data->verified, &error))
    g_task_return_error (task, g_steal_pointer (&error));
  else
    g_task_return_boolean (task, TRUE);
}

static void
verify_copy_thread (GTask *task, gpointer source G_GNUC_UNUSED,
                    gpointer task_data, GCancellable *cancel)
{
  MoveData *data = task_data;
  g_autoptr (GError) error = NULL;
  GPtrArray *verified = instance_verify_move (data->old_directory, data->new_directory, cancel, &error);
  if (verified == NULL)
    g_task_return_error (task, g_steal_pointer (&error));
  else
    g_task_return_pointer (task, verified, (GDestroyNotify) g_ptr_array_unref);
}

static void
move_verified (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                 gpointer user_data)
{
  MoveData *data = user_data;
  g_autoptr (GError) error = NULL;

  data->verified = g_task_propagate_pointer (G_TASK (result), &error);
  if (data->verified == NULL)
    {
      move_undo (data, g_steal_pointer (&error));
      return;
    }

  if (!g_list_store_find (data->self->instances, data->instance, NULL) ||
      instance_directory_is_used (data->self, data->instance, data->new_directory))
    {
      move_undo (data,
                 g_error_new_literal (NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                                      NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_INVALID_PATH,
                                      "the instance or target directory is no longer available"));
      return;
    }

  /* The files are all in the new place; only now does the stored path
     change, and the file that records it is written whole. */
  if (!save_move (data, &error))
    {
      move_undo (data, g_steal_pointer (&error));
      return;
    }

  nuvashalauncher_task_scope_run_worker (
    nuvashalauncher_task_scope_new (NULL, NULL, move_old_removed, data),
    remove_original_thread, data, NULL);
}

static void
move_copy_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer user_data)
{
  MoveData *data = user_data;
  g_autoptr (GError) error = NULL;
  if (!nuvashalauncher_fs_copy_tree_finish (result, &error))
    {
      move_undo (data, g_steal_pointer (&error));
      return;
    }
  nuvashalauncher_task_scope_run_worker (
    nuvashalauncher_task_scope_new (NULL, nuvashalauncher_task_scope_get_cancellable (data->scope),
                                    move_verified, data),
    verify_copy_thread, data, NULL);
}

static void
finish_local_move (MoveData *data)
{
  g_autoptr (GError) local_error = NULL;

  if (!save_move (data, &local_error))
    {
      if (!nuvashalauncher_fs_rename_new (data->new_directory, data->old_directory, NULL))
        g_prefix_error (&local_error, _("Could not restore the original folder. Your files are at “%s”. "),
                        data->new_directory);
      move_return_error (data, g_steal_pointer (&local_error));
      return;
    }
  g_autoptr (NuvashaLauncherTaskScope) scope = g_steal_pointer (&data->scope);
  move_data_free (data);
  nuvashalauncher_task_scope_return_boolean (scope, TRUE);
}

NuvashaLauncherTaskScope *
nuvashalauncher_instance_manager_move_into_async (NuvashaLauncherInstanceManager *self,
                                             NuvashaLauncherInstance *instance,
                                             const char *parent,
                                             GAsyncReadyCallback callback,
                                             gpointer user_data)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (self), NULL);
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE (instance), NULL);

  NuvashaLauncherTaskScope *task_scope =
    nuvashalauncher_task_scope_new (self, NULL, callback, user_data);
  if (!can_start_operation (instance, task_scope))
    return task_scope;

  g_autofree char *path = NULL;
  g_autofree char *old_directory = instance_directory (instance);
  g_autofree char *basename = g_path_get_basename (old_directory);
  g_autofree char *destination = parent ? g_build_filename (parent, basename, NULL) : NULL;
  g_autoptr (GError) local_error = NULL;

  if (!nuvashalauncher_instance_manager_check_new_directory (
        self, instance, destination, &path, &local_error))
    {
      nuvashalauncher_task_scope_return_error (task_scope, g_steal_pointer (&local_error));
      return task_scope;
    }

  if (self->external_registry_unsupported)
    {
      g_set_error_literal (&local_error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                           _("The list of instance locations cannot be updated. Restore it or update the launcher before moving instances."));
      nuvashalauncher_task_scope_return_error (task_scope, g_steal_pointer (&local_error));
      return task_scope;
    }

  MoveData *data = g_new0 (MoveData, 1);
  data->self = g_object_ref (self);
  data->scope = nuvashalauncher_task_scope_ref (task_scope);
  nuvashalauncher_instance_track_file_change (instance, TRUE);
  data->instance = g_object_ref (instance);
  data->old_directory = g_steal_pointer (&old_directory);
  data->new_directory = g_steal_pointer (&path);

  g_object_get (instance, "icon", &data->old_icon, NULL);
  if (data->old_icon != NULL &&
      g_str_has_prefix (data->old_icon, data->old_directory) &&
      (data->old_icon[strlen (data->old_directory)] == '\0' ||
       data->old_icon[strlen (data->old_directory)] == '/'))
    {
      const char *relative = data->old_icon + strlen (data->old_directory);
      while (*relative == '/')
        relative++;
      data->new_icon = g_build_filename (data->new_directory, relative, NULL);
    }

  if (!g_file_test (data->old_directory, G_FILE_TEST_IS_DIR))
    {
      move_return_error (data, g_error_new (G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                                            _("Reconnect the drive containing “%s” and retry."),
                                            data->old_directory));
      return task_scope;
    }

  /* Fast path: atomic same-filesystem rename() on the main thread (O(1)
   * metadata op, avoiding any GFileMonitor race with check_instance_directories). */
  if (nuvashalauncher_fs_rename_new (data->old_directory, data->new_directory, &local_error))
    {
      finish_local_move (data);
      return task_scope;
    }

  if (errno != EXDEV && errno != EBUSY)
    {
      move_return_error (data, g_steal_pointer (&local_error));
      return task_scope;
    }
  if (g_mkdir (data->new_directory, 0755) != 0)
    {
      int code = errno;
      move_return_error (data, g_error_new (G_IO_ERROR, g_io_error_from_errno (code),
                                            _("Cannot create “%s”. %s"),
                                            data->new_directory, g_strerror (code)));
      return task_scope;
    }

  {
    g_autoptr (GFile) source = g_file_new_for_path (data->old_directory);

    g_autoptr (GFile) target = g_file_new_for_path (data->new_directory);
    data->copy_scope = nuvashalauncher_fs_copy_tree_async (
      source, target, move_copy_ready, data);
    nuvashalauncher_task_scope_follow_cancellable (
      data->copy_scope, nuvashalauncher_task_scope_get_cancellable (task_scope));
  }
  return task_scope;
}

gboolean
nuvashalauncher_instance_manager_move_into_finish (NuvashaLauncherInstanceManager *self,
                                               GAsyncResult *result,
                                               GError **error)
{
  g_return_val_if_fail (g_task_is_valid (result, self), FALSE);

  return g_task_propagate_boolean (G_TASK (result), error);
}
