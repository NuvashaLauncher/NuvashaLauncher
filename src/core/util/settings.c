/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* NuvashaLauncherSettings: desktop preferences backed by GSettings. */

#include "settings.h"

#include <unistd.h>

/* The keys stored by the desktop settings schema. */
#define SHOW_UNSTABLE_VERSIONS_KEY "show-unstable-versions"
#define LOG_LINE_LIMIT_KEY "log-line-limit"
#define SHOW_UNSTABLE_LOADERS_KEY "show-unstable-loaders"
#define LANGUAGE_KEY "language"
#define CACHE_MODRINTH_API_RESPONSES_KEY "cache-modrinth-api-responses"
#define CACHE_EXPIRATION_KEY "cache-expiration"
#define EXPORT_METADATA_KEY "export-metadata"
#define DELETE_DEPENDENTS_KEY "delete-dependents"
#define DISABLE_DEPENDENTS_KEY "disable-dependents"
#define DEFAULT_MEMORY_MIB_KEY "default-memory-mib"
#define DEFAULT_JVM_ARGS_KEY "default-jvm-args"
#define DEFAULT_GAME_WIDTH_KEY "default-game-width"
#define DEFAULT_GAME_HEIGHT_KEY "default-game-height"
#define DEFAULT_GAME_FULLSCREEN_KEY "default-game-fullscreen"
#define DEFAULT_USE_DEDICATED_GPU_KEY "default-use-dedicated-gpu"
#define DEFAULT_USE_GAMEMODE_KEY "default-use-gamemode"
#define DEFAULT_USE_MANGOHUD_KEY "default-use-mangohud"

/* A stored limit below this is not a number a log can be trimmed to. */
#define LOG_LINE_LIMIT_FLOOR 1

struct _NuvashaLauncherSettings
{
  GObject parent_instance;

  gboolean show_unstable_versions;
  guint log_line_limit;
  gboolean show_unstable_loaders;
  char *language;
  gboolean cache_modrinth_api_responses;
  NuvashaLauncherSettingsCacheExpiration cache_expiration;
  gboolean export_metadata;
  gboolean delete_dependents;
  gboolean disable_dependents;
  guint default_memory_mib;
  char *default_jvm_args;
  guint default_game_width;
  guint default_game_height;
  gboolean default_game_fullscreen;
  gboolean default_use_dedicated_gpu;
  gboolean default_use_gamemode;
  gboolean default_use_mangohud;
  GSettings *desktop_settings;
  GSettingsSchema *desktop_schema;
};

enum {
  PROP_0,
  PROP_SHOW_UNSTABLE_VERSIONS,
  PROP_LOG_LINE_LIMIT,
  PROP_SHOW_UNSTABLE_LOADERS,
  PROP_CACHE_MODRINTH_API_RESPONSES,
  PROP_EXPORT_METADATA,
  PROP_DELETE_DEPENDENTS,
  PROP_DISABLE_DEPENDENTS,
  PROP_DEFAULT_MEMORY_MIB,
  PROP_DEFAULT_GAME_WIDTH,
  PROP_DEFAULT_GAME_HEIGHT,
  PROP_DEFAULT_GAME_FULLSCREEN,
  PROP_DEFAULT_USE_DEDICATED_GPU,
  PROP_DEFAULT_USE_GAMEMODE,
  PROP_DEFAULT_USE_MANGOHUD,
  PROP_LANGUAGE,
  PROP_CACHE_EXPIRATION,
  PROP_DEFAULT_JVM_ARGS,
  N_PROPS
};

static GParamSpec *settings_props[N_PROPS];

G_DEFINE_FINAL_TYPE (NuvashaLauncherSettings, nuvashalauncher_settings, G_TYPE_OBJECT)

static gboolean
has_schema_key (NuvashaLauncherSettings *self, const char *key)
{
  return self->desktop_settings != NULL &&
         self->desktop_schema != NULL &&
         g_settings_schema_has_key (self->desktop_schema, key);
}

GQuark
nuvashalauncher_settings_error_quark (void)
{
  return g_quark_from_static_string ("nuvashalauncher-settings-error");
}

/* Settings are owned by the desktop settings backend. */
static void
load (NuvashaLauncherSettings *self)
{
  if (self->desktop_settings == NULL || self->desktop_schema == NULL)
    return;

  if (has_schema_key (self, SHOW_UNSTABLE_VERSIONS_KEY))
    self->show_unstable_versions = g_settings_get_boolean (
      self->desktop_settings, SHOW_UNSTABLE_VERSIONS_KEY);
  if (has_schema_key (self, LOG_LINE_LIMIT_KEY))
    self->log_line_limit = MAX (LOG_LINE_LIMIT_FLOOR,
                                g_settings_get_uint (self->desktop_settings,
                                                     LOG_LINE_LIMIT_KEY));
  if (has_schema_key (self, SHOW_UNSTABLE_LOADERS_KEY))
    self->show_unstable_loaders = g_settings_get_boolean (
      self->desktop_settings, SHOW_UNSTABLE_LOADERS_KEY);
  if (has_schema_key (self, LANGUAGE_KEY))
    {
      g_free (self->language);
      self->language = g_settings_get_string (self->desktop_settings, LANGUAGE_KEY);
    }
  if (has_schema_key (self, CACHE_MODRINTH_API_RESPONSES_KEY))
    self->cache_modrinth_api_responses = g_settings_get_boolean (
      self->desktop_settings, CACHE_MODRINTH_API_RESPONSES_KEY);
  if (has_schema_key (self, CACHE_EXPIRATION_KEY))
    {
      guint exp = g_settings_get_uint (self->desktop_settings, CACHE_EXPIRATION_KEY);
      if (exp == NUVASHALAUNCHER_SETTINGS_CACHE_EXPIRATION_1_HOUR ||
          exp == NUVASHALAUNCHER_SETTINGS_CACHE_EXPIRATION_6_HOURS ||
          exp == NUVASHALAUNCHER_SETTINGS_CACHE_EXPIRATION_1_DAY ||
          exp == NUVASHALAUNCHER_SETTINGS_CACHE_EXPIRATION_7_DAYS)
        self->cache_expiration = (NuvashaLauncherSettingsCacheExpiration) exp;
      else
        self->cache_expiration = NUVASHALAUNCHER_SETTINGS_DEFAULT_CACHE_EXPIRATION;
    }
  if (has_schema_key (self, EXPORT_METADATA_KEY))
    self->export_metadata = g_settings_get_boolean (
      self->desktop_settings, EXPORT_METADATA_KEY);
  if (has_schema_key (self, DELETE_DEPENDENTS_KEY))
    self->delete_dependents = g_settings_get_boolean (
      self->desktop_settings, DELETE_DEPENDENTS_KEY);
  if (has_schema_key (self, DISABLE_DEPENDENTS_KEY))
    self->disable_dependents = g_settings_get_boolean (
      self->desktop_settings, DISABLE_DEPENDENTS_KEY);
  if (has_schema_key (self, DEFAULT_MEMORY_MIB_KEY))
    {
      guint mem = g_settings_get_uint (self->desktop_settings, DEFAULT_MEMORY_MIB_KEY);
      guint max_mem = nuvashalauncher_settings_get_max_memory_mib ();
      self->default_memory_mib = (mem >= 512 && mem <= max_mem)
        ? mem : MIN (NUVASHALAUNCHER_SETTINGS_DEFAULT_MEMORY_MIB, max_mem);
    }
  if (has_schema_key (self, DEFAULT_JVM_ARGS_KEY))
    {
      g_free (self->default_jvm_args);
      self->default_jvm_args = g_settings_get_string (self->desktop_settings, DEFAULT_JVM_ARGS_KEY);
    }
  if (has_schema_key (self, DEFAULT_GAME_WIDTH_KEY))
    {
      guint w = g_settings_get_uint (self->desktop_settings, DEFAULT_GAME_WIDTH_KEY);
      self->default_game_width = (w >= 320 && w <= 7680)
        ? w : NUVASHALAUNCHER_SETTINGS_DEFAULT_GAME_WIDTH;
    }
  if (has_schema_key (self, DEFAULT_GAME_HEIGHT_KEY))
    {
      guint h = g_settings_get_uint (self->desktop_settings, DEFAULT_GAME_HEIGHT_KEY);
      self->default_game_height = (h >= 240 && h <= 4320)
        ? h : NUVASHALAUNCHER_SETTINGS_DEFAULT_GAME_HEIGHT;
    }
  if (has_schema_key (self, DEFAULT_GAME_FULLSCREEN_KEY))
    self->default_game_fullscreen = g_settings_get_boolean (
      self->desktop_settings, DEFAULT_GAME_FULLSCREEN_KEY);
  if (has_schema_key (self, DEFAULT_USE_DEDICATED_GPU_KEY))
    self->default_use_dedicated_gpu = g_settings_get_boolean (
      self->desktop_settings, DEFAULT_USE_DEDICATED_GPU_KEY);
  if (has_schema_key (self, DEFAULT_USE_GAMEMODE_KEY))
    self->default_use_gamemode = g_settings_get_boolean (
      self->desktop_settings, DEFAULT_USE_GAMEMODE_KEY);
  if (has_schema_key (self, DEFAULT_USE_MANGOHUD_KEY))
    self->default_use_mangohud = g_settings_get_boolean (
      self->desktop_settings, DEFAULT_USE_MANGOHUD_KEY);
}

static gboolean
save_boolean (NuvashaLauncherSettings *self, const char *key, gboolean value, GError **error)
{
  if (has_schema_key (self, key) &&
      !g_settings_set_boolean (self->desktop_settings, key, value))
    {
      g_set_error (error, NUVASHALAUNCHER_SETTINGS_ERROR, NUVASHALAUNCHER_SETTINGS_ERROR_IO,
                   "cannot save setting \"%s\"", key);
      return FALSE;
    }
  return TRUE;
}

static gboolean
save_uint (NuvashaLauncherSettings *self, const char *key, guint value, GError **error)
{
  if (has_schema_key (self, key) &&
      !g_settings_set_uint (self->desktop_settings, key, value))
    {
      g_set_error (error, NUVASHALAUNCHER_SETTINGS_ERROR, NUVASHALAUNCHER_SETTINGS_ERROR_IO,
                   "cannot save setting \"%s\"", key);
      return FALSE;
    }
  return TRUE;
}

static gboolean
save_string (NuvashaLauncherSettings *self, const char *key, const char *value, GError **error)
{
  if (has_schema_key (self, key) &&
      !g_settings_set_string (self->desktop_settings, key,
                              value != NULL ? value : ""))
    {
      g_set_error (error, NUVASHALAUNCHER_SETTINGS_ERROR, NUVASHALAUNCHER_SETTINGS_ERROR_IO,
                   "cannot save setting \"%s\"", key);
      return FALSE;
    }
  return TRUE;
}

NuvashaLauncherSettings *
nuvashalauncher_settings_new (void)
{
  return g_object_new (NUVASHALAUNCHER_TYPE_SETTINGS, NULL);
}

gboolean
nuvashalauncher_settings_get_export_metadata (NuvashaLauncherSettings *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), TRUE);

  return self->export_metadata;
}

gboolean
nuvashalauncher_settings_set_export_metadata (NuvashaLauncherSettings *self, gboolean value,
                                  GError **error)
{
  gboolean previous;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  previous = self->export_metadata;
  self->export_metadata = value;
  if (save_boolean (self, EXPORT_METADATA_KEY, value, error))
    {
      if (previous != value)
        g_object_notify_by_pspec (G_OBJECT (self), settings_props[PROP_EXPORT_METADATA]);
      return TRUE;
    }

  self->export_metadata = previous;
  return FALSE;
}

gboolean
nuvashalauncher_settings_get_delete_dependents (NuvashaLauncherSettings *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), FALSE);
  return self->delete_dependents;
}

gboolean
nuvashalauncher_settings_set_delete_dependents (NuvashaLauncherSettings *self, gboolean value,
                                    GError **error)
{
  gboolean previous;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  previous = self->delete_dependents;
  self->delete_dependents = value;
  if (save_boolean (self, DELETE_DEPENDENTS_KEY, value, error))
    {
      if (previous != value)
        g_object_notify_by_pspec (G_OBJECT (self), settings_props[PROP_DELETE_DEPENDENTS]);
      return TRUE;
    }

  self->delete_dependents = previous;
  return FALSE;
}

gboolean
nuvashalauncher_settings_get_disable_dependents (NuvashaLauncherSettings *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), FALSE);
  return self->disable_dependents;
}

gboolean
nuvashalauncher_settings_set_disable_dependents (NuvashaLauncherSettings *self, gboolean value,
                                                 GError **error)
{
  gboolean previous;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  previous = self->disable_dependents;
  self->disable_dependents = value;
  if (save_boolean (self, DISABLE_DEPENDENTS_KEY, value, error))
    {
      if (previous != value)
        g_object_notify_by_pspec (G_OBJECT (self), settings_props[PROP_DISABLE_DEPENDENTS]);
      return TRUE;
    }

  self->disable_dependents = previous;
  return FALSE;
}

gboolean
nuvashalauncher_settings_get_show_unstable_versions (NuvashaLauncherSettings *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), FALSE);

  return self->show_unstable_versions;
}

gboolean
nuvashalauncher_settings_set_show_unstable_versions (NuvashaLauncherSettings *self,
                                           gboolean     value,
                                           GError     **error)
{
  gboolean previous;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  previous = self->show_unstable_versions;
  self->show_unstable_versions = value;

  if (save_boolean (self, SHOW_UNSTABLE_VERSIONS_KEY, value, error))
    {
      if (previous != value)
        g_object_notify_by_pspec (G_OBJECT (self), settings_props[PROP_SHOW_UNSTABLE_VERSIONS]);
      return TRUE;
    }

  /* The file did not change, so neither does the answer. */
  self->show_unstable_versions = previous;
  return FALSE;
}

guint
nuvashalauncher_settings_get_log_line_limit (NuvashaLauncherSettings *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), 0);

  return self->log_line_limit;
}

gboolean
nuvashalauncher_settings_set_log_line_limit (NuvashaLauncherSettings *self,
                                 guint        limit,
                                 GError     **error)
{
  guint previous;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  if (limit < LOG_LINE_LIMIT_FLOOR)
    {
      g_set_error (error, NUVASHALAUNCHER_SETTINGS_ERROR, NUVASHALAUNCHER_SETTINGS_ERROR_INVALID,
                   "the log of a running game keeps at least %d line",
                   LOG_LINE_LIMIT_FLOOR);
      return FALSE;
    }

  previous = self->log_line_limit;
  self->log_line_limit = limit;

  if (save_uint (self, LOG_LINE_LIMIT_KEY, limit, error))
    {
      if (previous != limit)
        g_object_notify_by_pspec (G_OBJECT (self), settings_props[PROP_LOG_LINE_LIMIT]);
      return TRUE;
    }

  /* The file did not change, so neither does the answer. */
  self->log_line_limit = previous;
  return FALSE;
}

gboolean
nuvashalauncher_settings_get_show_unstable_loaders (NuvashaLauncherSettings *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), FALSE);

  return self->show_unstable_loaders;
}

gboolean
nuvashalauncher_settings_set_show_unstable_loaders (NuvashaLauncherSettings *self,
                                        gboolean     value,
                                        GError     **error)
{
  gboolean previous;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  previous = self->show_unstable_loaders;
  self->show_unstable_loaders = value;

  if (save_boolean (self, SHOW_UNSTABLE_LOADERS_KEY, value, error))
    {
      if (previous != value)
        g_object_notify_by_pspec (G_OBJECT (self), settings_props[PROP_SHOW_UNSTABLE_LOADERS]);
      return TRUE;
    }

  /* The file did not change, so neither does the answer. */
  self->show_unstable_loaders = previous;
  return FALSE;
}

const char *
nuvashalauncher_settings_get_language (NuvashaLauncherSettings *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), "system");

  return (self->language != NULL && *self->language != '\0') ? self->language : "system";
}

gboolean
nuvashalauncher_settings_set_language (NuvashaLauncherSettings *self,
                           const char *language,
                           GError    **error)
{
  char *previous = NULL;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), FALSE);
  g_return_val_if_fail (language != NULL && *language != '\0', FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  previous = self->language;
  self->language = g_strdup (language);

  if (save_string (self, LANGUAGE_KEY, self->language, error))
    {
      g_free (previous);
      return TRUE;
    }

  g_free (self->language);
  self->language = previous;
  return FALSE;
}

gboolean
nuvashalauncher_settings_get_cache_modrinth_api_responses (NuvashaLauncherSettings *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), FALSE);

  return self->cache_modrinth_api_responses;
}

gboolean
nuvashalauncher_settings_set_cache_modrinth_api_responses (NuvashaLauncherSettings *self,
                                               gboolean     value,
                                               GError     **error)
{
  gboolean previous;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  previous = self->cache_modrinth_api_responses;
  self->cache_modrinth_api_responses = value;
  if (save_boolean (self, CACHE_MODRINTH_API_RESPONSES_KEY, value, error))
    {
      if (previous != value)
        g_object_notify_by_pspec (G_OBJECT (self), settings_props[PROP_CACHE_MODRINTH_API_RESPONSES]);
      return TRUE;
    }

  self->cache_modrinth_api_responses = previous;
  return FALSE;
}

NuvashaLauncherSettingsCacheExpiration
nuvashalauncher_settings_get_cache_expiration (NuvashaLauncherSettings *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self),
                        NUVASHALAUNCHER_SETTINGS_DEFAULT_CACHE_EXPIRATION);

  return self->cache_expiration;
}

gboolean
nuvashalauncher_settings_set_cache_expiration (NuvashaLauncherSettings *self,
                                   NuvashaLauncherSettingsCacheExpiration value,
                                   GError **error)
{
  NuvashaLauncherSettingsCacheExpiration previous;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  if (value != NUVASHALAUNCHER_SETTINGS_CACHE_EXPIRATION_1_HOUR &&
      value != NUVASHALAUNCHER_SETTINGS_CACHE_EXPIRATION_6_HOURS &&
      value != NUVASHALAUNCHER_SETTINGS_CACHE_EXPIRATION_1_DAY &&
      value != NUVASHALAUNCHER_SETTINGS_CACHE_EXPIRATION_7_DAYS)
    {
      g_set_error (error, NUVASHALAUNCHER_SETTINGS_ERROR, NUVASHALAUNCHER_SETTINGS_ERROR_INVALID,
                   "the cache expiration interval is not supported");
      return FALSE;
    }

  previous = self->cache_expiration;
  self->cache_expiration = value;
  if (save_uint (self, CACHE_EXPIRATION_KEY, value, error))
    return TRUE;

  self->cache_expiration = previous;
  return FALSE;
}

guint
nuvashalauncher_settings_get_max_memory_mib (void)
{
  long pages = sysconf (_SC_PHYS_PAGES);
  long page_size = sysconf (_SC_PAGESIZE);

  if (pages <= 0 || page_size <= 0 || (guint64) pages > G_MAXUINT64 / (guint64) page_size)
    return NUVASHALAUNCHER_SETTINGS_DEFAULT_MEMORY_MIB;

  guint64 total_mib = (guint64) pages * (guint64) page_size / (1024 * 1024);
  return (guint) CLAMP (total_mib, 512, 1048576);
}

guint
nuvashalauncher_settings_get_default_memory_mib (NuvashaLauncherSettings *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self),
                        NUVASHALAUNCHER_SETTINGS_DEFAULT_MEMORY_MIB);
  return self->default_memory_mib;
}

gboolean
nuvashalauncher_settings_set_default_memory_mib (NuvashaLauncherSettings *self,
                                                 guint value,
                                                 GError **error)
{
  guint previous;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  if (value < 512 || value > nuvashalauncher_settings_get_max_memory_mib ())
    {
      g_set_error (error, NUVASHALAUNCHER_SETTINGS_ERROR, NUVASHALAUNCHER_SETTINGS_ERROR_INVALID,
                   "the default RAM value is out of range");
      return FALSE;
    }

  previous = self->default_memory_mib;
  self->default_memory_mib = value;
  if (save_uint (self, DEFAULT_MEMORY_MIB_KEY, value, error))
    {
      if (previous != value)
        g_object_notify_by_pspec (G_OBJECT (self), settings_props[PROP_DEFAULT_MEMORY_MIB]);
      return TRUE;
    }

  self->default_memory_mib = previous;
  return FALSE;
}

const char *
nuvashalauncher_settings_get_default_jvm_args (NuvashaLauncherSettings *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), "");
  return self->default_jvm_args != NULL ? self->default_jvm_args : "";
}

gboolean
nuvashalauncher_settings_set_default_jvm_args (NuvashaLauncherSettings *self,
                                               const char *value,
                                               GError **error)
{
  char *previous;
  const char *next = value != NULL ? value : "";

  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  previous = self->default_jvm_args;
  self->default_jvm_args = g_strdup (next);
  if (save_string (self, DEFAULT_JVM_ARGS_KEY, next, error))
    {
      g_free (previous);
      return TRUE;
    }

  g_free (self->default_jvm_args);
  self->default_jvm_args = previous;
  return FALSE;
}

guint
nuvashalauncher_settings_get_default_game_width (NuvashaLauncherSettings *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self),
                        NUVASHALAUNCHER_SETTINGS_DEFAULT_GAME_WIDTH);
  return self->default_game_width;
}

gboolean
nuvashalauncher_settings_set_default_game_width (NuvashaLauncherSettings *self,
                                                 guint value,
                                                 GError **error)
{
  guint previous;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  if (value < 320 || value > 7680)
    {
      g_set_error (error, NUVASHALAUNCHER_SETTINGS_ERROR, NUVASHALAUNCHER_SETTINGS_ERROR_INVALID,
                   "the default window width is out of range");
      return FALSE;
    }

  previous = self->default_game_width;
  self->default_game_width = value;
  if (save_uint (self, DEFAULT_GAME_WIDTH_KEY, value, error))
    {
      if (previous != value)
        g_object_notify_by_pspec (G_OBJECT (self), settings_props[PROP_DEFAULT_GAME_WIDTH]);
      return TRUE;
    }

  self->default_game_width = previous;
  return FALSE;
}

guint
nuvashalauncher_settings_get_default_game_height (NuvashaLauncherSettings *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self),
                        NUVASHALAUNCHER_SETTINGS_DEFAULT_GAME_HEIGHT);
  return self->default_game_height;
}

gboolean
nuvashalauncher_settings_set_default_game_height (NuvashaLauncherSettings *self,
                                                  guint value,
                                                  GError **error)
{
  guint previous;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  if (value < 240 || value > 4320)
    {
      g_set_error (error, NUVASHALAUNCHER_SETTINGS_ERROR, NUVASHALAUNCHER_SETTINGS_ERROR_INVALID,
                   "the default window height is out of range");
      return FALSE;
    }

  previous = self->default_game_height;
  self->default_game_height = value;
  if (save_uint (self, DEFAULT_GAME_HEIGHT_KEY, value, error))
    {
      if (previous != value)
        g_object_notify_by_pspec (G_OBJECT (self), settings_props[PROP_DEFAULT_GAME_HEIGHT]);
      return TRUE;
    }

  self->default_game_height = previous;
  return FALSE;
}

gboolean
nuvashalauncher_settings_get_default_game_fullscreen (NuvashaLauncherSettings *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), FALSE);
  return self->default_game_fullscreen;
}

gboolean
nuvashalauncher_settings_set_default_game_fullscreen (NuvashaLauncherSettings *self,
                                                      gboolean value,
                                                      GError **error)
{
  gboolean previous;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  previous = self->default_game_fullscreen;
  self->default_game_fullscreen = value;
  if (save_boolean (self, DEFAULT_GAME_FULLSCREEN_KEY, value, error))
    {
      if (previous != value)
        g_object_notify_by_pspec (G_OBJECT (self), settings_props[PROP_DEFAULT_GAME_FULLSCREEN]);
      return TRUE;
    }

  self->default_game_fullscreen = previous;
  return FALSE;
}

gboolean
nuvashalauncher_settings_get_default_use_dedicated_gpu (NuvashaLauncherSettings *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), FALSE);
  return self->default_use_dedicated_gpu;
}

gboolean
nuvashalauncher_settings_set_default_use_dedicated_gpu (NuvashaLauncherSettings *self,
                                                        gboolean value,
                                                        GError **error)
{
  gboolean previous;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  previous = self->default_use_dedicated_gpu;
  self->default_use_dedicated_gpu = value;
  if (save_boolean (self, DEFAULT_USE_DEDICATED_GPU_KEY, value, error))
    {
      if (previous != value)
        g_object_notify_by_pspec (G_OBJECT (self), settings_props[PROP_DEFAULT_USE_DEDICATED_GPU]);
      return TRUE;
    }

  self->default_use_dedicated_gpu = previous;
  return FALSE;
}

gboolean
nuvashalauncher_settings_get_default_use_gamemode (NuvashaLauncherSettings *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), FALSE);
  return self->default_use_gamemode;
}

gboolean
nuvashalauncher_settings_set_default_use_gamemode (NuvashaLauncherSettings *self,
                                                   gboolean value,
                                                   GError **error)
{
  gboolean previous;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  previous = self->default_use_gamemode;
  self->default_use_gamemode = value;
  if (save_boolean (self, DEFAULT_USE_GAMEMODE_KEY, value, error))
    {
      if (previous != value)
        g_object_notify_by_pspec (G_OBJECT (self), settings_props[PROP_DEFAULT_USE_GAMEMODE]);
      return TRUE;
    }

  self->default_use_gamemode = previous;
  return FALSE;
}

gboolean
nuvashalauncher_settings_get_default_use_mangohud (NuvashaLauncherSettings *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), FALSE);
  return self->default_use_mangohud;
}

gboolean
nuvashalauncher_settings_set_default_use_mangohud (NuvashaLauncherSettings *self,
                                                   gboolean value,
                                                   GError **error)
{
  gboolean previous;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  previous = self->default_use_mangohud;
  self->default_use_mangohud = value;
  if (save_boolean (self, DEFAULT_USE_MANGOHUD_KEY, value, error))
    {
      if (previous != value)
        g_object_notify_by_pspec (G_OBJECT (self), settings_props[PROP_DEFAULT_USE_MANGOHUD]);
      return TRUE;
    }

  self->default_use_mangohud = previous;
  return FALSE;
}

static void
nuvashalauncher_settings_get_property (GObject    *object,
                                       guint       prop_id,
                                       GValue     *value,
                                       GParamSpec *pspec)
{
  NuvashaLauncherSettings *self = NUVASHALAUNCHER_SETTINGS (object);

  switch (prop_id)
    {
    case PROP_SHOW_UNSTABLE_VERSIONS:
      g_value_set_boolean (value, self->show_unstable_versions);
      break;
    case PROP_LOG_LINE_LIMIT:
      g_value_set_uint (value, self->log_line_limit);
      break;
    case PROP_SHOW_UNSTABLE_LOADERS:
      g_value_set_boolean (value, self->show_unstable_loaders);
      break;
    case PROP_CACHE_MODRINTH_API_RESPONSES:
      g_value_set_boolean (value, self->cache_modrinth_api_responses);
      break;
    case PROP_EXPORT_METADATA:
      g_value_set_boolean (value, self->export_metadata);
      break;
    case PROP_DELETE_DEPENDENTS:
      g_value_set_boolean (value, self->delete_dependents);
      break;
    case PROP_DISABLE_DEPENDENTS:
      g_value_set_boolean (value, self->disable_dependents);
      break;
    case PROP_DEFAULT_MEMORY_MIB:
      g_value_set_uint (value, self->default_memory_mib);
      break;
    case PROP_DEFAULT_GAME_WIDTH:
      g_value_set_uint (value, self->default_game_width);
      break;
    case PROP_DEFAULT_GAME_HEIGHT:
      g_value_set_uint (value, self->default_game_height);
      break;
    case PROP_DEFAULT_GAME_FULLSCREEN:
      g_value_set_boolean (value, self->default_game_fullscreen);
      break;
    case PROP_DEFAULT_USE_DEDICATED_GPU:
      g_value_set_boolean (value, self->default_use_dedicated_gpu);
      break;
    case PROP_DEFAULT_USE_GAMEMODE:
      g_value_set_boolean (value, self->default_use_gamemode);
      break;
    case PROP_DEFAULT_USE_MANGOHUD:
      g_value_set_boolean (value, self->default_use_mangohud);
      break;
    case PROP_LANGUAGE:
      g_value_set_string (value, self->language);
      break;
    case PROP_CACHE_EXPIRATION:
      g_value_set_uint (value, (guint) self->cache_expiration);
      break;
    case PROP_DEFAULT_JVM_ARGS:
      g_value_set_string (value, self->default_jvm_args);
      break;
    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
      break;
    }
}

static void
nuvashalauncher_settings_set_property (GObject      *object,
                                       guint         prop_id,
                                       const GValue *value,
                                       GParamSpec   *pspec)
{
  NuvashaLauncherSettings *self = NUVASHALAUNCHER_SETTINGS (object);

  switch (prop_id)
    {
    case PROP_SHOW_UNSTABLE_VERSIONS:
      nuvashalauncher_settings_set_show_unstable_versions (self, g_value_get_boolean (value), NULL);
      break;
    case PROP_LOG_LINE_LIMIT:
      nuvashalauncher_settings_set_log_line_limit (self, g_value_get_uint (value), NULL);
      break;
    case PROP_SHOW_UNSTABLE_LOADERS:
      nuvashalauncher_settings_set_show_unstable_loaders (self, g_value_get_boolean (value), NULL);
      break;
    case PROP_CACHE_MODRINTH_API_RESPONSES:
      nuvashalauncher_settings_set_cache_modrinth_api_responses (self, g_value_get_boolean (value), NULL);
      break;
    case PROP_EXPORT_METADATA:
      nuvashalauncher_settings_set_export_metadata (self, g_value_get_boolean (value), NULL);
      break;
    case PROP_DELETE_DEPENDENTS:
      nuvashalauncher_settings_set_delete_dependents (self, g_value_get_boolean (value), NULL);
      break;
    case PROP_DISABLE_DEPENDENTS:
      nuvashalauncher_settings_set_disable_dependents (self, g_value_get_boolean (value), NULL);
      break;
    case PROP_DEFAULT_MEMORY_MIB:
      nuvashalauncher_settings_set_default_memory_mib (self, g_value_get_uint (value), NULL);
      break;
    case PROP_DEFAULT_GAME_WIDTH:
      nuvashalauncher_settings_set_default_game_width (self, g_value_get_uint (value), NULL);
      break;
    case PROP_DEFAULT_GAME_HEIGHT:
      nuvashalauncher_settings_set_default_game_height (self, g_value_get_uint (value), NULL);
      break;
    case PROP_DEFAULT_GAME_FULLSCREEN:
      nuvashalauncher_settings_set_default_game_fullscreen (self, g_value_get_boolean (value), NULL);
      break;
    case PROP_DEFAULT_USE_DEDICATED_GPU:
      nuvashalauncher_settings_set_default_use_dedicated_gpu (self, g_value_get_boolean (value), NULL);
      break;
    case PROP_DEFAULT_USE_GAMEMODE:
      nuvashalauncher_settings_set_default_use_gamemode (self, g_value_get_boolean (value), NULL);
      break;
    case PROP_DEFAULT_USE_MANGOHUD:
      nuvashalauncher_settings_set_default_use_mangohud (self, g_value_get_boolean (value), NULL);
      break;
    case PROP_LANGUAGE:
      nuvashalauncher_settings_set_language (self, g_value_get_string (value), NULL);
      break;
    case PROP_CACHE_EXPIRATION:
      nuvashalauncher_settings_set_cache_expiration (
        self, (NuvashaLauncherSettingsCacheExpiration) g_value_get_uint (value), NULL);
      break;
    case PROP_DEFAULT_JVM_ARGS:
      nuvashalauncher_settings_set_default_jvm_args (self, g_value_get_string (value), NULL);
      break;
    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
      break;
    }
}

static void
nuvashalauncher_settings_dispose (GObject *object)
{
  NuvashaLauncherSettings *self = NUVASHALAUNCHER_SETTINGS (object);

  g_clear_pointer (&self->desktop_schema, g_settings_schema_unref);
  g_clear_object (&self->desktop_settings);

  G_OBJECT_CLASS (nuvashalauncher_settings_parent_class)->dispose (object);
}

static void
nuvashalauncher_settings_finalize (GObject *object)
{
  NuvashaLauncherSettings *self = NUVASHALAUNCHER_SETTINGS (object);

  g_clear_pointer (&self->language, g_free);
  g_clear_pointer (&self->default_jvm_args, g_free);

  G_OBJECT_CLASS (nuvashalauncher_settings_parent_class)->finalize (object);
}

static void
nuvashalauncher_settings_class_init (NuvashaLauncherSettingsClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);

  object_class->get_property = nuvashalauncher_settings_get_property;
  object_class->set_property = nuvashalauncher_settings_set_property;
  object_class->dispose = nuvashalauncher_settings_dispose;
  object_class->finalize = nuvashalauncher_settings_finalize;

  settings_props[PROP_SHOW_UNSTABLE_VERSIONS] = g_param_spec_boolean (
    SHOW_UNSTABLE_VERSIONS_KEY, NULL, NULL, FALSE,
    G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);
  settings_props[PROP_LOG_LINE_LIMIT] = g_param_spec_uint (
    LOG_LINE_LIMIT_KEY, NULL, NULL, LOG_LINE_LIMIT_FLOOR, G_MAXUINT,
    NUVASHALAUNCHER_SETTINGS_DEFAULT_LOG_LINE_LIMIT,
    G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);
  settings_props[PROP_SHOW_UNSTABLE_LOADERS] = g_param_spec_boolean (
    SHOW_UNSTABLE_LOADERS_KEY, NULL, NULL, FALSE,
    G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);
  settings_props[PROP_CACHE_MODRINTH_API_RESPONSES] = g_param_spec_boolean (
    CACHE_MODRINTH_API_RESPONSES_KEY, NULL, NULL, TRUE,
    G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);
  settings_props[PROP_EXPORT_METADATA] = g_param_spec_boolean (
    EXPORT_METADATA_KEY, NULL, NULL, FALSE,
    G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);
  settings_props[PROP_DELETE_DEPENDENTS] = g_param_spec_boolean (
    DELETE_DEPENDENTS_KEY, NULL, NULL, TRUE,
    G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);
  settings_props[PROP_DISABLE_DEPENDENTS] = g_param_spec_boolean (
    DISABLE_DEPENDENTS_KEY, NULL, NULL, FALSE,
    G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);
  settings_props[PROP_DEFAULT_MEMORY_MIB] = g_param_spec_uint (
    DEFAULT_MEMORY_MIB_KEY, NULL, NULL, 512, G_MAXUINT,
    NUVASHALAUNCHER_SETTINGS_DEFAULT_MEMORY_MIB,
    G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);
  settings_props[PROP_DEFAULT_GAME_WIDTH] = g_param_spec_uint (
    DEFAULT_GAME_WIDTH_KEY, NULL, NULL, 320, G_MAXUINT,
    NUVASHALAUNCHER_SETTINGS_DEFAULT_GAME_WIDTH,
    G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);
  settings_props[PROP_DEFAULT_GAME_HEIGHT] = g_param_spec_uint (
    DEFAULT_GAME_HEIGHT_KEY, NULL, NULL, 240, G_MAXUINT,
    NUVASHALAUNCHER_SETTINGS_DEFAULT_GAME_HEIGHT,
    G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);
  settings_props[PROP_DEFAULT_GAME_FULLSCREEN] = g_param_spec_boolean (
    DEFAULT_GAME_FULLSCREEN_KEY, NULL, NULL, FALSE,
    G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);
  settings_props[PROP_DEFAULT_USE_DEDICATED_GPU] = g_param_spec_boolean (
    DEFAULT_USE_DEDICATED_GPU_KEY, NULL, NULL, FALSE,
    G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);
  settings_props[PROP_DEFAULT_USE_GAMEMODE] = g_param_spec_boolean (
    DEFAULT_USE_GAMEMODE_KEY, NULL, NULL, FALSE,
    G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);
  settings_props[PROP_DEFAULT_USE_MANGOHUD] = g_param_spec_boolean (
    DEFAULT_USE_MANGOHUD_KEY, NULL, NULL, FALSE,
    G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);
  settings_props[PROP_LANGUAGE] = g_param_spec_string (
    LANGUAGE_KEY, NULL, NULL, "",
    G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);
  settings_props[PROP_CACHE_EXPIRATION] = g_param_spec_uint (
    CACHE_EXPIRATION_KEY, NULL, NULL, 0, G_MAXUINT,
    NUVASHALAUNCHER_SETTINGS_DEFAULT_CACHE_EXPIRATION,
    G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);
  settings_props[PROP_DEFAULT_JVM_ARGS] = g_param_spec_string (
    DEFAULT_JVM_ARGS_KEY, NULL, NULL, "",
    G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);

  g_object_class_install_properties (object_class, N_PROPS, settings_props);
}

static void
nuvashalauncher_settings_init (NuvashaLauncherSettings *self)
{
  self->desktop_settings = nuvashalauncher_settings_open_gsettings ();
  if (self->desktop_settings != NULL)
    g_object_get (self->desktop_settings, "settings-schema", &self->desktop_schema, NULL);

  self->show_unstable_versions = FALSE;
  self->log_line_limit = NUVASHALAUNCHER_SETTINGS_DEFAULT_LOG_LINE_LIMIT;
  self->show_unstable_loaders = FALSE;
  self->language = g_strdup ("");
  self->cache_modrinth_api_responses = TRUE;
  self->cache_expiration = NUVASHALAUNCHER_SETTINGS_DEFAULT_CACHE_EXPIRATION;
  self->export_metadata = FALSE;
  self->delete_dependents = TRUE;
  self->disable_dependents = FALSE;
  self->default_memory_mib = NUVASHALAUNCHER_SETTINGS_DEFAULT_MEMORY_MIB;
  self->default_jvm_args = g_strdup ("");
  self->default_game_width = NUVASHALAUNCHER_SETTINGS_DEFAULT_GAME_WIDTH;
  self->default_game_height = NUVASHALAUNCHER_SETTINGS_DEFAULT_GAME_HEIGHT;
  self->default_game_fullscreen = FALSE;
  self->default_use_dedicated_gpu = FALSE;
  self->default_use_gamemode = FALSE;
  self->default_use_mangohud = FALSE;

  if (self->desktop_settings != NULL)
    load (self);
}
