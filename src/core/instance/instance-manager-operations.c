/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Asynchronous instance directory operations. Metadata and validation stay
 * in nuvashalauncher-instance-manager.c. */

#include "instance-manager-private.h"
#include "util/fs.h"
#include "util/i18n.h"
#include "util/task-private.h"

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
  GTask *task;
  NuvashaLauncherTaskScope *scope;
  NuvashaLauncherTaskScope *copy_scope;
  NuvashaLauncherInstance *copy;
  char *stage;
} DuplicateData;

static void
duplicate_data_free (DuplicateData *data)
{
  g_clear_object (&data->task);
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

  if (!copy_tree_finish (result, &error))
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
        g_autofree char *staged_meta = g_build_filename (staged, "instance.json", NULL);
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

  nuvashalauncher_task_scope_return_pointer_deferred (data->scope, data->copy,
                                          g_object_unref);
  data->copy = NULL; /* the task hands it to the finish call */
  duplicate_data_free (data);
}

static gboolean
duplicate_copy_filter (const char *name, guint depth, gpointer user_data)
{
  NuvashaLauncherDuplicateFlags flags = (NuvashaLauncherDuplicateFlags) GPOINTER_TO_UINT (user_data);

  if (depth != 0 || name == NULL)
    return TRUE;

  /* Never copy per-instance identity or in-flight update markers. */
  if (g_strcmp0 (name, "instance.json") == 0 ||
      g_strcmp0 (name, "instance.json.corrupt") == 0 ||
      g_strcmp0 (name, ".modpack-update-pending.json") == 0 ||
      g_strcmp0 (name, ".nuvasha-modpack-pending") == 0)
    return FALSE;

  /* Only carry modpack.json when both mods and configs are copied. */
  if (g_strcmp0 (name, "modpack.json") == 0)
    return (flags & NUVASHALAUNCHER_DUPLICATE_MODS) != 0 &&
           (flags & NUVASHALAUNCHER_DUPLICATE_CONFIGS) != 0;

  if (g_strcmp0 (name, "saves") == 0)
    return (flags & NUVASHALAUNCHER_DUPLICATE_SAVES) != 0;
  if (g_strcmp0 (name, "screenshots") == 0)
    return (flags & NUVASHALAUNCHER_DUPLICATE_SCREENSHOTS) != 0;
  if (g_strcmp0 (name, "mods") == 0)
    return (flags & NUVASHALAUNCHER_DUPLICATE_MODS) != 0;
  if (g_strcmp0 (name, "resourcepacks") == 0 || g_strcmp0 (name, "texturepacks") == 0)
    return (flags & NUVASHALAUNCHER_DUPLICATE_RESOURCEPACKS) != 0;
  if (g_strcmp0 (name, "shaderpacks") == 0)
    return (flags & NUVASHALAUNCHER_DUPLICATE_SHADERPACKS) != 0;
  if (g_strcmp0 (name, "config") == 0 || g_strcmp0 (name, "defaultconfigs") == 0 ||
      g_strcmp0 (name, "options.txt") == 0 || g_strcmp0 (name, "optionsof.txt") == 0 ||
      g_strcmp0 (name, "optionsshaders.txt") == 0 || g_strcmp0 (name, "servers.dat") == 0)
    return (flags & NUVASHALAUNCHER_DUPLICATE_CONFIGS) != 0;
  if (g_strcmp0 (name, "logs") == 0 || g_strcmp0 (name, "crash-reports") == 0)
    return (flags & NUVASHALAUNCHER_DUPLICATE_LOGS) != 0;

  return TRUE;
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

  g_autoptr (GTask) task = g_task_new (self, NULL, callback, user_data);
  nuvashalauncher_task_scope_attach_task (task);
  NuvashaLauncherTaskScope *task_scope = g_object_get_data (G_OBJECT (task),
                                                 "nuvashalauncher-task-scope");
  if (nuvashalauncher_instance_is_updating_modpack (source_instance))
    {
      nuvashalauncher_task_scope_return_error (task_scope,
        g_error_new_literal (G_IO_ERROR, G_IO_ERROR_BUSY, "the instance is updating its modpack"));
      return nuvashalauncher_task_scope_ref (task_scope);
    }

  if (!g_list_store_find (self->instances, source_instance, NULL))
    {
      nuvashalauncher_task_scope_return_error (
        task_scope,
        g_error_new_literal (NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                             NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_NOT_FOUND,
                             "the instance is not registered"));
       return nuvashalauncher_task_scope_ref (task_scope);
    }

  g_autofree char *source_name = instance_name (source_instance);
  g_autofree char *source_directory = instance_directory (source_instance);
  g_autofree char *minecraft_version = NULL;
  g_autofree char *loader_version = NULL;
  g_autofree char *icon = NULL;
  g_autofree char *java_path = NULL;
  g_autofree char *jvm_args = NULL;
  g_autofree char *account_id = NULL;
  guint memory_mib = 0;
  guint min_memory_mib = 0;
  guint permgen_mib = 0;
  guint64 play_seconds = 0;
  gint64 last_played_at = 0;
  guint launch_count = 0;
  guint crash_count = 0;
  guint game_width = 0;
  guint game_height = 0;
  gint game_fullscreen = -1;
  gint use_dedicated_gpu = -1;
  gint use_gamemode = -1;
  gint use_mangohud = -1;
  NuvashaLauncherLoader loader = NUVASHALAUNCHER_LOADER_VANILLA;

  g_object_get (source_instance,
                "minecraft-version", &minecraft_version,
                "loader", &loader,
                "loader-version", &loader_version,
                "icon", &icon,
                "java-path", &java_path,
                "jvm-args", &jvm_args,
                "memory-mib", &memory_mib,
                "min-memory-mib", &min_memory_mib,
                "permgen-mib", &permgen_mib,
                "account-id", &account_id,
                "game-width", &game_width,
                "game-height", &game_height,
                "game-fullscreen", &game_fullscreen,
                "use-dedicated-gpu", &use_dedicated_gpu,
                "use-gamemode", &use_gamemode,
                "use-mangohud", &use_mangohud,
                "play-seconds", &play_seconds,
                "last-played-at", &last_played_at,
                "launch-count", &launch_count,
                "crash-count", &crash_count,
                NULL);

  g_autofree char *id = g_uuid_string_random ();
  g_autofree char *raw_name = (new_name != NULL && new_name[0] != '\0')
    ? g_strdup (new_name)
    : g_strdup_printf (_("Copy of %s"), source_name);
  g_autofree char *name = nuvashalauncher_instance_sanitize_name (raw_name);
  g_autofree char *unique_name = unique_instance_name (self, name);
  g_autofree char *directory = unused_instance_directory (self, unique_name);
  g_autofree char *canonical = NULL;
  g_autoptr (GError) local_error = NULL;

   if (!check_instance_directory (self, directory, NULL, &canonical, &local_error))
     {
       nuvashalauncher_task_scope_return_error (task_scope, g_steal_pointer (&local_error));
       return nuvashalauncher_task_scope_ref (task_scope);
     }

  g_free (directory);
  directory = g_steal_pointer (&canonical);

  g_autoptr (NuvashaLauncherInstance) copy =
     nuvashalauncher_instance_new (id, unique_name, directory, minecraft_version, loader,
                      &local_error);

   if (copy == NULL)
     {
       nuvashalauncher_task_scope_return_error (task_scope, g_steal_pointer (&local_error));
        return nuvashalauncher_task_scope_ref (task_scope);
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

  g_object_set (copy,
                "loader-version", loader_version,
                "icon", icon,
                "java-path", java_path,
                "jvm-args", jvm_args,
                "memory-mib", memory_mib,
                "min-memory-mib", min_memory_mib,
                "permgen-mib", permgen_mib,
                "account-id", account_id,
                "game-width", game_width,
                "game-height", game_height,
                "game-fullscreen", game_fullscreen,
                "use-dedicated-gpu", use_dedicated_gpu,
                "use-gamemode", use_gamemode,
                "use-mangohud", use_mangohud,
                "created-at", g_get_real_time () / G_USEC_PER_SEC,
                NULL);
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
        return nuvashalauncher_task_scope_ref (task_scope);
    }

  char *stage = nuvashalauncher_fs_make_temporary_directory (
    self->instances_dir, ".nuvashalauncher-copy-XXXXXX", &local_error);
  if (stage == NULL)
    {
      nuvashalauncher_task_scope_return_error (task_scope, g_steal_pointer (&local_error));
      return nuvashalauncher_task_scope_ref (task_scope);
    }

  DuplicateData *data = g_new0 (DuplicateData, 1);
  data->self = g_object_ref (self);
  data->task = g_object_ref (task);
  data->scope = nuvashalauncher_task_scope_ref (task_scope);
  data->copy = g_steal_pointer (&copy);
  data->stage = stage;

  g_autoptr (GFile) source_file = g_file_new_for_path (source_directory);
  g_autoptr (GFile) copy_file = g_file_new_build_filename (stage, "instance", NULL);

  data->copy_scope = nuvashalauncher_fs_copy_tree_filtered_async (
    source_file, copy_file,
    duplicate_copy_filter,
    GUINT_TO_POINTER ((guint) flags), NULL,
    duplicate_copy_ready, data);
  nuvashalauncher_task_scope_follow_cancellable (
    data->copy_scope, nuvashalauncher_task_scope_get_cancellable (task_scope));
  return nuvashalauncher_task_scope_ref (task_scope);
}

NuvashaLauncherTaskScope *
nuvashalauncher_instance_manager_duplicate_async (NuvashaLauncherInstanceManager *self,
                                      NuvashaLauncherInstance *source_instance,
                                      GAsyncReadyCallback callback,
                                      gpointer user_data)
{
  return nuvashalauncher_instance_manager_duplicate_with_options_async (
    self, source_instance, NULL,
    NUVASHALAUNCHER_DUPLICATE_ALL & ~NUVASHALAUNCHER_DUPLICATE_STATS,
    callback, user_data);
}

NuvashaLauncherInstance *
nuvashalauncher_instance_manager_duplicate_finish (NuvashaLauncherInstanceManager *self,
                                       GAsyncResult *result,
                                       GError **error)
{
  g_return_val_if_fail (g_task_is_valid (result, self), NULL);

  return g_task_propagate_pointer (G_TASK (result), error);
}

static NuvashaLauncherTaskScope *
delete_tree_async (GFile *file, GCancellable *cancellable,
                   GAsyncReadyCallback callback, gpointer user_data)
{
  g_autofree char *path = g_file_get_path (file);
  NuvashaLauncherTaskScope *scope =
    nuvashalauncher_fs_remove_tree_async (path, callback, user_data);

  if (cancellable != NULL)
    nuvashalauncher_task_scope_follow_cancellable (scope, cancellable);
  return scope;
}

static gboolean
delete_tree_finish (GAsyncResult *result, GError **error)
{
  g_return_val_if_fail (nuvashalauncher_task_result_is_valid (result, "nuvashalauncher-task-scope"), FALSE);

  return g_task_propagate_boolean (G_TASK (result), error);
}

/* ---------------------------------------------------------- *
 * Delete
 * ---------------------------------------------------------- */

typedef struct
{
  NuvashaLauncherInstanceManager *self;
  GTask *task;
  NuvashaLauncherTaskScope *scope;
  NuvashaLauncherTaskScope *tree_scope;
  NuvashaLauncherInstance *instance;
} DeleteData;

static void
delete_data_free (DeleteData *data)
{
  g_clear_object (&data->task);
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

  if (!delete_tree_finish (result, &error))
    {
      /* The directory is still there, so keep the instance. */
      delete_data_return_error (data, g_steal_pointer (&error));
      return;
    }

  if (!remove_instance_and_save (data->self, data->instance, &error))
    {
      if (g_error_matches (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                           NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_NOT_FOUND))
        {
          g_clear_error (&error);
          nuvashalauncher_task_scope_return_boolean_deferred (data->scope, TRUE);
          delete_data_free (data);
          return;
        }
      delete_data_return_error (data, g_steal_pointer (&error));
      return;
    }

  nuvashalauncher_task_scope_return_boolean_deferred (data->scope, TRUE);
  delete_data_free (data);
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

  g_autoptr (GTask) task = g_task_new (self, NULL, callback, user_data);
  nuvashalauncher_task_scope_attach_task (task);
  NuvashaLauncherTaskScope *task_scope = g_object_get_data (G_OBJECT (task),
                                                 "nuvashalauncher-task-scope");
  if (nuvashalauncher_instance_is_updating_modpack (instance))
    {
      nuvashalauncher_task_scope_return_error (task_scope,
        g_error_new_literal (G_IO_ERROR, G_IO_ERROR_BUSY, "the instance is updating its modpack"));
      return nuvashalauncher_task_scope_ref (task_scope);
    }

  if (!g_list_store_find (self->instances, instance, NULL))
    {
      nuvashalauncher_task_scope_return_error (
        task_scope,
        g_error_new_literal (NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                             NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_NOT_FOUND,
                             "the instance is not registered"));
       return nuvashalauncher_task_scope_ref (task_scope);
    }

  if (!delete_directory)
    {
      g_autoptr (GError) error = NULL;

      if (!remove_instance_and_save (self, instance, &error))
         nuvashalauncher_task_scope_return_error (task_scope, g_steal_pointer (&error));
       else
         nuvashalauncher_task_scope_return_boolean (task_scope, TRUE);

       return nuvashalauncher_task_scope_ref (task_scope);
    }

  g_autofree char *directory = instance_directory (instance);
  g_autoptr (GFile) file = g_file_new_for_path (directory);

  DeleteData *data = g_new0 (DeleteData, 1);
  data->self = g_object_ref (self);
  data->task = g_object_ref (task);
    data->scope = nuvashalauncher_task_scope_ref (task_scope);
  nuvashalauncher_instance_track_file_change (instance, TRUE);
  data->instance = g_object_ref (instance);

  data->tree_scope = delete_tree_async (file,
                                        nuvashalauncher_task_scope_get_cancellable (task_scope),
                                        delete_directory_ready,
                                        data);
  return nuvashalauncher_task_scope_ref (task_scope);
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
 * The files are copied to the new place first and the metadata is
 * written only once they are all there, so a move that fails leaves the
 * old directory and the stored path exactly as they were. The old copy is
 * removed at the very end: a directory that outlives the change is a
 * leftover, while a directory that went before the metadata did would be
 * files with nothing pointing at them.
 * ---------------------------------------------------------- */

gboolean
nuvashalauncher_instance_manager_check_new_directory (NuvashaLauncherInstanceManager  *self,
                                          NuvashaLauncherInstance         *instance,
                                          const char          *directory,
                                          char               **canonical,
                                          GError             **error)
{
  g_autofree char *path = NULL;
  g_autofree char *current = NULL;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (self), FALSE);
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE (instance), FALSE);
  g_return_val_if_fail (canonical == NULL || *canonical == NULL, FALSE);

  if (!g_list_store_find (self->instances, instance, NULL))
    {
      g_set_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                   NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_NOT_FOUND,
                   "the instance is not registered");
      return FALSE;
    }

  if (!check_instance_directory (self, directory, instance, &path, error))
    return FALSE;

  g_object_get (instance, "directory", &current, NULL);

  /* The directory it already has is not a change, and asking for it
     would move a directory onto itself. */
  if (g_strcmp0 (path, current) == 0)
    {
      g_set_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                   NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_INVALID_PATH,
                   "the directory is already \"%s\"", path);
      return FALSE;
    }

  /* An existing directory is not touched: something else put it there
     and the files of this instance must not land on top of it. */
  if (g_file_test (path, G_FILE_TEST_EXISTS))
    {
      g_set_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                   NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_INVALID_PATH,
                   "\"%s\" already exists", path);
      return FALSE;
    }

  /* The directory the new one hangs off has to be there already. Left to
     find out during the copy, this would be reported as a file that
     cannot be written, which says nothing about why. */
  {
    g_autofree char *parent = g_path_get_dirname (path);

    if (!g_file_test (parent, G_FILE_TEST_IS_DIR))
      {
        g_set_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                     NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_INVALID_PATH,
                     "the directory \"%s\" does not exist", parent);
        return FALSE;
      }
  }

  if (canonical != NULL)
    *canonical = g_steal_pointer (&path);

  return TRUE;
}

typedef struct
{
  NuvashaLauncherInstanceManager *self;
  GTask *task;
  NuvashaLauncherTaskScope *scope;
  NuvashaLauncherTaskScope *copy_scope;
  NuvashaLauncherTaskScope *tree_scope;
  NuvashaLauncherInstance *instance;

  char *old_directory;
  char *new_directory;
  char *old_icon;
  char *new_icon;
  GFile *destination;
  GError *undo_error; /* the failure the undo is cleaning up after */
} MoveData;

static void
move_data_free (MoveData *data)
{
  g_clear_object (&data->task);
  nuvashalauncher_task_scope_unref (data->scope);
  if (data->copy_scope != NULL)
    nuvashalauncher_task_scope_unref (data->copy_scope);
  if (data->tree_scope != NULL)
    nuvashalauncher_task_scope_unref (data->tree_scope);
  g_clear_object (&data->self);
  nuvashalauncher_instance_track_file_change (data->instance, FALSE);
  g_clear_object (&data->instance);
  g_clear_object (&data->destination);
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
  delete_tree_finish (result, &ignored);

  move_return_error (data, g_steal_pointer (&data->undo_error));
}

static void
move_undo (MoveData *data, gboolean restore_instance, GError *error)
{
  if (restore_instance)
    {
      nuvashalauncher_instance_set_directory (data->instance, data->old_directory, NULL);
      if (data->old_icon != NULL)
        nuvashalauncher_instance_set_string (data->instance, "icon", data->old_icon, NULL);
    }

  data->undo_error = error;

  if (data->destination != NULL)
    data->tree_scope = delete_tree_async (data->destination, NULL,
                                          move_undo_deleted, data);
  else
    move_return_error (data, g_steal_pointer (&data->undo_error));
}

/* Remove the old directory after a successful move. Cleanup failure does not
 * undo the completed move. */
static void
move_old_removed (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                  gpointer user_data)
{
  MoveData *data = user_data;
  g_autoptr (GError) error = NULL;

  if (!delete_tree_finish (result, &error))
    g_warning ("the old directory \"%s\" could not be removed: %s",
               data->old_directory, error->message);

  nuvashalauncher_task_scope_return_boolean_deferred (data->scope, TRUE);
  move_data_free (data);
}

static void
move_copy_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                 gpointer user_data)
{
  MoveData *data = user_data;
  g_autoptr (GError) error = NULL;

  if (!copy_tree_finish (result, &error))
    {
      move_undo (data, FALSE, g_steal_pointer (&error));
      return;
    }

  if (!g_list_store_find (data->self->instances, data->instance, NULL) ||
      instance_directory_is_used (data->self, data->instance, data->new_directory))
    {
      move_undo (data, FALSE,
                 g_error_new_literal (NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                                      NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_INVALID_PATH,
                                      "the instance or target directory is no longer available"));
      return;
    }

  /* The files are all in the new place; only now does the stored path
     change, and the file that records it is written whole. */
  nuvashalauncher_instance_set_directory (data->instance, data->new_directory, NULL);
  if (data->new_icon != NULL)
    nuvashalauncher_instance_set_string (data->instance, "icon", data->new_icon, NULL);

  if (!nuvashalauncher_instance_manager_save (data->self, &error) ||
      !instance_manager_flush_sync (data->self, &error))
    {
      move_undo (data, TRUE, g_steal_pointer (&error));
      return;
    }

  /* The old directory is now a second copy of a directory that exists.
     Taking it away is the last thing done. */
  {
    g_autoptr (GFile) old = g_file_new_for_path (data->old_directory);

    data->tree_scope = delete_tree_async (old, NULL, move_old_removed, data);
  }
}

NuvashaLauncherTaskScope *
nuvashalauncher_instance_manager_change_directory_async (NuvashaLauncherInstanceManager *self,
                                             NuvashaLauncherInstance *instance,
                                             const char *directory,
                                             GAsyncReadyCallback callback,
                                             gpointer user_data)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (self), NULL);
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE (instance), NULL);

  g_autoptr (GTask) task = g_task_new (self, NULL, callback, user_data);
  nuvashalauncher_task_scope_attach_task (task);
  NuvashaLauncherTaskScope *task_scope = g_object_get_data (G_OBJECT (task),
                                                 "nuvashalauncher-task-scope");
  if (nuvashalauncher_instance_is_updating_modpack (instance))
    {
      nuvashalauncher_task_scope_return_error (task_scope,
        g_error_new_literal (G_IO_ERROR, G_IO_ERROR_BUSY, "the instance is updating its modpack"));
      return nuvashalauncher_task_scope_ref (task_scope);
    }

  g_autofree char *path = NULL;
  g_autofree char *old_directory = NULL;
  g_autoptr (GError) local_error = NULL;

  if (!nuvashalauncher_instance_manager_check_new_directory (self, instance, directory,
                                                 &path, &local_error))
    {
       nuvashalauncher_task_scope_return_error (task_scope, g_steal_pointer (&local_error));
       return nuvashalauncher_task_scope_ref (task_scope);
    }

  g_object_get (instance, "directory", &old_directory, NULL);

  MoveData *data = g_new0 (MoveData, 1);
  data->self = g_object_ref (self);
  data->task = g_steal_pointer (&task);
  data->scope = nuvashalauncher_task_scope_ref (task_scope);
  nuvashalauncher_instance_track_file_change (instance, TRUE);
  data->instance = g_object_ref (instance);
   data->old_directory = g_steal_pointer (&old_directory);
   data->new_directory = g_strdup (path);
   data->destination = g_file_new_for_path (path);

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

  /* An instance whose directory is gone has nothing to move: create the new
     directory so the monitor sees it, then update and save the path. */
   if (!g_file_test (data->old_directory, G_FILE_TEST_IS_DIR))
     {
       if (!nuvashalauncher_fs_make_directory (data->new_directory, 0755, &local_error))
         {
           move_return_error (data, g_steal_pointer (&local_error));
           return nuvashalauncher_task_scope_ref (task_scope);
         }

       nuvashalauncher_instance_set_directory (instance, data->new_directory, NULL);
       if (data->new_icon != NULL)
         nuvashalauncher_instance_set_string (instance, "icon", data->new_icon, NULL);

       if (!nuvashalauncher_instance_manager_save (self, &local_error) ||
          !instance_manager_flush_sync (self, &local_error))
         {
           nuvashalauncher_fs_remove_tree (data->new_directory);
           nuvashalauncher_instance_set_directory (instance, data->old_directory, NULL);
           if (data->old_icon != NULL)
             nuvashalauncher_instance_set_string (instance, "icon", data->old_icon, NULL);
          move_return_error (data, g_steal_pointer (&local_error));
          return nuvashalauncher_task_scope_ref (task_scope);
        }

       nuvashalauncher_task_scope_return_boolean_deferred (data->scope, TRUE);
      move_data_free (data);
      return nuvashalauncher_task_scope_ref (task_scope);
    }

  /* Fast path: atomic same-filesystem rename() on the main thread (O(1)
   * metadata op, avoiding any GFileMonitor race with check_instance_directories). */
  if (g_rename (data->old_directory, data->new_directory) == 0)
    {
      nuvashalauncher_instance_set_directory (instance, data->new_directory, NULL);
      if (data->new_icon != NULL)
        nuvashalauncher_instance_set_string (instance, "icon", data->new_icon, NULL);

      if (!nuvashalauncher_instance_manager_save (self, &local_error) ||
          !instance_manager_flush_sync (self, &local_error))
        {
          nuvashalauncher_instance_set_directory (instance, data->old_directory, NULL);
          if (data->old_icon != NULL)
            nuvashalauncher_instance_set_string (instance, "icon", data->old_icon, NULL);
          if (g_rename (data->new_directory, data->old_directory) != 0)
            g_warning ("cannot restore renamed instance directory %s -> %s: %s",
                       data->new_directory, data->old_directory, g_strerror (errno));
          move_return_error (data, g_steal_pointer (&local_error));
          return nuvashalauncher_task_scope_ref (task_scope);
        }

      nuvashalauncher_task_scope_return_boolean_deferred (data->scope, TRUE);
      move_data_free (data);
      return nuvashalauncher_task_scope_ref (task_scope);
    }

  {
    int saved_errno = errno;
    if (saved_errno != EXDEV && saved_errno != EBUSY)
      {
        g_set_error (&local_error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                     NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_IO,
                     "cannot move \"%s\" to \"%s\": %s",
                     data->old_directory, data->new_directory,
                     g_strerror (saved_errno));
        move_return_error (data, g_steal_pointer (&local_error));
        return nuvashalauncher_task_scope_ref (task_scope);
      }
  }

  {
    g_autoptr (GFile) source = g_file_new_for_path (data->old_directory);

    data->copy_scope = copy_tree_async (source, data->destination,
                                        move_copy_ready, data);
    nuvashalauncher_task_scope_follow_cancellable (
      data->copy_scope, nuvashalauncher_task_scope_get_cancellable (task_scope));
  }
  return nuvashalauncher_task_scope_ref (task_scope);
}

gboolean
nuvashalauncher_instance_manager_change_directory_finish (NuvashaLauncherInstanceManager *self,
                                               GAsyncResult *result,
                                               GError **error)
{
  g_return_val_if_fail (g_task_is_valid (result, self), FALSE);

  return g_task_propagate_boolean (G_TASK (result), error);
}

/* ---------------------------------------------------------- *
 * Open folder
 * ---------------------------------------------------------- */

static void
open_folder_launch_ready (GObject *source G_GNUC_UNUSED,
                          GAsyncResult *result, gpointer user_data)
{
  GTask *task = user_data; /* holds its own reference */
  NuvashaLauncherTaskScope *scope = g_object_get_data (G_OBJECT (task),
                                           "nuvashalauncher-task-scope");
  g_autoptr (GError) error = NULL;

  if (g_app_info_launch_default_for_uri_finish (result, &error))
    nuvashalauncher_task_scope_return_boolean (scope, TRUE);
  else
    nuvashalauncher_task_scope_return_error (scope, g_steal_pointer (&error));

  g_object_unref (task);
}

NuvashaLauncherTaskScope *
nuvashalauncher_instance_manager_open_folder_async (NuvashaLauncherInstanceManager *self,
                                         NuvashaLauncherInstance *instance,
                                         GAsyncReadyCallback callback,
                                         gpointer user_data)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (self), NULL);
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE (instance), NULL);

  g_autoptr (GTask) task = g_task_new (self, NULL, callback, user_data);
   nuvashalauncher_task_scope_attach_task (task);
   NuvashaLauncherTaskScope *scope = g_object_get_data (G_OBJECT (task),
                                            "nuvashalauncher-task-scope");

  if (!g_list_store_find (self->instances, instance, NULL))
    {
      nuvashalauncher_task_scope_return_error (
        scope,
        g_error_new_literal (NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                             NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_NOT_FOUND,
                             "the instance is not registered"));
      return nuvashalauncher_task_scope_ref (scope);
    }

  g_autofree char *directory = instance_directory (instance);

  if (!g_file_test (directory, G_FILE_TEST_IS_DIR))
    {
      nuvashalauncher_task_scope_return_error (
        scope,
        g_error_new (NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                     NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_INVALID_PATH,
                     "the directory \"%s\" does not exist", directory));
      return nuvashalauncher_task_scope_ref (scope);
    }

  g_autoptr (GError) error = NULL;
  g_autofree char *uri = g_filename_to_uri (directory, NULL, &error);

  if (uri == NULL)
    {
      nuvashalauncher_task_scope_return_error (scope, g_steal_pointer (&error));
      return nuvashalauncher_task_scope_ref (scope);
    }

  g_app_info_launch_default_for_uri_async (
    uri, NULL, nuvashalauncher_task_scope_get_cancellable (scope),
                                            open_folder_launch_ready,
                                            g_object_ref (task));
  return nuvashalauncher_task_scope_ref (scope);
}

gboolean
nuvashalauncher_instance_manager_open_folder_finish (NuvashaLauncherInstanceManager *self,
                                         GAsyncResult *result,
                                         GError **error)
{
  g_return_val_if_fail (g_task_is_valid (result, self), FALSE);

  return g_task_propagate_boolean (G_TASK (result), error);
}
