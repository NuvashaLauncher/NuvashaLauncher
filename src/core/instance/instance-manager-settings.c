/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Property mutators and session tracking for NuvashaLauncherInstanceManager. */
#include "instance-manager-private.h"
#include "util/i18n.h"
#include "util/settings.h"

gboolean
nuvashalauncher_instance_manager_rename (NuvashaLauncherInstanceManager *self,
                             NuvashaLauncherInstance *instance,
                             const char *new_name,
                             GError **error)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (self), FALSE);
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE (instance), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  if (!g_list_store_find (self->instances, instance, NULL))
    {
      g_set_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                   NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_NOT_FOUND,
                   "the instance is not registered");
      return FALSE;
    }

  g_autofree char *old_name = NULL;
  g_object_get (instance, "name", &old_name, NULL);

  g_autofree char *stripped = nuvashalauncher_instance_normalize_name (new_name);

  if (stripped[0] == '\0' || !instance_name_is_usable (stripped))
    {
      const char *forbidden = instance_name_forbidden_character (stripped);

      g_set_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                   NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_INVALID_PATH,
                    stripped[0] == '\0'
                      ? _("the instance name is empty")
                      : forbidden != NULL
                        ? _("Instances cannot contain %s in their name")
                        : _("the instance name cannot be used as a directory name"),
                   stripped[0] == '\0' || forbidden == NULL
                     ? "" : forbidden);
      return FALSE;
    }

  if (instance_name_is_taken (self, instance, stripped))
    {
      g_set_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                   NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_INVALID_PATH,
                   "an instance with that name already exists");
      return FALSE;
    }

  g_autoptr (GError) local_error = NULL;

  if (!nuvashalauncher_instance_set_name (instance, stripped, &local_error))
    {
      nuvashalauncher_instance_set_name (instance, old_name, NULL);
      g_propagate_error (error, g_steal_pointer (&local_error));
      return FALSE;
    }

  if (!nuvashalauncher_instance_manager_save (self, error))
    {
      nuvashalauncher_instance_set_name (instance, old_name, NULL);
      return FALSE;
    }

  return TRUE;
}

gboolean
nuvashalauncher_instance_manager_set_string (NuvashaLauncherInstanceManager *self,
                                 NuvashaLauncherInstance *instance,
                                 const char *property,
                                 const char *value,
                                 GError **error)
{
  static const char *allowed[] = {
    "minecraft-version", "loader-version", "icon", "java-path", "jvm-args",
    "account-id",
    NULL
  };
  g_autofree char *old = NULL;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (self), FALSE);
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE (instance), FALSE);
  g_return_val_if_fail (property != NULL, FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  if (!g_list_store_find (self->instances, instance, NULL))
    {
      g_set_error_literal (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                           NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_NOT_FOUND,
                           "the instance is not registered");
      return FALSE;
    }

  gboolean known = FALSE;
  for (guint i = 0; allowed[i] != NULL; i++)
    known |= g_str_equal (property, allowed[i]);
  if (!known)
    {
      g_set_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                   NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_INVALID_PATH,
                   "instance property \"%s\" cannot be edited here", property);
      return FALSE;
    }

  g_object_get (instance, property, &old, NULL);
  if (!nuvashalauncher_instance_set_string (instance, property, value, error) ||
      !nuvashalauncher_instance_manager_save (self, error))
    {
      g_object_set (instance, property, old, NULL);
      return FALSE;
    }
  return TRUE;
}

gboolean
nuvashalauncher_instance_manager_set_memory_mib (NuvashaLauncherInstanceManager *self,
                                      NuvashaLauncherInstance *instance,
                                      guint memory_mib,
                                      GError **error)
{
  guint old = 0;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (self), FALSE);
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE (instance), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  if (!g_list_store_find (self->instances, instance, NULL))
    {
      g_set_error_literal (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                           NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_NOT_FOUND,
                           "the instance is not registered");
      return FALSE;
    }

  if (memory_mib > nuvashalauncher_settings_get_max_memory_mib ())
    {
      g_set_error_literal (error, NUVASHALAUNCHER_SETTINGS_ERROR,
                           NUVASHALAUNCHER_SETTINGS_ERROR_INVALID,
                           "the configured RAM exceeds the system limit");
      return FALSE;
    }

  guint old_min = 0;
  g_object_get (instance, "memory-mib", &old, "min-memory-mib", &old_min, NULL);
  guint new_min = (memory_mib > 0 && old_min > memory_mib) ? memory_mib : old_min;
  g_object_set (instance, "memory-mib", memory_mib, "min-memory-mib", new_min, NULL);
  if (!nuvashalauncher_instance_manager_save (self, error))
    {
      g_object_set (instance, "memory-mib", old, "min-memory-mib", old_min, NULL);
      return FALSE;
    }
  return TRUE;
}

gboolean
nuvashalauncher_instance_manager_set_min_memory_mib (NuvashaLauncherInstanceManager *self,
                                                     NuvashaLauncherInstance *instance,
                                                     guint min_memory_mib,
                                                     GError **error)
{
  guint old = 0;
  guint max_inst = 0;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (self), FALSE);
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE (instance), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  if (!g_list_store_find (self->instances, instance, NULL))
    {
      g_set_error_literal (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                           NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_NOT_FOUND,
                           "the instance is not registered");
      return FALSE;
    }

  if (min_memory_mib > nuvashalauncher_settings_get_max_memory_mib ())
    {
      g_set_error_literal (error, NUVASHALAUNCHER_SETTINGS_ERROR,
                           NUVASHALAUNCHER_SETTINGS_ERROR_INVALID,
                           "the configured minimum RAM exceeds the system limit");
      return FALSE;
    }

  g_object_get (instance, "min-memory-mib", &old, "memory-mib", &max_inst, NULL);
  if (max_inst > 0 && min_memory_mib > max_inst)
    {
      g_set_error_literal (error, NUVASHALAUNCHER_SETTINGS_ERROR,
                           NUVASHALAUNCHER_SETTINGS_ERROR_INVALID,
                           "the minimum RAM cannot exceed the maximum RAM");
      return FALSE;
    }

  g_object_set (instance, "min-memory-mib", min_memory_mib, NULL);
  if (!nuvashalauncher_instance_manager_save (self, error))
    {
      g_object_set (instance, "min-memory-mib", old, NULL);
      return FALSE;
    }
  return TRUE;
}

gboolean
nuvashalauncher_instance_manager_set_permgen_mib (NuvashaLauncherInstanceManager *self,
                                                  NuvashaLauncherInstance *instance,
                                                  guint permgen_mib,
                                                  GError **error)
{
  guint old = 0;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (self), FALSE);
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE (instance), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  if (!g_list_store_find (self->instances, instance, NULL))
    {
      g_set_error_literal (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                           NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_NOT_FOUND,
                           "the instance is not registered");
      return FALSE;
    }

  if (permgen_mib > 4096)
    {
      g_set_error_literal (error, NUVASHALAUNCHER_SETTINGS_ERROR,
                           NUVASHALAUNCHER_SETTINGS_ERROR_INVALID,
                           "the configured PermGen size exceeds the 4096 MiB limit");
      return FALSE;
    }

  g_object_get (instance, "permgen-mib", &old, NULL);
  g_object_set (instance, "permgen-mib", permgen_mib, NULL);
  if (!nuvashalauncher_instance_manager_save (self, error))
    {
      g_object_set (instance, "permgen-mib", old, NULL);
      return FALSE;
    }
  return TRUE;
}

gboolean
nuvashalauncher_instance_manager_set_window_settings (NuvashaLauncherInstanceManager *self,
                                                      NuvashaLauncherInstance *instance,
                                                      guint game_width,
                                                      guint game_height,
                                                      gint game_fullscreen,
                                                      GError **error)
{
  guint old_width = 0, old_height = 0;
  gint old_fullscreen = -1;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (self), FALSE);
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE (instance), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  if (!g_list_store_find (self->instances, instance, NULL))
    {
      g_set_error_literal (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                           NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_NOT_FOUND,
                           "the instance is not registered");
      return FALSE;
    }

  g_object_get (instance,
                "game-width", &old_width,
                "game-height", &old_height,
                "game-fullscreen", &old_fullscreen,
                NULL);
  g_object_set (instance,
                "game-width", game_width,
                "game-height", game_height,
                "game-fullscreen", game_fullscreen,
                NULL);
  if (!nuvashalauncher_instance_manager_save (self, error))
    {
      g_object_set (instance,
                    "game-width", old_width,
                    "game-height", old_height,
                    "game-fullscreen", old_fullscreen,
                    NULL);
      return FALSE;
    }
  return TRUE;
}

gboolean
nuvashalauncher_instance_manager_set_performance_settings (NuvashaLauncherInstanceManager *self,
                                                           NuvashaLauncherInstance *instance,
                                                           gint use_dedicated_gpu,
                                                           gint use_gamemode,
                                                           gint use_mangohud,
                                                           GError **error)
{
  gint old_gpu = -1, old_gm = -1, old_mh = -1;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (self), FALSE);
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE (instance), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  if (!g_list_store_find (self->instances, instance, NULL))
    {
      g_set_error_literal (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                           NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_NOT_FOUND,
                           "the instance is not registered");
      return FALSE;
    }

  g_object_get (instance,
                "use-dedicated-gpu", &old_gpu,
                "use-gamemode", &old_gm,
                "use-mangohud", &old_mh,
                NULL);
  g_object_set (instance,
                "use-dedicated-gpu", use_dedicated_gpu,
                "use-gamemode", use_gamemode,
                "use-mangohud", use_mangohud,
                NULL);
  if (!nuvashalauncher_instance_manager_save (self, error))
    {
      g_object_set (instance,
                    "use-dedicated-gpu", old_gpu,
                    "use-gamemode", old_gm,
                    "use-mangohud", old_mh,
                    NULL);
      return FALSE;
    }
  return TRUE;
}

static gboolean
ensure_registered (NuvashaLauncherInstanceManager *self,
                   NuvashaLauncherInstance *instance,
                   GError **error)
{
  if (g_list_store_find (self->instances, instance, NULL))
    return TRUE;

  g_set_error_literal (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                       NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_NOT_FOUND,
                       "the instance is not registered");
  return FALSE;
}

gboolean
nuvashalauncher_instance_manager_record_launch (NuvashaLauncherInstanceManager *self,
                                       NuvashaLauncherInstance *instance,
                                       GError **error)
{
  guint old_launches = 0;
  gint64 old_played = 0;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (self), FALSE);
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE (instance), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  if (!ensure_registered (self, instance, error))
    return FALSE;

  g_object_get (instance,
                "launch-count", &old_launches,
                "last-played-at", &old_played,
                NULL);
  g_object_set (instance,
                "launch-count", old_launches + 1,
                "last-played-at", g_get_real_time () / G_USEC_PER_SEC,
                NULL);
  if (!nuvashalauncher_instance_manager_save (self, error))
    {
      g_object_set (instance,
                    "launch-count", old_launches,
                    "last-played-at", old_played,
                    NULL);
      return FALSE;
    }
  return TRUE;
}

gboolean
nuvashalauncher_instance_manager_finish_session (NuvashaLauncherInstanceManager *self,
                                        NuvashaLauncherInstance *instance,
                                        guint64 seconds,
                                        gboolean crashed,
                                        GError **error)
{
  guint64 old_play = 0;
  gint64 old_played = 0;
  guint old_crashes = 0;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (self), FALSE);
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE (instance), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  if (!ensure_registered (self, instance, error))
    return FALSE;

  g_object_get (instance,
                "play-seconds", &old_play,
                "last-played-at", &old_played,
                "crash-count", &old_crashes,
                NULL);
  g_object_set (instance,
                "play-seconds", old_play + seconds,
                "last-played-at", g_get_real_time () / G_USEC_PER_SEC,
                "crash-count", crashed ? old_crashes + 1 : old_crashes,
                NULL);
  if (!nuvashalauncher_instance_manager_save (self, error))
    {
      g_object_set (instance,
                    "play-seconds", old_play,
                    "last-played-at", old_played,
                    "crash-count", old_crashes,
                    NULL);
      return FALSE;
    }
  return TRUE;
}

gboolean
nuvashalauncher_instance_manager_set_loader (NuvashaLauncherInstanceManager *self,
                                 NuvashaLauncherInstance *instance,
                                 NuvashaLauncherLoader loader,
                                 const char *version,
                                 GError **error)
{
  NuvashaLauncherLoader old_loader = NUVASHALAUNCHER_LOADER_VANILLA;
  g_autofree char *old_version = NULL;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (self), FALSE);
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE (instance), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  if (!g_list_store_find (self->instances, instance, NULL))
    {
      g_set_error_literal (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                           NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_NOT_FOUND,
                           "the instance is not registered");
      return FALSE;
    }

  g_object_get (instance, "loader", &old_loader, "loader-version", &old_version,
                NULL);
  if (!nuvashalauncher_instance_set_loader (instance, loader, version, error) ||
      !nuvashalauncher_instance_manager_save (self, error))
    {
      nuvashalauncher_instance_set_loader (instance, old_loader, old_version, NULL);
      return FALSE;
    }
  return TRUE;
}
