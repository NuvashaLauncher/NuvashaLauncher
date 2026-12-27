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
  if (!instance_manager_check_registered (self, instance, NULL, error))
    return FALSE;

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

  g_return_val_if_fail (property != NULL, FALSE);

  if (!instance_manager_check_registered (self, instance, NULL, error))
    return FALSE;

  if (!g_strv_contains (allowed, property))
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

  if (!instance_manager_check_registered (self, instance, NULL, error))
    return FALSE;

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

static gboolean
save_uint_setting (NuvashaLauncherInstanceManager *self, NuvashaLauncherInstance *instance,
                   const char *property, guint value, GError **error)
{
  guint previous;
  g_object_get (instance, property, &previous, NULL);
  g_object_set (instance, property, value, NULL);
  if (nuvashalauncher_instance_manager_save (self, error))
    return TRUE;

  g_object_set (instance, property, previous, NULL);
  return FALSE;
}

gboolean
nuvashalauncher_instance_manager_set_min_memory_mib (NuvashaLauncherInstanceManager *self,
                                                     NuvashaLauncherInstance *instance,
                                                     guint min_memory_mib,
                                                     GError **error)
{
  guint max_inst = 0;

  if (!instance_manager_check_registered (self, instance, NULL, error))
    return FALSE;

  if (min_memory_mib > nuvashalauncher_settings_get_max_memory_mib ())
    {
      g_set_error_literal (error, NUVASHALAUNCHER_SETTINGS_ERROR,
                           NUVASHALAUNCHER_SETTINGS_ERROR_INVALID,
                           "the configured minimum RAM exceeds the system limit");
      return FALSE;
    }

  g_object_get (instance, "memory-mib", &max_inst, NULL);
  if (max_inst > 0 && min_memory_mib > max_inst)
    {
      g_set_error_literal (error, NUVASHALAUNCHER_SETTINGS_ERROR,
                           NUVASHALAUNCHER_SETTINGS_ERROR_INVALID,
                           "the minimum RAM cannot exceed the maximum RAM");
      return FALSE;
    }

  return save_uint_setting (self, instance, "min-memory-mib", min_memory_mib, error);
}

gboolean
nuvashalauncher_instance_manager_set_permgen_mib (NuvashaLauncherInstanceManager *self,
                                                  NuvashaLauncherInstance *instance,
                                                  guint permgen_mib,
                                                  GError **error)
{
  if (!instance_manager_check_registered (self, instance, NULL, error))
    return FALSE;

  if (permgen_mib > NUVASHALAUNCHER_SETTINGS_MAX_PERMGEN_MIB)
    {
      g_set_error (error, NUVASHALAUNCHER_SETTINGS_ERROR, NUVASHALAUNCHER_SETTINGS_ERROR_INVALID,
                   "the configured PermGen size exceeds the %u MiB limit",
                   NUVASHALAUNCHER_SETTINGS_MAX_PERMGEN_MIB);
      return FALSE;
    }

  return save_uint_setting (self, instance, "permgen-mib", permgen_mib, error);
}

/* Both override groups are saved as a unit. Keep the signed "inherit"
 * values and unsigned window dimensions in their original property types. */
static gboolean
save_overrides (NuvashaLauncherInstanceManager *self, NuvashaLauncherInstance *instance,
                GError **error, const char *names[], GValue previous[], guint count)
{
  gboolean saved = nuvashalauncher_instance_manager_save (self, error);
  if (!saved)
    g_object_setv (G_OBJECT (instance), count, names, previous);
  for (guint i = 0; i < count; i++)
    g_value_unset (&previous[i]);
  return saved;
}

gboolean
nuvashalauncher_instance_manager_set_window_settings (NuvashaLauncherInstanceManager *self,
                                                      NuvashaLauncherInstance *instance,
                                                      guint game_width,
                                                      guint game_height,
                                                      gint game_fullscreen,
                                                      GError **error)
{
  if (!instance_manager_check_registered (self, instance, NULL, error))
    return FALSE;

  const char *names[] = { "game-width", "game-height", "game-fullscreen" };
  GValue previous[G_N_ELEMENTS (names)] = { G_VALUE_INIT };
  g_object_getv (G_OBJECT (instance), G_N_ELEMENTS (names), names, previous);
  g_object_set (instance, names[0], game_width,
                          names[1], game_height,
                          names[2], game_fullscreen, NULL);
  return save_overrides (self, instance, error, names, previous, G_N_ELEMENTS (names));
}

gboolean
nuvashalauncher_instance_manager_set_performance_settings (NuvashaLauncherInstanceManager *self,
                                                           NuvashaLauncherInstance *instance,
                                                           gint use_dedicated_gpu,
                                                           gint use_gamemode,
                                                           gint use_mangohud,
                                                           GError **error)
{
  if (!instance_manager_check_registered (self, instance, NULL, error))
    return FALSE;

  const char *names[] = { "use-dedicated-gpu", "use-gamemode", "use-mangohud" };
  GValue previous[G_N_ELEMENTS (names)] = { G_VALUE_INIT };
  g_object_getv (G_OBJECT (instance), G_N_ELEMENTS (names), names, previous);
  g_object_set (instance, names[0], use_dedicated_gpu,
                          names[1], use_gamemode,
                          names[2], use_mangohud, NULL);
  return save_overrides (self, instance, error, names, previous, G_N_ELEMENTS (names));
}

gboolean
nuvashalauncher_instance_manager_record_launch (NuvashaLauncherInstanceManager *self,
                                       NuvashaLauncherInstance *instance,
                                       GError **error)
{
  guint old_launches = 0;
  gint64 old_played = 0;

  if (!instance_manager_check_registered (self, instance, NULL, error))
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

  if (!instance_manager_check_registered (self, instance, NULL, error))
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

  if (!instance_manager_check_registered (self, instance, NULL, error))
    return FALSE;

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
