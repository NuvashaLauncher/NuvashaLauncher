/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "app/context.h"
#include "curseforge/curseforge.h"
#include "test-common.h"

static void
test_curseforge_key_setting (void)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherSettings) settings = nuvashalauncher_settings_new ();
  g_assert_true (nuvashalauncher_settings_set_curseforge_api_key (settings, "", &error));
  g_autoptr (NuvashaLauncherContext) ctx = nuvashalauncher_context_new ();
  NuvashaLauncherCurseforgeClient *client = nuvashalauncher_curseforge_client_get_default ();
  g_autofree char *fallback = g_strdup (nuvashalauncher_curseforge_client_get_api_key (client));

  g_assert_true (nuvashalauncher_settings_set_curseforge_api_key (
    nuvashalauncher_context_get_settings (ctx), "test-key", &error));
  g_assert_cmpstr (nuvashalauncher_curseforge_client_get_api_key (client), ==, "test-key");

  g_clear_object (&ctx);
  nuvashalauncher_curseforge_set_api_key (NULL);
  ctx = nuvashalauncher_context_new ();
  g_assert_cmpstr (nuvashalauncher_curseforge_client_get_api_key (client), ==, "test-key");
  g_assert_true (nuvashalauncher_settings_set_curseforge_api_key (
    nuvashalauncher_context_get_settings (ctx), "", &error));
  g_assert_no_error (error);
  g_assert_cmpstr (nuvashalauncher_curseforge_client_get_api_key (client), ==, fallback);
}

static void
test_context_default_services (void)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *tmp = g_dir_make_tmp ("nuvashalauncher-context-XXXXXX", &error);
  g_assert_no_error (error);
  g_assert_nonnull (tmp);

  g_autoptr (NuvashaLauncherContext) ctx = nuvashalauncher_context_new ();

  g_assert_nonnull (ctx);
  g_assert_true (NUVASHALAUNCHER_IS_SETTINGS (nuvashalauncher_context_get_settings (ctx)));
  g_assert_true (NUVASHALAUNCHER_IS_ACCOUNTS (nuvashalauncher_context_get_accounts (ctx)));
  g_assert_true (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (nuvashalauncher_context_get_instances (ctx)));
  g_assert_true (NUVASHALAUNCHER_IS_DOWNLOADS (nuvashalauncher_context_get_downloads (ctx)));
  g_assert_nonnull (nuvashalauncher_context_get_download_service (ctx));

  g_autoptr (NuvashaLauncherInstanceManager) replacement =
    nuvashalauncher_instance_manager_new (tmp);
  nuvashalauncher_context_set_instances (ctx, replacement);
  g_assert_true (nuvashalauncher_context_get_instances (ctx) == replacement);

  test_remove_tree (tmp);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/context/curseforge-key", test_curseforge_key_setting);
  g_test_add_func ("/context/default-services", test_context_default_services);
  return g_test_run ();
}
