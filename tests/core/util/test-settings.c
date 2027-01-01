/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "download/cache.h"
#include "util/settings.h"

#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>

static char *root;

typedef struct
{
  GMainLoop *loop;
  NuvashaLauncherTaskScope *operation;
} CacheClearWait;

static void
cache_clear_done (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                  gpointer user_data)
{
  CacheClearWait *wait = user_data;
  g_autoptr (GError) error = NULL;

  g_assert_true (g_task_propagate_boolean (G_TASK (result), &error));
  g_assert_no_error (error);
  nuvashalauncher_task_scope_unref (wait->operation);
  g_main_loop_quit (wait->loop);
}

static void
test_defaults (void)
{
  g_autoptr (NuvashaLauncherSettings) settings = nuvashalauncher_settings_new ();

  g_assert_true (nuvashalauncher_settings_get_show_unstable_versions (settings));
  g_assert_true (nuvashalauncher_settings_get_cache_modrinth_api_responses (settings));
  g_assert_cmpint (nuvashalauncher_settings_get_cache_expiration (settings), ==,
                   NUVASHALAUNCHER_SETTINGS_CACHE_EXPIRATION_1_HOUR);
}

static void
count_change (GObject *object G_GNUC_UNUSED, GParamSpec *pspec G_GNUC_UNUSED, guint *count)
{
  (*count)++;
}

static void
test_persistence (void)
{
  g_autoptr (NuvashaLauncherSettings) settings = nuvashalauncher_settings_new ();
  g_autoptr (NuvashaLauncherSettings) loaded = NULL;
  g_autoptr (GError) error = NULL;

  guint expiration_changes = 0;
  guint args_changes = 0;
  g_signal_connect (settings, "notify::cache-expiration", G_CALLBACK (count_change), &expiration_changes);
  g_signal_connect (settings, "notify::default-jvm-args", G_CALLBACK (count_change), &args_changes);
  for (guint i = 0; i < 2; i++)
    {
      g_object_set (settings, "default-jvm-args", "-ea", "cache-expiration",
                    (guint) NUVASHALAUNCHER_SETTINGS_CACHE_EXPIRATION_7_DAYS, NULL);
    }
  g_assert_cmpuint (expiration_changes, ==, 1);
  g_assert_cmpuint (args_changes, ==, 1);
  g_assert_true (nuvashalauncher_settings_set_cache_expiration (
    settings, NUVASHALAUNCHER_SETTINGS_CACHE_EXPIRATION_7_DAYS, &error));
  g_assert_no_error (error);
  g_assert_true (nuvashalauncher_settings_set_cache_modrinth_api_responses (
    settings, FALSE, &error));
  g_assert_no_error (error);
  loaded = nuvashalauncher_settings_new ();
  g_assert_false (nuvashalauncher_settings_get_cache_modrinth_api_responses (loaded));
  g_assert_cmpint (nuvashalauncher_settings_get_cache_expiration (loaded), ==,
                   NUVASHALAUNCHER_SETTINGS_CACHE_EXPIRATION_7_DAYS);
}

static void
test_invalid_expiration (void)
{
  g_autoptr (NuvashaLauncherSettings) settings = nuvashalauncher_settings_new ();
  g_autoptr (GError) error = NULL;
  NuvashaLauncherSettingsCacheExpiration previous =
    nuvashalauncher_settings_get_cache_expiration (settings);

  g_assert_false (nuvashalauncher_settings_set_cache_expiration (settings, 123, &error));
  g_assert_error (error, NUVASHALAUNCHER_SETTINGS_ERROR, NUVASHALAUNCHER_SETTINGS_ERROR_INVALID);
  g_assert_cmpint (nuvashalauncher_settings_get_cache_expiration (settings), ==, previous);
}

static void
test_cache_paths (void)
{
  g_autofree char *api = nuvashalauncher_cache_get_api_directory ();
  g_autofree char *files = nuvashalauncher_cache_get_files_directory ();
  g_autofree char *expected_api = g_build_filename (g_get_user_cache_dir (),
                                                     "nuvashalauncher", "api", NULL);
  g_autofree char *expected_files = g_build_filename (g_get_user_cache_dir (),
                                                       "nuvashalauncher", "files", NULL);

  g_assert_cmpstr (api, ==, expected_api);
  g_assert_cmpstr (files, ==, expected_files);
}

static void
test_cache_cleanup (void)
{
  g_autofree char *api = nuvashalauncher_cache_get_api_directory ();
  g_autofree char *files = nuvashalauncher_cache_get_files_directory ();
  g_autofree char *icons = g_build_filename (g_get_user_cache_dir (), "nuvashalauncher",
                                              "icons", NULL);
  g_autofree char *packs = g_build_filename (g_get_user_cache_dir (), "nuvashalauncher",
                                             "packs", NULL);
  g_autofree char *instance = g_build_filename (root, "instance", NULL);
  g_autofree char *installed =
    g_build_filename (instance, "mods", "installed.jar", NULL);
  g_autofree char *instance_mods = g_path_get_dirname (installed);
  g_autofree char *api_file = g_build_filename (api, "response", NULL);
  g_autofree char *files_file = g_build_filename (files, "verified", NULL);
  g_autofree char *icons_file = g_build_filename (icons, "icon", NULL);
  g_autofree char *packs_file = g_build_filename (packs, "pack", NULL);
  g_autoptr (GMainLoop) loop = g_main_loop_new (NULL, FALSE);

  g_mkdir_with_parents (api, 0755);
  g_mkdir_with_parents (files, 0755);
  g_mkdir_with_parents (icons, 0755);
  g_mkdir_with_parents (packs, 0755);
  g_mkdir_with_parents (instance_mods, 0755);
  g_assert_true (g_file_set_contents (api_file, "api", -1, NULL));
  g_assert_true (g_file_set_contents (files_file, "file", -1, NULL));
  g_assert_true (g_file_set_contents (icons_file, "icon", -1, NULL));
  g_assert_true (g_file_set_contents (packs_file, "pack", -1, NULL));
  g_assert_true (g_file_set_contents (installed, "installed", -1, NULL));

   CacheClearWait wait = { loop, NULL };
   wait.operation = nuvashalauncher_cache_clear_all_async (cache_clear_done, &wait);
  g_main_loop_run (loop);

  g_assert_false (g_file_test (api, G_FILE_TEST_EXISTS));
  g_assert_false (g_file_test (files, G_FILE_TEST_EXISTS));
  g_assert_false (g_file_test (icons, G_FILE_TEST_EXISTS));
  g_assert_false (g_file_test (packs, G_FILE_TEST_EXISTS));
  g_assert_true (g_file_test (installed, G_FILE_TEST_EXISTS));
}

static void
test_setting_limits (void)
{
  static const struct {
    const char *key;
    guint minimum, maximum, fallback;
  } cases[] = {
    { "default-game-width", 320, 7680, NUVASHALAUNCHER_SETTINGS_DEFAULT_GAME_WIDTH },
    { "default-game-height", 240, 4320, NUVASHALAUNCHER_SETTINGS_DEFAULT_GAME_HEIGHT },
    { "default-permgen-mib", 0, 4096, NUVASHALAUNCHER_SETTINGS_DEFAULT_PERMGEN_MIB },
    { "default-min-memory-mib", 0, NUVASHALAUNCHER_SETTINGS_MAX_MEMORY_MIB,
      NUVASHALAUNCHER_SETTINGS_DEFAULT_MIN_MEMORY_MIB },
    { "default-memory-mib", 512, NUVASHALAUNCHER_SETTINGS_MAX_MEMORY_MIB,
      NUVASHALAUNCHER_SETTINGS_DEFAULT_MEMORY_MIB }
  };
  g_autoptr (NuvashaLauncherSettings) settings = nuvashalauncher_settings_new ();
  g_autoptr (GSettings) desktop = nuvashalauncher_settings_open_gsettings ();
  for (guint i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      GParamSpec *spec = g_object_class_find_property (G_OBJECT_GET_CLASS (settings), cases[i].key);
      g_assert_true (G_IS_PARAM_SPEC_UINT (spec));
      g_assert_cmpuint (G_PARAM_SPEC_UINT (spec)->minimum, ==, cases[i].minimum);
      g_assert_cmpuint (G_PARAM_SPEC_UINT (spec)->maximum, ==, cases[i].maximum);
      g_assert_cmpuint (G_PARAM_SPEC_UINT (spec)->default_value, ==, cases[i].fallback);
      if (desktop != NULL)
        {
          g_autoptr (GVariant) value = g_settings_get_default_value (desktop, cases[i].key);
          g_assert_cmpuint (g_variant_get_uint32 (value), ==, cases[i].fallback);
        }
    }
}

static void
test_missing_schema_fallback (void)
{
  g_autoptr (NuvashaLauncherSettings) settings = g_object_new (NUVASHALAUNCHER_TYPE_SETTINGS, NULL);
  g_assert_nonnull (settings);
  g_assert_true (nuvashalauncher_settings_get_show_unstable_versions (settings));
  g_assert_cmpuint (nuvashalauncher_settings_get_log_line_limit (settings), ==, 20000);

  /* Setters and in-memory persistence should succeed without errors */
  g_autoptr (GError) error = NULL;
  g_assert_true (nuvashalauncher_settings_set_show_unstable_versions (settings, TRUE, &error));
  g_assert_no_error (error);
  g_assert_true (nuvashalauncher_settings_get_show_unstable_versions (settings));
}

static void
test_locked_keyring (void)
{
  g_autoptr (GSettings) raw = nuvashalauncher_settings_open_gsettings ();
  g_assert_nonnull (raw);
  g_assert_true (g_settings_set_string (raw, "curseforge-api-key", "synthetic-test-value"));
  g_setenv ("NUVASHALAUNCHER_TEST_LOCKED_KEYRING", "1", TRUE);
  g_autoptr (NuvashaLauncherSettings) settings = nuvashalauncher_settings_new ();
  g_assert_true (nuvashalauncher_settings_key_pending (settings));
  g_autofree char *original = g_settings_get_string (raw, "curseforge-api-key");
  g_assert_cmpstr (original, ==, "synthetic-test-value");
  g_unsetenv ("NUVASHALAUNCHER_TEST_LOCKED_KEYRING");
  g_autoptr (GError) error = NULL;
  g_assert_true (nuvashalauncher_settings_retry_key (settings, &error));
  g_assert_false (nuvashalauncher_settings_key_pending (settings));
  g_autofree char *cleared = g_settings_get_string (raw, "curseforge-api-key");
  g_assert_cmpstr (cleared, ==, "");
  g_autoptr (NuvashaLauncherSettings) restored = nuvashalauncher_settings_new ();
  g_assert_cmpstr (nuvashalauncher_settings_get_curseforge_api_key (restored), ==, original);
  g_assert_true (nuvashalauncher_settings_set_curseforge_api_key (settings, "", &error));
}

static void
test_settings_all_properties (void)
{
  g_autoptr (NuvashaLauncherSettings) settings = nuvashalauncher_settings_new ();
  g_autoptr (GError) error = NULL;

  /* Export metadata */
  g_assert_false (nuvashalauncher_settings_get_export_metadata (settings));
  g_assert_true (nuvashalauncher_settings_set_export_metadata (settings, TRUE, &error));
  g_assert_no_error (error);
  g_assert_true (nuvashalauncher_settings_get_export_metadata (settings));
  g_assert_true (nuvashalauncher_settings_set_export_metadata (settings, FALSE, &error));
  g_assert_no_error (error);
  g_assert_false (nuvashalauncher_settings_get_export_metadata (settings));

  /* Log line limit */
  g_assert_true (nuvashalauncher_settings_set_log_line_limit (settings, 2500, &error));
  g_assert_no_error (error);
  g_assert_cmpuint (nuvashalauncher_settings_get_log_line_limit (settings), ==, 2500);
  g_assert_true (nuvashalauncher_settings_set_log_line_limit (settings, 20000, &error));
  g_assert_no_error (error);
  g_assert_cmpuint (nuvashalauncher_settings_get_log_line_limit (settings), ==, 20000);

  /* Unstable loaders */
  g_assert_true (nuvashalauncher_settings_get_show_unstable_loaders (settings));
  g_assert_true (nuvashalauncher_settings_set_show_unstable_loaders (settings, FALSE, &error));
  g_assert_no_error (error);
  g_assert_false (nuvashalauncher_settings_get_show_unstable_loaders (settings));
  g_assert_true (nuvashalauncher_settings_set_show_unstable_loaders (settings, TRUE, &error));
  g_assert_no_error (error);
  g_assert_true (nuvashalauncher_settings_get_show_unstable_loaders (settings));

  /* CurseForge API key: trims whitespace and rejects control characters. */
  g_assert_true (nuvashalauncher_settings_set_curseforge_api_key (settings, "  $2a$10$testkey  ", &error));
  g_assert_no_error (error);
  g_assert_cmpstr (nuvashalauncher_settings_get_curseforge_api_key (settings), ==, "$2a$10$testkey");
  {
    /* Verify the key is not stored in plain GSettings. */
    g_autoptr (GSettings) raw = nuvashalauncher_settings_open_gsettings ();
    if (raw != NULL)
      {
        g_autofree char *plain = g_settings_get_string (raw, "curseforge-api-key");
        g_assert_cmpstr (plain, ==, "");
      }
  }
  g_assert_false (nuvashalauncher_settings_set_curseforge_api_key (settings, "bad\nkey", &error));
  g_assert_error (error, NUVASHALAUNCHER_SETTINGS_ERROR, NUVASHALAUNCHER_SETTINGS_ERROR_INVALID);
  g_clear_error (&error);
  g_assert_cmpstr (nuvashalauncher_settings_get_curseforge_api_key (settings), ==, "$2a$10$testkey");
  g_autoptr (NuvashaLauncherSettings) restored = nuvashalauncher_settings_new ();
  g_assert_cmpstr (nuvashalauncher_settings_get_curseforge_api_key (restored), ==, "$2a$10$testkey");
  g_assert_true (nuvashalauncher_settings_set_curseforge_api_key (settings, "", &error));
  g_assert_no_error (error);

  g_clear_object (&restored);
  restored = nuvashalauncher_settings_new ();
  g_assert_cmpstr (nuvashalauncher_settings_get_curseforge_api_key (restored), ==, "");

  g_assert_true (nuvashalauncher_settings_set_memory_limits (settings, 512, 1024, &error));
  g_assert_false (nuvashalauncher_settings_set_memory_limits (settings, 2048, 1024, &error));
  g_clear_error (&error);
  g_assert_cmpuint (nuvashalauncher_settings_get_default_min_memory_mib (settings), ==, 512);
  g_assert_cmpuint (nuvashalauncher_settings_get_default_memory_mib (settings), ==, 1024);

  /* Min memory, PermGen, hide-on-launch, show-logs-on-crash. */
  g_assert_true (nuvashalauncher_settings_set_default_min_memory_mib (settings, 1024, &error));
  g_assert_no_error (error);
  g_assert_cmpuint (nuvashalauncher_settings_get_default_min_memory_mib (settings), ==, 1024);

  g_assert_true (nuvashalauncher_settings_set_default_permgen_mib (settings, 256, &error));
  g_assert_no_error (error);
  g_assert_cmpuint (nuvashalauncher_settings_get_default_permgen_mib (settings), ==, 256);

  g_assert_true (nuvashalauncher_settings_set_hide_on_launch (settings, TRUE, &error));
  g_assert_no_error (error);
  g_assert_true (nuvashalauncher_settings_get_hide_on_launch (settings));
  g_assert_true (nuvashalauncher_settings_set_hide_on_launch (settings, FALSE, &error));
  g_assert_no_error (error);

  g_assert_true (nuvashalauncher_settings_set_show_logs_on_crash (settings, FALSE, &error));
  g_assert_no_error (error);
  g_assert_false (nuvashalauncher_settings_get_show_logs_on_crash (settings));
  g_assert_true (nuvashalauncher_settings_set_show_logs_on_crash (settings, TRUE, &error));
  g_assert_no_error (error);

  /* Log paste service accepts known values and rejects unknown ones. */
  g_assert_true (nuvashalauncher_settings_set_log_paste_service (settings, "0x0st", &error));
  g_assert_no_error (error);
  g_assert_cmpstr (nuvashalauncher_settings_get_log_paste_service (settings), ==, "0x0st");
  g_assert_false (nuvashalauncher_settings_set_log_paste_service (settings, "evil.example", &error));
  g_assert_error (error, NUVASHALAUNCHER_SETTINGS_ERROR, NUVASHALAUNCHER_SETTINGS_ERROR_INVALID);
  g_clear_error (&error);
  g_assert_cmpstr (nuvashalauncher_settings_get_log_paste_service (settings), ==, "0x0st");
  g_assert_true (nuvashalauncher_settings_set_log_paste_service (settings, "mclogs", &error));
  g_assert_no_error (error);
}

int
main (int argc, char **argv)
{
  g_autofree char *config_home = NULL;
  g_autofree char *cache_home = NULL;

  g_test_init (&argc, &argv, NULL);
  root = g_dir_make_tmp ("nuvashalauncher-settings-XXXXXX", NULL);
  g_assert_nonnull (root);
  config_home = g_build_filename (root, "config", NULL);
  cache_home = g_build_filename (root, "cache", NULL);
  g_mkdir_with_parents (config_home, 0755);
  g_mkdir_with_parents (cache_home, 0755);
  g_setenv ("XDG_CONFIG_HOME", config_home, TRUE);
  g_setenv ("XDG_CACHE_HOME", cache_home, TRUE);

  g_test_add_func ("/settings/defaults", test_defaults);
  g_test_add_func ("/settings/persistence", test_persistence);
  g_test_add_func ("/settings/invalid-expiration", test_invalid_expiration);
  g_test_add_func ("/settings/limits", test_setting_limits);
  g_test_add_func ("/settings/missing-schema-fallback", test_missing_schema_fallback);
  g_test_add_func ("/settings/locked-keyring", test_locked_keyring);
  g_test_add_func ("/settings/properties", test_settings_all_properties);
  g_test_add_func ("/cache/paths", test_cache_paths);
  g_test_add_func ("/cache/cleanup", test_cache_cleanup);

  return g_test_run ();
}
