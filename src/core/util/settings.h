/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* NuvashaLauncherSettings: the desktop preferences shared by the application.
 *
 * One object, ten options so far: whether the version lists also show
 * unstable Minecraft versions, whether the loader lists also show the
 * versions a loader does not call stable, how many lines the log of a running
 * game keeps. Which Java
 * an instance runs with is not
 * one of them: it is the automatic choice, unless the instance itself
 * names another runtime. The file is read once when the object is
 * created and written on every change through GSettings. */

#ifndef NUVASHALAUNCHER_SETTINGS_H
#define NUVASHALAUNCHER_SETTINGS_H

#include <gio/gio.h>

G_BEGIN_DECLS

#define NUVASHALAUNCHER_SETTINGS_ALLOW_UNSTABLE_CONTENT_UPDATES_KEY "allow-unstable-content-updates"
#define NUVASHALAUNCHER_SETTINGS_JAVA_DOWNLOAD_PROVIDER_KEY "java-download-provider"
#define NUVASHALAUNCHER_SETTINGS_CUSTOM_JAVA_PATHS_KEY "custom-java-paths"

#define NUVASHALAUNCHER_TYPE_SETTINGS (nuvashalauncher_settings_get_type ())

G_DECLARE_FINAL_TYPE (NuvashaLauncherSettings, nuvashalauncher_settings, NUVASHALAUNCHER, SETTINGS, GObject)

#define NUVASHALAUNCHER_SETTINGS_ERROR (nuvashalauncher_settings_error_quark ())

typedef enum {
  NUVASHALAUNCHER_SETTINGS_ERROR_IO,      /* the settings file could not be written */
  NUVASHALAUNCHER_SETTINGS_ERROR_INVALID  /* the value asked for is not a usable one */
} NuvashaLauncherSettingsError;

typedef enum {
  NUVASHALAUNCHER_SETTINGS_CACHE_EXPIRATION_1_HOUR = 60 * 60,
  NUVASHALAUNCHER_SETTINGS_CACHE_EXPIRATION_6_HOURS = 6 * 60 * 60,
  NUVASHALAUNCHER_SETTINGS_CACHE_EXPIRATION_1_DAY = 24 * 60 * 60,
  NUVASHALAUNCHER_SETTINGS_CACHE_EXPIRATION_7_DAYS = 7 * 24 * 60 * 60
} NuvashaLauncherSettingsCacheExpiration;

GQuark nuvashalauncher_settings_error_quark (void);

/* How many lines the log of a running game keeps before the oldest ones
 * are dropped. */
#define NUVASHALAUNCHER_SETTINGS_DEFAULT_LOG_LINE_LIMIT 20000
#define NUVASHALAUNCHER_SETTINGS_DEFAULT_CACHE_EXPIRATION \
  NUVASHALAUNCHER_SETTINGS_CACHE_EXPIRATION_1_HOUR
#define NUVASHALAUNCHER_SETTINGS_MODPACK_FILE_LIMIT_KEY "modpack-file-limit-gib"
#define NUVASHALAUNCHER_SETTINGS_MODPACK_EXTRACTION_LIMIT_KEY "modpack-extraction-limit-gib"
#define NUVASHALAUNCHER_SETTINGS_DEFAULT_MODPACK_FILE_LIMIT_GIB 4U
#define NUVASHALAUNCHER_SETTINGS_DEFAULT_MODPACK_EXTRACTION_LIMIT_GIB 32U
#define NUVASHALAUNCHER_SETTINGS_MAX_MODPACK_FILE_LIMIT_GIB 32U
#define NUVASHALAUNCHER_SETTINGS_MAX_MODPACK_EXTRACTION_LIMIT_GIB 256U
#define NUVASHALAUNCHER_SETTINGS_MIN_MEMORY_MIB 512U
#define NUVASHALAUNCHER_SETTINGS_MAX_PERMGEN_MIB 4096U
#define NUVASHALAUNCHER_SETTINGS_MIN_GAME_WIDTH 320
#define NUVASHALAUNCHER_SETTINGS_MIN_GAME_HEIGHT 240
#define NUVASHALAUNCHER_SETTINGS_MAX_GAME_WIDTH 7680
#define NUVASHALAUNCHER_SETTINGS_MAX_GAME_HEIGHT 4320
#define NUVASHALAUNCHER_SETTINGS_MAX_MEMORY_MIB 1048576U
#define NUVASHALAUNCHER_SETTINGS_DEFAULT_MEMORY_MIB 2048U
#define NUVASHALAUNCHER_SETTINGS_DEFAULT_MIN_MEMORY_MIB 512U
#define NUVASHALAUNCHER_SETTINGS_DEFAULT_PERMGEN_MIB 0U
#define NUVASHALAUNCHER_SETTINGS_DEFAULT_GAME_WIDTH 854U
#define NUVASHALAUNCHER_SETTINGS_DEFAULT_GAME_HEIGHT 480U

/* Looks up or compiles the application GSettings schema and opens a new
 * GSettings instance, returning NULL when no schema source is available. */
GSettings *nuvashalauncher_settings_open_gsettings (void);
GSettings *nuvashalauncher_settings_open_java_downloads (void);
GSettings *nuvashalauncher_settings_open_modpack_downloads (void);

/* Reads the installed GSettings schema and defaults. Never returns NULL. */
NuvashaLauncherSettings *nuvashalauncher_settings_new (void);

/* Whether unstable Minecraft versions are shown. */
gboolean nuvashalauncher_settings_get_show_unstable_versions (NuvashaLauncherSettings *self);

/* Stores @value and writes the file. On failure the old value stays
 * in place, so the object never disagrees with what is on disk, and
 * FALSE comes back with the reason. */
gboolean nuvashalauncher_settings_set_show_unstable_versions (NuvashaLauncherSettings *self,
                                                   gboolean     value,
                                                   GError     **error);

/* How many lines the log of a running game keeps, oldest dropped first.
 * Never below one: NUVASHALAUNCHER_SETTINGS_DEFAULT_LOG_LINE_LIMIT when the file
 * says nothing usable. */
guint nuvashalauncher_settings_get_log_line_limit (NuvashaLauncherSettings *self);

/* @limit has to be at least one or the call fails with
 * NUVASHALAUNCHER_SETTINGS_ERROR_INVALID and the stored value stays in place. */
gboolean nuvashalauncher_settings_set_log_line_limit (NuvashaLauncherSettings *self,
                                          guint        limit,
                                          GError     **error);

/* Whether unstable loader versions are shown. */
gboolean nuvashalauncher_settings_get_show_unstable_loaders (NuvashaLauncherSettings *self);

gboolean nuvashalauncher_settings_set_show_unstable_loaders (NuvashaLauncherSettings *self,
                                                 gboolean     value,
                                                 GError     **error);

gboolean nuvashalauncher_settings_get_cache_modrinth_api_responses (NuvashaLauncherSettings *self);
gboolean nuvashalauncher_settings_set_cache_modrinth_api_responses (NuvashaLauncherSettings *self,
                                                        gboolean     value,
                                                        GError     **error);

NuvashaLauncherSettingsCacheExpiration
nuvashalauncher_settings_get_cache_expiration (NuvashaLauncherSettings *self);
gboolean nuvashalauncher_settings_set_cache_expiration (NuvashaLauncherSettings *self,
                                            NuvashaLauncherSettingsCacheExpiration value,
                                            GError **error);

/* TRUE asks for pack metadata before an export; FALSE performs a direct
 * export using the instance name and no optional metadata. */
gboolean nuvashalauncher_settings_get_export_metadata (NuvashaLauncherSettings *self);
gboolean nuvashalauncher_settings_set_export_metadata (NuvashaLauncherSettings *self,
                                           gboolean value,
                                           GError **error);

/* Global launch defaults (overridable per instance). */
guint nuvashalauncher_settings_get_max_memory_mib (void);
guint nuvashalauncher_settings_get_default_memory_mib (NuvashaLauncherSettings *self);
gboolean nuvashalauncher_settings_set_memory_limits (NuvashaLauncherSettings *self,
                                                     guint minimum, guint maximum, GError **error);
gboolean nuvashalauncher_settings_set_default_memory_mib (NuvashaLauncherSettings *self,
                                                          guint value,
                                                          GError **error);

const char *nuvashalauncher_settings_get_default_jvm_args (NuvashaLauncherSettings *self);
gboolean nuvashalauncher_settings_set_default_jvm_args (NuvashaLauncherSettings *self,
                                                        const char *value,
                                                        GError **error);

gboolean nuvashalauncher_settings_key_pending (NuvashaLauncherSettings *self);
gboolean nuvashalauncher_settings_retry_key (NuvashaLauncherSettings *self, GError **error);
const char *nuvashalauncher_settings_get_curseforge_api_key (NuvashaLauncherSettings *self);
gboolean nuvashalauncher_settings_set_curseforge_api_key (NuvashaLauncherSettings *self,
                                                          const char *value,
                                                          GError **error);

gboolean nuvashalauncher_settings_get_prefer_curseforge (void);
void     nuvashalauncher_settings_set_prefer_curseforge (gboolean use_curseforge);

guint nuvashalauncher_settings_get_default_game_width (NuvashaLauncherSettings *self);
gboolean nuvashalauncher_settings_set_default_game_width (NuvashaLauncherSettings *self,
                                                          guint value,
                                                          GError **error);

guint nuvashalauncher_settings_get_default_game_height (NuvashaLauncherSettings *self);
gboolean nuvashalauncher_settings_set_default_game_height (NuvashaLauncherSettings *self,
                                                           guint value,
                                                           GError **error);

gboolean nuvashalauncher_settings_get_default_game_fullscreen (NuvashaLauncherSettings *self);
gboolean nuvashalauncher_settings_set_default_game_fullscreen (NuvashaLauncherSettings *self,
                                                               gboolean value,
                                                               GError **error);

gboolean nuvashalauncher_settings_get_default_use_dedicated_gpu (NuvashaLauncherSettings *self);
gboolean nuvashalauncher_settings_set_default_use_dedicated_gpu (NuvashaLauncherSettings *self,
                                                                 gboolean value,
                                                                 GError **error);

gboolean nuvashalauncher_settings_get_default_use_gamemode (NuvashaLauncherSettings *self);
gboolean nuvashalauncher_settings_set_default_use_gamemode (NuvashaLauncherSettings *self,
                                                            gboolean value,
                                                            GError **error);

gboolean nuvashalauncher_settings_get_default_use_mangohud (NuvashaLauncherSettings *self);
gboolean nuvashalauncher_settings_set_default_use_mangohud (NuvashaLauncherSettings *self,
                                                            gboolean value,
                                                            GError **error);

guint nuvashalauncher_settings_get_default_min_memory_mib (NuvashaLauncherSettings *self);
gboolean nuvashalauncher_settings_set_default_min_memory_mib (NuvashaLauncherSettings *self,
                                                              guint value,
                                                              GError **error);

guint nuvashalauncher_settings_get_default_permgen_mib (NuvashaLauncherSettings *self);
gboolean nuvashalauncher_settings_set_default_permgen_mib (NuvashaLauncherSettings *self,
                                                           guint value,
                                                           GError **error);

gboolean nuvashalauncher_settings_get_hide_on_launch (NuvashaLauncherSettings *self);
gboolean nuvashalauncher_settings_set_hide_on_launch (NuvashaLauncherSettings *self,
                                                      gboolean value,
                                                      GError **error);

gboolean nuvashalauncher_settings_get_show_logs_on_crash (NuvashaLauncherSettings *self);
gboolean nuvashalauncher_settings_set_show_logs_on_crash (NuvashaLauncherSettings *self,
                                                          gboolean value,
                                                          GError **error);

const char *nuvashalauncher_settings_get_log_paste_service (NuvashaLauncherSettings *self);
gboolean nuvashalauncher_settings_set_log_paste_service (NuvashaLauncherSettings *self,
                                                         const char *value,
                                                         GError **error);

G_END_DECLS

#endif /* NUVASHALAUNCHER_SETTINGS_H */
