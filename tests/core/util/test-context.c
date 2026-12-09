/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "util/context.h"
#include "java/java-private.h"
#include "test-common.h"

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
  g_autofree char *accounts_path = g_build_filename (tmp, "accounts.json", NULL);
  g_autofree char *instances_dir = g_build_filename (tmp, "instances-root", NULL);

  g_autoptr (NuvashaLauncherContext) ctx =
    nuvashalauncher_context_new_with_paths (accounts_path, instances_dir);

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

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/context/default-services", test_context_default_services);
  g_test_add_func ("/context/isolated-paths", test_context_isolated_paths);
  return g_test_run ();
}
