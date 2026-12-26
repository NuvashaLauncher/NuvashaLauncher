/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "app/context.h"
#include "java/java-private.h"
#include "test-common.h"

static void
test_curseforge_key_setting (void)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherSettings) settings = nuvashalauncher_settings_new ();
  g_assert_true (nuvashalauncher_settings_set_curseforge_api_key (settings, "", &error));
  g_autoptr (NuvashaLauncherContext) ctx = nuvashalauncher_context_new ();
  NuvashaLauncherCurseforgeClient *client = nuvashalauncher_context_get_curseforge_client (ctx);
  g_autofree char *fallback = g_strdup (nuvashalauncher_curseforge_client_get_api_key (client));

  g_assert_true (nuvashalauncher_settings_set_curseforge_api_key (
    nuvashalauncher_context_get_settings (ctx), "test-key", &error));
  g_assert_cmpstr (nuvashalauncher_curseforge_client_get_api_key (client), ==, "test-key");

  g_clear_object (&ctx);
  nuvashalauncher_curseforge_set_api_key (NULL);
  ctx = nuvashalauncher_context_new ();
  client = nuvashalauncher_context_get_curseforge_client (ctx);
  g_assert_cmpstr (nuvashalauncher_curseforge_client_get_api_key (client), ==, "test-key");
  g_assert_true (nuvashalauncher_settings_set_curseforge_api_key (
    nuvashalauncher_context_get_settings (ctx), "", &error));
  g_assert_no_error (error);
  g_assert_cmpstr (nuvashalauncher_curseforge_client_get_api_key (client), ==, fallback);
}

static void
test_context_default_services (void)
{
  g_autoptr (NuvashaLauncherContext) ctx = nuvashalauncher_context_new ();

  g_assert_nonnull (ctx);
  g_assert_true (NUVASHALAUNCHER_IS_SETTINGS (nuvashalauncher_context_get_settings (ctx)));
  g_assert_true (NUVASHALAUNCHER_IS_ACCOUNTS (nuvashalauncher_context_get_accounts (ctx)));
  g_assert_true (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (nuvashalauncher_context_get_instances (ctx)));
  g_assert_true (NUVASHALAUNCHER_IS_DOWNLOADS (nuvashalauncher_context_get_downloads (ctx)));
  g_assert_nonnull (nuvashalauncher_context_get_download_service (ctx));
  g_assert_true (nuvashalauncher_context_get_java_cache (ctx) ==
                 nuvashalauncher_java_probe_cache_get_default ());
  g_assert_true (nuvashalauncher_context_get_skin_tracker (ctx) ==
                 nuvashalauncher_skin_activity_tracker_get_default ());
}

static void
test_context_isolated_paths (void)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *tmp = g_dir_make_tmp ("nuvashalauncher-context-XXXXXX", &error);
  g_assert_no_error (error);
  g_assert_nonnull (tmp);
  g_autofree char *instances_dir = g_build_filename (tmp, "instances-root", NULL);

  g_autoptr (NuvashaLauncherContext) ctx =
    nuvashalauncher_context_new_with_paths (instances_dir);

  g_assert_nonnull (ctx);
  g_assert_true (NUVASHALAUNCHER_IS_SETTINGS (nuvashalauncher_context_get_settings (ctx)));
  g_assert_true (NUVASHALAUNCHER_IS_ACCOUNTS (nuvashalauncher_context_get_accounts (ctx)));
  g_assert_true (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (nuvashalauncher_context_get_instances (ctx)));
  g_assert_true (nuvashalauncher_context_get_java_cache (ctx) !=
                 nuvashalauncher_java_probe_cache_get_default ());
  g_assert_true (nuvashalauncher_context_get_skin_tracker (ctx) !=
                 nuvashalauncher_skin_activity_tracker_get_default ());
  g_assert_false (nuvashalauncher_skin_activity_tracker_get_active (
                    nuvashalauncher_context_get_skin_tracker (ctx)));

  g_autoptr (NuvashaLauncherInstanceManager) replacement =
    nuvashalauncher_instance_manager_new (tmp);
  nuvashalauncher_context_set_instances (ctx, replacement);
  g_assert_true (nuvashalauncher_context_get_instances (ctx) == replacement);

  test_remove_tree (tmp);
}

static void
test_context_multi_instance_isolation (void)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *tmp_a = g_dir_make_tmp ("nuvashalauncher-ctx-a-XXXXXX", &error);
  g_assert_no_error (error);
  g_autofree char *tmp_b = g_dir_make_tmp ("nuvashalauncher-ctx-b-XXXXXX", &error);
  g_assert_no_error (error);

  g_autoptr (NuvashaLauncherContext) ctx_a = nuvashalauncher_context_new_with_paths (tmp_a);
  g_autoptr (NuvashaLauncherContext) ctx_b = nuvashalauncher_context_new_with_paths (tmp_b);

  g_assert_true (nuvashalauncher_context_get_settings (ctx_a) !=
                 nuvashalauncher_context_get_settings (ctx_b));
  g_assert_true (nuvashalauncher_context_get_accounts (ctx_a) !=
                 nuvashalauncher_context_get_accounts (ctx_b));
  g_assert_true (nuvashalauncher_context_get_instances (ctx_a) !=
                 nuvashalauncher_context_get_instances (ctx_b));
  g_assert_true (nuvashalauncher_context_get_downloads (ctx_a) !=
                 nuvashalauncher_context_get_downloads (ctx_b));
  g_assert_true (nuvashalauncher_context_get_downloads (ctx_a) !=
                 nuvashalauncher_downloads_get_default ());
  g_assert_true (nuvashalauncher_context_get_download_service (ctx_a) !=
                 nuvashalauncher_context_get_download_service (ctx_b));
  g_assert_true (nuvashalauncher_context_get_download_service (ctx_a) !=
                 nuvashalauncher_downloads_get_service ());
  g_assert_true (nuvashalauncher_context_get_java_cache (ctx_a) !=
                 nuvashalauncher_context_get_java_cache (ctx_b));
  g_assert_true (nuvashalauncher_context_get_skin_tracker (ctx_a) !=
                 nuvashalauncher_context_get_skin_tracker (ctx_b));

  NuvashaLauncherCurseforgeClient *cf_a = nuvashalauncher_context_get_curseforge_client (ctx_a);
  NuvashaLauncherCurseforgeClient *cf_b = nuvashalauncher_context_get_curseforge_client (ctx_b);
  g_assert_true (NUVASHALAUNCHER_IS_CURSEFORGE_CLIENT (cf_a));
  g_assert_true (NUVASHALAUNCHER_IS_CURSEFORGE_CLIENT (cf_b));
  g_assert_true (cf_a != cf_b);
  g_assert_true (cf_a != nuvashalauncher_curseforge_client_get_default ());
  nuvashalauncher_curseforge_client_set_api_key (cf_a, "key-alpha");
  nuvashalauncher_curseforge_client_set_api_key (cf_b, "key-beta");
  nuvashalauncher_curseforge_client_set_base_url (cf_a, "http://127.0.0.1:10001/v1");
  nuvashalauncher_curseforge_client_set_base_url (cf_b, "http://127.0.0.1:10002/v1");
  g_assert_cmpstr (nuvashalauncher_curseforge_client_get_api_key (cf_a), ==, "key-alpha");
  g_assert_cmpstr (nuvashalauncher_curseforge_client_get_api_key (cf_b), ==, "key-beta");
  g_assert_cmpstr (nuvashalauncher_curseforge_client_get_base_url (cf_a), ==, "http://127.0.0.1:10001/v1");
  g_assert_cmpstr (nuvashalauncher_curseforge_client_get_base_url (cf_b), ==, "http://127.0.0.1:10002/v1");

  NuvashaLauncherModrinthClient *mr_a = nuvashalauncher_context_get_modrinth_client (ctx_a);
  NuvashaLauncherModrinthClient *mr_b = nuvashalauncher_context_get_modrinth_client (ctx_b);
  g_assert_true (NUVASHALAUNCHER_IS_MODRINTH_CLIENT (mr_a));
  g_assert_true (NUVASHALAUNCHER_IS_MODRINTH_CLIENT (mr_b));
  g_assert_true (mr_a != mr_b);
  g_assert_true (mr_a != nuvashalauncher_modrinth_client_get_default ());
  g_assert_true (nuvashalauncher_modrinth_client_get_download_service (mr_a) ==
                 nuvashalauncher_context_get_download_service (ctx_a));
  g_assert_true (nuvashalauncher_modrinth_client_get_download_service (mr_b) ==
                 nuvashalauncher_context_get_download_service (ctx_b));
  nuvashalauncher_modrinth_client_set_base_url (mr_a, "http://127.0.0.1:20001/v2");
  nuvashalauncher_modrinth_client_set_base_url (mr_b, "http://127.0.0.1:20002/v2");
  g_assert_cmpstr (nuvashalauncher_modrinth_client_get_base_url (mr_a), ==, "http://127.0.0.1:20001/v2");
  g_assert_cmpstr (nuvashalauncher_modrinth_client_get_base_url (mr_b), ==, "http://127.0.0.1:20002/v2");

  /* Rapid create/teardown stress to catch refcount or singleton leaks under LSan. */
  for (guint i = 0; i < 8; i++)
    {
      g_autoptr (NuvashaLauncherContext) ephemeral =
        nuvashalauncher_context_new_with_paths (tmp_a);
      g_assert_nonnull (nuvashalauncher_context_get_download_service (ephemeral));
    }

  test_remove_tree (tmp_a);
  test_remove_tree (tmp_b);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/context/curseforge-key", test_curseforge_key_setting);
  g_test_add_func ("/context/default-services", test_context_default_services);
  g_test_add_func ("/context/isolated-paths", test_context_isolated_paths);
  g_test_add_func ("/context/multi-instance-isolation", test_context_multi_instance_isolation);
  return g_test_run ();
}
