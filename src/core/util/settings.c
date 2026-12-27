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
#define DEFAULT_MEMORY_MIB_KEY "default-memory-mib"
#define DEFAULT_JVM_ARGS_KEY "default-jvm-args"
#define DEFAULT_GAME_WIDTH_KEY "default-game-width"
#define DEFAULT_GAME_HEIGHT_KEY "default-game-height"
#define DEFAULT_GAME_FULLSCREEN_KEY "default-game-fullscreen"
#define DEFAULT_USE_DEDICATED_GPU_KEY "default-use-dedicated-gpu"
#define DEFAULT_USE_GAMEMODE_KEY "default-use-gamemode"
#define DEFAULT_USE_MANGOHUD_KEY "default-use-mangohud"
#define DEFAULT_MIN_MEMORY_MIB_KEY "default-min-memory-mib"
#define DEFAULT_PERMGEN_MIB_KEY "default-permgen-mib"
#define HIDE_ON_LAUNCH_KEY "hide-on-launch"
#define SHOW_LOGS_ON_CRASH_KEY "show-logs-on-crash"
#define LOG_PASTE_SERVICE_KEY "log-paste-service"
#define CURSEFORGE_API_KEY "curseforge-api-key"
#define CONTENT_PROVIDER_KEY "content-provider"

static gboolean
log_paste_service_is_valid (const char *value)
{
  return g_strcmp0 (value, "mclogs") == 0 ||
         g_strcmp0 (value, "0x0st") == 0 ||
         g_strcmp0 (value, "dpaste") == 0;
}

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
  guint default_memory_mib;
  guint default_min_memory_mib;
  guint default_permgen_mib;
  char *default_jvm_args;
  guint default_game_width;
  guint default_game_height;
  gboolean default_game_fullscreen;
  gboolean default_use_dedicated_gpu;
  gboolean default_use_gamemode;
  gboolean default_use_mangohud;
  gboolean hide_on_launch;
  gboolean show_logs_on_crash;
  char *log_paste_service;
  char *curseforge_api_key;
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
  PROP_DEFAULT_MEMORY_MIB,
  PROP_DEFAULT_MIN_MEMORY_MIB,
  PROP_DEFAULT_PERMGEN_MIB,
  PROP_DEFAULT_GAME_WIDTH,
  PROP_DEFAULT_GAME_HEIGHT,
  PROP_DEFAULT_GAME_FULLSCREEN,
  PROP_DEFAULT_USE_DEDICATED_GPU,
  PROP_DEFAULT_USE_GAMEMODE,
  PROP_DEFAULT_USE_MANGOHUD,
  PROP_HIDE_ON_LAUNCH,
  PROP_SHOW_LOGS_ON_CRASH,
  PROP_LOG_PASTE_SERVICE,
  PROP_LANGUAGE,
  PROP_CACHE_EXPIRATION,
  PROP_DEFAULT_JVM_ARGS,
  PROP_CURSEFORGE_API_KEY,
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
  if (has_schema_key (self, DEFAULT_MEMORY_MIB_KEY))
    {
      guint mem = g_settings_get_uint (self->desktop_settings, DEFAULT_MEMORY_MIB_KEY);
      guint max_mem = nuvashalauncher_settings_get_max_memory_mib ();
      self->default_memory_mib = (mem >= NUVASHALAUNCHER_SETTINGS_MIN_MEMORY_MIB && mem <= max_mem)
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
      self->default_game_width = (w >= NUVASHALAUNCHER_SETTINGS_MIN_GAME_WIDTH && w <= NUVASHALAUNCHER_SETTINGS_MAX_GAME_WIDTH)
        ? w : NUVASHALAUNCHER_SETTINGS_DEFAULT_GAME_WIDTH;
    }
  if (has_schema_key (self, DEFAULT_GAME_HEIGHT_KEY))
    {
      guint h = g_settings_get_uint (self->desktop_settings, DEFAULT_GAME_HEIGHT_KEY);
      self->default_game_height = (h >= NUVASHALAUNCHER_SETTINGS_MIN_GAME_HEIGHT && h <= NUVASHALAUNCHER_SETTINGS_MAX_GAME_HEIGHT)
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
  if (has_schema_key (self, DEFAULT_MIN_MEMORY_MIB_KEY))
    {
      guint min_mem = g_settings_get_uint (self->desktop_settings, DEFAULT_MIN_MEMORY_MIB_KEY);
      guint max_mem = nuvashalauncher_settings_get_max_memory_mib ();
      self->default_min_memory_mib = min_mem <= max_mem ? min_mem : NUVASHALAUNCHER_SETTINGS_DEFAULT_MIN_MEMORY_MIB;
      if (self->default_min_memory_mib > self->default_memory_mib)
        self->default_min_memory_mib = self->default_memory_mib;
    }
  if (has_schema_key (self, DEFAULT_PERMGEN_MIB_KEY))
    {
      guint perm = g_settings_get_uint (self->desktop_settings, DEFAULT_PERMGEN_MIB_KEY);
      self->default_permgen_mib = perm <= NUVASHALAUNCHER_SETTINGS_MAX_PERMGEN_MIB
        ? perm : NUVASHALAUNCHER_SETTINGS_DEFAULT_PERMGEN_MIB;
    }
  if (has_schema_key (self, HIDE_ON_LAUNCH_KEY))
    self->hide_on_launch = g_settings_get_boolean (self->desktop_settings, HIDE_ON_LAUNCH_KEY);
  if (has_schema_key (self, SHOW_LOGS_ON_CRASH_KEY))
    self->show_logs_on_crash = g_settings_get_boolean (self->desktop_settings, SHOW_LOGS_ON_CRASH_KEY);
  if (has_schema_key (self, LOG_PASTE_SERVICE_KEY))
    {
      g_autofree char *svc = g_settings_get_string (self->desktop_settings, LOG_PASTE_SERVICE_KEY);
      g_free (self->log_paste_service);
      self->log_paste_service = g_strdup (log_paste_service_is_valid (svc) ? svc : "mclogs");
    }
  if (has_schema_key (self, CURSEFORGE_API_KEY))
    {
      g_autofree char *raw = g_settings_get_string (self->desktop_settings, CURSEFORGE_API_KEY);
      g_clear_pointer (&self->curseforge_api_key, g_free);
      if (raw != NULL)
        {
          g_strstrip (raw);
          gboolean valid = TRUE;
          for (const unsigned char *p = (const unsigned char *) raw; *p != '\0'; p++)
            {
              if (*p < 0x20 || *p == 0x7f)
                {
                  valid = FALSE;
                  break;
                }
            }
          if (valid && raw[0] != '\0')
            self->curseforge_api_key = g_steal_pointer (&raw);
        }
    }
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
set_boolean_setting (NuvashaLauncherSettings  *self,
                     gboolean                 *field,
                     const char               *key,
                     guint                     prop_id,
                     gboolean                  value,
                     GError                  **error)
{
  gboolean previous;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  previous = *field;
  *field = value;
  if (save_boolean (self, key, value, error))
    {
      if (previous != value)
        g_object_notify_by_pspec (G_OBJECT (self), settings_props[prop_id]);
      return TRUE;
    }

  *field = previous;
  return FALSE;
}

static gboolean
set_uint_setting (NuvashaLauncherSettings  *self,
                  guint                    *field,
                  const char               *key,
                  guint                     prop_id,
                  guint                     value,
                  GError                  **error)
{
  guint previous = *field;

  *field = value;
  if (save_uint (self, key, value, error))
    {
      if (previous != value)
        g_object_notify_by_pspec (G_OBJECT (self), settings_props[prop_id]);
      return TRUE;
    }

  *field = previous;
  return FALSE;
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
  return set_boolean_setting (self, &self->show_unstable_versions, SHOW_UNSTABLE_VERSIONS_KEY,
                              PROP_SHOW_UNSTABLE_VERSIONS, value, error);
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
  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  if (limit < LOG_LINE_LIMIT_FLOOR)
    {
      g_set_error (error, NUVASHALAUNCHER_SETTINGS_ERROR, NUVASHALAUNCHER_SETTINGS_ERROR_INVALID,
                   "the log of a running game keeps at least %d line",
                   LOG_LINE_LIMIT_FLOOR);
      return FALSE;
    }

  return set_uint_setting (self, &self->log_line_limit, LOG_LINE_LIMIT_KEY,
                           PROP_LOG_LINE_LIMIT, limit, error);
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
  return set_boolean_setting (self, &self->show_unstable_loaders, SHOW_UNSTABLE_LOADERS_KEY,
                              PROP_SHOW_UNSTABLE_LOADERS, value, error);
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
  return (guint) CLAMP (total_mib, NUVASHALAUNCHER_SETTINGS_MIN_MEMORY_MIB, NUVASHALAUNCHER_SETTINGS_MAX_MEMORY_MIB);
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

  if (value < NUVASHALAUNCHER_SETTINGS_MIN_MEMORY_MIB || value > nuvashalauncher_settings_get_max_memory_mib ())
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
      if (self->default_min_memory_mib > value)
        nuvashalauncher_settings_set_default_min_memory_mib (self, value, NULL);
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
  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  if (value < NUVASHALAUNCHER_SETTINGS_MIN_GAME_WIDTH || value > NUVASHALAUNCHER_SETTINGS_MAX_GAME_WIDTH)
    {
      g_set_error (error, NUVASHALAUNCHER_SETTINGS_ERROR, NUVASHALAUNCHER_SETTINGS_ERROR_INVALID,
                   "the default window width is out of range");
      return FALSE;
    }

  return set_uint_setting (self, &self->default_game_width, DEFAULT_GAME_WIDTH_KEY,
                           PROP_DEFAULT_GAME_WIDTH, value, error);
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
  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  if (value < NUVASHALAUNCHER_SETTINGS_MIN_GAME_HEIGHT || value > NUVASHALAUNCHER_SETTINGS_MAX_GAME_HEIGHT)
    {
      g_set_error (error, NUVASHALAUNCHER_SETTINGS_ERROR, NUVASHALAUNCHER_SETTINGS_ERROR_INVALID,
                   "the default window height is out of range");
      return FALSE;
    }

  return set_uint_setting (self, &self->default_game_height, DEFAULT_GAME_HEIGHT_KEY,
                           PROP_DEFAULT_GAME_HEIGHT, value, error);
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
  return set_boolean_setting (self, &self->default_game_fullscreen,
                              DEFAULT_GAME_FULLSCREEN_KEY,
                              PROP_DEFAULT_GAME_FULLSCREEN, value, error);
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
  return set_boolean_setting (self, &self->default_use_dedicated_gpu,
                              DEFAULT_USE_DEDICATED_GPU_KEY,
                              PROP_DEFAULT_USE_DEDICATED_GPU, value, error);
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
  return set_boolean_setting (self, &self->default_use_gamemode,
                              DEFAULT_USE_GAMEMODE_KEY,
                              PROP_DEFAULT_USE_GAMEMODE, value, error);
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
  return set_boolean_setting (self, &self->default_use_mangohud,
                              DEFAULT_USE_MANGOHUD_KEY,
                              PROP_DEFAULT_USE_MANGOHUD, value, error);
}

guint
nuvashalauncher_settings_get_default_min_memory_mib (NuvashaLauncherSettings *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), NUVASHALAUNCHER_SETTINGS_DEFAULT_MIN_MEMORY_MIB);
  return self->default_min_memory_mib;
}

gboolean
nuvashalauncher_settings_set_default_min_memory_mib (NuvashaLauncherSettings *self,
                                                     guint value,
                                                     GError **error)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);
  guint max_mem = nuvashalauncher_settings_get_max_memory_mib ();
  if (value > max_mem)
    {
      g_set_error_literal (error, NUVASHALAUNCHER_SETTINGS_ERROR,
                           NUVASHALAUNCHER_SETTINGS_ERROR_INVALID,
                           "the default minimum RAM exceeds the system limit");
      return FALSE;
    }
  if (value > self->default_memory_mib)
    {
      g_set_error_literal (error, NUVASHALAUNCHER_SETTINGS_ERROR,
                           NUVASHALAUNCHER_SETTINGS_ERROR_INVALID,
                           "the default minimum RAM cannot exceed the default maximum RAM");
      return FALSE;
    }
  return set_uint_setting (self, &self->default_min_memory_mib,
                           DEFAULT_MIN_MEMORY_MIB_KEY,
                           PROP_DEFAULT_MIN_MEMORY_MIB, value, error);
}

guint
nuvashalauncher_settings_get_default_permgen_mib (NuvashaLauncherSettings *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), 0);
  return self->default_permgen_mib;
}

gboolean
nuvashalauncher_settings_set_default_permgen_mib (NuvashaLauncherSettings *self,
                                                  guint value,
                                                  GError **error)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);
  if (value > NUVASHALAUNCHER_SETTINGS_MAX_PERMGEN_MIB)
    {
      g_set_error (error, NUVASHALAUNCHER_SETTINGS_ERROR, NUVASHALAUNCHER_SETTINGS_ERROR_INVALID,
                   "the default PermGen size exceeds the %u MiB limit",
                   NUVASHALAUNCHER_SETTINGS_MAX_PERMGEN_MIB);
      return FALSE;
    }
  return set_uint_setting (self, &self->default_permgen_mib,
                           DEFAULT_PERMGEN_MIB_KEY,
                           PROP_DEFAULT_PERMGEN_MIB, value, error);
}

gboolean
nuvashalauncher_settings_get_hide_on_launch (NuvashaLauncherSettings *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), FALSE);
  return self->hide_on_launch;
}

gboolean
nuvashalauncher_settings_set_hide_on_launch (NuvashaLauncherSettings *self,
                                             gboolean value,
                                             GError **error)
{
  return set_boolean_setting (self, &self->hide_on_launch,
                              HIDE_ON_LAUNCH_KEY,
                              PROP_HIDE_ON_LAUNCH, value, error);
}

gboolean
nuvashalauncher_settings_get_show_logs_on_crash (NuvashaLauncherSettings *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), TRUE);
  return self->show_logs_on_crash;
}

gboolean
nuvashalauncher_settings_set_show_logs_on_crash (NuvashaLauncherSettings *self,
                                                 gboolean value,
                                                 GError **error)
{
  return set_boolean_setting (self, &self->show_logs_on_crash,
                              SHOW_LOGS_ON_CRASH_KEY,
                              PROP_SHOW_LOGS_ON_CRASH, value, error);
}

const char *
nuvashalauncher_settings_get_log_paste_service (NuvashaLauncherSettings *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), "mclogs");
  return (self->log_paste_service != NULL && self->log_paste_service[0] != '\0')
    ? self->log_paste_service : "mclogs";
}

gboolean
nuvashalauncher_settings_set_log_paste_service (NuvashaLauncherSettings *self,
                                                const char *value,
                                                GError **error)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);
  const char *next = (value != NULL && value[0] != '\0') ? value : "mclogs";
  if (!log_paste_service_is_valid (next))
    {
      g_set_error (error, NUVASHALAUNCHER_SETTINGS_ERROR, NUVASHALAUNCHER_SETTINGS_ERROR_INVALID,
                   "unsupported log paste service \"%s\"", next);
      return FALSE;
    }
  if (g_strcmp0 (self->log_paste_service, next) == 0)
    return TRUE;
  if (!save_string (self, LOG_PASTE_SERVICE_KEY, next, error))
    return FALSE;
  g_free (self->log_paste_service);
  self->log_paste_service = g_strdup (next);
  g_object_notify_by_pspec (G_OBJECT (self), settings_props[PROP_LOG_PASTE_SERVICE]);
  return TRUE;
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
    case PROP_DEFAULT_MEMORY_MIB:
      g_value_set_uint (value, self->default_memory_mib);
      break;
    case PROP_DEFAULT_MIN_MEMORY_MIB:
      g_value_set_uint (value, self->default_min_memory_mib);
      break;
    case PROP_DEFAULT_PERMGEN_MIB:
      g_value_set_uint (value, self->default_permgen_mib);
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
    case PROP_HIDE_ON_LAUNCH:
      g_value_set_boolean (value, self->hide_on_launch);
      break;
    case PROP_SHOW_LOGS_ON_CRASH:
      g_value_set_boolean (value, self->show_logs_on_crash);
      break;
    case PROP_LOG_PASTE_SERVICE:
      g_value_set_string (value, nuvashalauncher_settings_get_log_paste_service (self));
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
    case PROP_CURSEFORGE_API_KEY:
      g_value_set_string (value, nuvashalauncher_settings_get_curseforge_api_key (self));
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
    case PROP_DEFAULT_MEMORY_MIB:
      nuvashalauncher_settings_set_default_memory_mib (self, g_value_get_uint (value), NULL);
      break;
    case PROP_DEFAULT_MIN_MEMORY_MIB:
      nuvashalauncher_settings_set_default_min_memory_mib (self, g_value_get_uint (value), NULL);
      break;
    case PROP_DEFAULT_PERMGEN_MIB:
      nuvashalauncher_settings_set_default_permgen_mib (self, g_value_get_uint (value), NULL);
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
    case PROP_HIDE_ON_LAUNCH:
      nuvashalauncher_settings_set_hide_on_launch (self, g_value_get_boolean (value), NULL);
      break;
    case PROP_SHOW_LOGS_ON_CRASH:
      nuvashalauncher_settings_set_show_logs_on_crash (self, g_value_get_boolean (value), NULL);
      break;
    case PROP_LOG_PASTE_SERVICE:
      nuvashalauncher_settings_set_log_paste_service (self, g_value_get_string (value), NULL);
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
    case PROP_CURSEFORGE_API_KEY:
      nuvashalauncher_settings_set_curseforge_api_key (self, g_value_get_string (value), NULL);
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
  g_clear_pointer (&self->curseforge_api_key, g_free);
  g_clear_pointer (&self->log_paste_service, g_free);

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
    SHOW_UNSTABLE_VERSIONS_KEY, NULL, NULL, TRUE,
    G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);
  settings_props[PROP_LOG_LINE_LIMIT] = g_param_spec_uint (
    LOG_LINE_LIMIT_KEY, NULL, NULL, LOG_LINE_LIMIT_FLOOR, G_MAXUINT,
    NUVASHALAUNCHER_SETTINGS_DEFAULT_LOG_LINE_LIMIT,
    G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);
  settings_props[PROP_SHOW_UNSTABLE_LOADERS] = g_param_spec_boolean (
    SHOW_UNSTABLE_LOADERS_KEY, NULL, NULL, TRUE,
    G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);
  settings_props[PROP_CACHE_MODRINTH_API_RESPONSES] = g_param_spec_boolean (
    CACHE_MODRINTH_API_RESPONSES_KEY, NULL, NULL, TRUE,
    G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);
  settings_props[PROP_EXPORT_METADATA] = g_param_spec_boolean (
    EXPORT_METADATA_KEY, NULL, NULL, FALSE,
    G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);
  settings_props[PROP_DEFAULT_MEMORY_MIB] = g_param_spec_uint (
    DEFAULT_MEMORY_MIB_KEY, NULL, NULL,
    NUVASHALAUNCHER_SETTINGS_MIN_MEMORY_MIB, NUVASHALAUNCHER_SETTINGS_MAX_MEMORY_MIB,
    NUVASHALAUNCHER_SETTINGS_DEFAULT_MEMORY_MIB,
    G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);
  settings_props[PROP_DEFAULT_MIN_MEMORY_MIB] = g_param_spec_uint (
    DEFAULT_MIN_MEMORY_MIB_KEY, NULL, NULL, 0, NUVASHALAUNCHER_SETTINGS_MAX_MEMORY_MIB,
    NUVASHALAUNCHER_SETTINGS_DEFAULT_MIN_MEMORY_MIB,
    G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);
  settings_props[PROP_DEFAULT_PERMGEN_MIB] = g_param_spec_uint (
    DEFAULT_PERMGEN_MIB_KEY, NULL, NULL, 0, NUVASHALAUNCHER_SETTINGS_MAX_PERMGEN_MIB,
    NUVASHALAUNCHER_SETTINGS_DEFAULT_PERMGEN_MIB,
    G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);
  settings_props[PROP_DEFAULT_GAME_WIDTH] = g_param_spec_uint (
    DEFAULT_GAME_WIDTH_KEY, NULL, NULL,
    NUVASHALAUNCHER_SETTINGS_MIN_GAME_WIDTH, NUVASHALAUNCHER_SETTINGS_MAX_GAME_WIDTH,
    NUVASHALAUNCHER_SETTINGS_DEFAULT_GAME_WIDTH,
    G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);
  settings_props[PROP_DEFAULT_GAME_HEIGHT] = g_param_spec_uint (
    DEFAULT_GAME_HEIGHT_KEY, NULL, NULL,
    NUVASHALAUNCHER_SETTINGS_MIN_GAME_HEIGHT, NUVASHALAUNCHER_SETTINGS_MAX_GAME_HEIGHT,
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
  settings_props[PROP_HIDE_ON_LAUNCH] = g_param_spec_boolean (
    HIDE_ON_LAUNCH_KEY, NULL, NULL, FALSE,
    G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);
  settings_props[PROP_SHOW_LOGS_ON_CRASH] = g_param_spec_boolean (
    SHOW_LOGS_ON_CRASH_KEY, NULL, NULL, TRUE,
    G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);
  settings_props[PROP_LOG_PASTE_SERVICE] = g_param_spec_string (
    LOG_PASTE_SERVICE_KEY, NULL, NULL, "mclogs",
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
  settings_props[PROP_CURSEFORGE_API_KEY] = g_param_spec_string (
    CURSEFORGE_API_KEY, NULL, NULL, "",
    G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);

  g_object_class_install_properties (object_class, N_PROPS, settings_props);
}

static void
nuvashalauncher_settings_init (NuvashaLauncherSettings *self)
{
  self->desktop_settings = nuvashalauncher_settings_open_gsettings ();
  if (self->desktop_settings != NULL)
    g_object_get (self->desktop_settings, "settings-schema", &self->desktop_schema, NULL);

  self->show_unstable_versions = TRUE;
  self->log_line_limit = NUVASHALAUNCHER_SETTINGS_DEFAULT_LOG_LINE_LIMIT;
  self->show_unstable_loaders = TRUE;
  self->language = g_strdup ("");
  self->cache_modrinth_api_responses = TRUE;
  self->cache_expiration = NUVASHALAUNCHER_SETTINGS_DEFAULT_CACHE_EXPIRATION;
  self->export_metadata = FALSE;
  self->default_memory_mib = NUVASHALAUNCHER_SETTINGS_DEFAULT_MEMORY_MIB;
  self->default_min_memory_mib = NUVASHALAUNCHER_SETTINGS_DEFAULT_MIN_MEMORY_MIB;
  self->default_permgen_mib = NUVASHALAUNCHER_SETTINGS_DEFAULT_PERMGEN_MIB;
  self->default_jvm_args = g_strdup ("");
  self->default_game_width = NUVASHALAUNCHER_SETTINGS_DEFAULT_GAME_WIDTH;
  self->default_game_height = NUVASHALAUNCHER_SETTINGS_DEFAULT_GAME_HEIGHT;
  self->default_game_fullscreen = FALSE;
  self->default_use_dedicated_gpu = FALSE;
  self->default_use_gamemode = FALSE;
  self->default_use_mangohud = FALSE;
  self->hide_on_launch = FALSE;
  self->show_logs_on_crash = TRUE;
  self->log_paste_service = g_strdup ("mclogs");

  if (self->desktop_settings != NULL)
    load (self);
}

const char *
nuvashalauncher_settings_get_curseforge_api_key (NuvashaLauncherSettings *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), "");
  return self->curseforge_api_key != NULL ? self->curseforge_api_key : "";
}

gboolean
nuvashalauncher_settings_set_curseforge_api_key (NuvashaLauncherSettings *self,
                                                 const char *value,
                                                 GError **error)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (self), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  g_autofree char *trimmed = g_strdup (value != NULL ? value : "");
  g_strstrip (trimmed);
  for (const unsigned char *p = (const unsigned char *) trimmed; *p != '\0'; p++)
    {
      if (*p < 0x20 || *p == 0x7f)
        {
          g_set_error_literal (error, NUVASHALAUNCHER_SETTINGS_ERROR,
                               NUVASHALAUNCHER_SETTINGS_ERROR_INVALID,
                               "the CurseForge API key contains invalid control characters");
          return FALSE;
        }
    }

  if (!save_string (self, CURSEFORGE_API_KEY, trimmed, error))
    return FALSE;

  g_free (self->curseforge_api_key);
  self->curseforge_api_key = g_steal_pointer (&trimmed);
  g_object_notify_by_pspec (G_OBJECT (self), settings_props[PROP_CURSEFORGE_API_KEY]);
  return TRUE;
}

static GMutex prefer_curseforge_mutex;
static gboolean cached_prefer_curseforge = FALSE;
static gboolean cached_prefer_curseforge_loaded = FALSE;

gboolean
nuvashalauncher_settings_get_prefer_curseforge (void)
{
  g_mutex_lock (&prefer_curseforge_mutex);
  if (!cached_prefer_curseforge_loaded)
    {
      cached_prefer_curseforge_loaded = TRUE;
      g_autoptr (GSettings) gs = nuvashalauncher_settings_open_gsettings ();
      if (gs != NULL)
        {
          g_autoptr (GSettingsSchema) schema = NULL;
          g_object_get (gs, "settings-schema", &schema, NULL);
          if (schema != NULL && g_settings_schema_has_key (schema, CONTENT_PROVIDER_KEY))
            {
              g_autofree char *val = g_settings_get_string (gs, CONTENT_PROVIDER_KEY);
              cached_prefer_curseforge = (g_strcmp0 (val, "curseforge") == 0);
            }
        }
    }
  gboolean result = cached_prefer_curseforge;
  g_mutex_unlock (&prefer_curseforge_mutex);
  return result;
}

void
nuvashalauncher_settings_set_prefer_curseforge (gboolean use_curseforge)
{
  g_mutex_lock (&prefer_curseforge_mutex);
  cached_prefer_curseforge = use_curseforge ? TRUE : FALSE;
  cached_prefer_curseforge_loaded = TRUE;
  g_mutex_unlock (&prefer_curseforge_mutex);

  g_autoptr (GSettings) gs = nuvashalauncher_settings_open_gsettings ();
  if (gs != NULL)
    {
      g_autoptr (GSettingsSchema) schema = NULL;
      g_object_get (gs, "settings-schema", &schema, NULL);
      if (schema != NULL && g_settings_schema_has_key (schema, CONTENT_PROVIDER_KEY))
        g_settings_set_string (gs, CONTENT_PROVIDER_KEY,
                               use_curseforge ? "curseforge" : "modrinth");
    }
}
