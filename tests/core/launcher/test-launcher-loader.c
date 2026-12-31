/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "launcher/launcher-private.h"
#include "loaders/loaders.h"
#include "util/task.h"
#include "download/download.h"
#include "util/fs.h"
#include <libsoup/soup.h>

#include <glib.h>
#include <glib/gstdio.h>
#include <stdlib.h>

#include "test-launcher-instance.h"

static char *root;

static void
test_manifest_ready_error_handling (void)
{
  g_autoptr (NuvashaLauncherInstance) instance = create_launch_instance (root, "manifest-fail", NUVASHALAUNCHER_LOADER_FABRIC);
  g_autoptr (NuvashaLauncher) launcher = nuvashalauncher_launcher_new (instance, NULL, NULL);

  NuvashaLauncherTaskScope *scope = nuvashalauncher_task_scope_new_tagged (
    NULL, NULL, NULL, NULL, "nuvashalauncher-task-scope");
  nuvashalauncher_task_scope_return_error (
    scope, g_error_new_literal (G_IO_ERROR, G_IO_ERROR_FAILED, "failed to get manifest"));

  on_manifest_ready (NULL, G_ASYNC_RESULT (nuvashalauncher_task_scope_task (scope)),
                     launcher_gen_call_new (launcher));
  nuvashalauncher_task_scope_unref (scope);

  g_assert_cmpint (nuvashalauncher_launcher_get_state (launcher), ==, NUVASHALAUNCHER_LAUNCH_FAILED);
}

static void
test_manifest_ready_unsupported_loader (void)
{
  /* Instance with unsupported loader or empty loader-version */
  g_autofree char *dir = g_build_filename (root, "unsupported-loader-inst", NULL);
  g_autoptr (GError) error = NULL;
  g_assert_cmpint (g_mkdir_with_parents (dir, 0755), ==, 0);

  /* Create instance with Fabric but no loader-version */
  g_autoptr (NuvashaLauncherInstance) instance =
    nuvashalauncher_instance_new (NULL, "unsupported-loader-inst", dir, "1.20.1",
                                  NUVASHALAUNCHER_LOADER_FABRIC, &error);
  g_assert_no_error (error);
  g_assert_nonnull (instance);

  g_autoptr (NuvashaLauncher) launcher = nuvashalauncher_launcher_new (instance, NULL, NULL);

  g_autoptr (NuvashaLauncherVersionManifest) manifest =
    g_object_new (NUVASHALAUNCHER_TYPE_VERSION_MANIFEST, NULL);

  NuvashaLauncherTaskScope *scope = nuvashalauncher_task_scope_new_tagged (
    NULL, NULL, NULL, NULL, "nuvashalauncher-task-scope");
  nuvashalauncher_task_scope_return_pointer (scope, g_object_ref (manifest), g_object_unref);

  on_manifest_ready (NULL, G_ASYNC_RESULT (nuvashalauncher_task_scope_task (scope)),
                     launcher_gen_call_new (launcher));
  nuvashalauncher_task_scope_unref (scope);

  g_assert_cmpint (nuvashalauncher_launcher_get_state (launcher), ==, NUVASHALAUNCHER_LAUNCH_FAILED);
}

static void
serve_loader_profile (SoupServer *server G_GNUC_UNUSED, SoupServerMessage *message,
                      const char *path, GHashTable *query G_GNUC_UNUSED, gpointer data)
{
  guint *requests = data;
  (*requests)++;
  g_assert_true (g_str_has_suffix (path, "/versions/loader/1.20.1/0.15.0/profile/json"));
  const char *json = "{\"id\":\"loader\",\"inheritsFrom\":\"1.20.1\","
                     "\"mainClass\":\"example.Loader\",\"libraries\":[]}";
  soup_server_message_set_status (message, SOUP_STATUS_OK, NULL);
  soup_server_message_set_response (message, "application/json", SOUP_MEMORY_COPY, json, strlen (json));
}

static void
test_cached_game (gconstpointer data)
{
  NuvashaLauncherLoader loader = GPOINTER_TO_INT (data);
  guint requests = 0;
  g_autoptr (SoupServer) server = soup_server_new (NULL, NULL);
  soup_server_add_handler (server, NULL, serve_loader_profile, &requests, NULL);
  g_assert_true (soup_server_listen_local (server, 0, SOUP_SERVER_LISTEN_IPV4_ONLY, NULL));
  GSList *uris = soup_server_get_uris (server);
  g_autofree char *profile_base = g_strdup_printf ("http://127.0.0.1:%d", g_uri_get_port (uris->data));
  g_slist_free_full (uris, (GDestroyNotify) g_uri_unref);
  nuvashalauncher_loaders_set_meta_base_url (profile_base);

  /* A cached document passes checksum validation but lacks client downloads.
   * Resolve must fail without starting Java or leaking a download row. */
  const char *game = "{\"id\":\"1.20.1\",\"type\":\"release\",\"mainClass\":\"example.Main\"}";
  g_autofree char *cache = g_build_filename (g_get_user_cache_dir (),
                                            NUVASHALAUNCHER_VERSIONS_CACHE_SUBDIR, NULL);
  g_assert_cmpint (g_mkdir_with_parents (cache, 0700), ==, 0);
  g_autofree char *path = g_build_filename (cache, "1.20.1.json", NULL);
  g_assert_true (g_file_set_contents (path, game, -1, NULL));
  g_autofree char *hash = g_compute_checksum_for_string (G_CHECKSUM_SHA1, game, -1);
  g_autofree char *json = g_strdup_printf (
    "{\"latest\":{\"release\":\"1.20.1\",\"snapshot\":\"1.20.1\"},"
    "\"versions\":[{\"id\":\"1.20.1\",\"type\":\"release\",\"url\":\"%s/game\","
    "\"time\":\"2024-01-01T00:00:00Z\",\"releaseTime\":\"2024-01-01T00:00:00Z\","
    "\"sha1\":\"%s\"}]}", profile_base, hash);
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherVersionManifest) manifest =
    nuvashalauncher_version_manifest_new_from_json (json, -1, &error);
  g_assert_no_error (error);
  g_autoptr (NuvashaLauncherInstance) instance = create_launch_instance (root, "incomplete", NUVASHALAUNCHER_LOADER_FABRIC);
  g_object_set (instance, "loader", loader, "loader-version", "0.15.0", NULL);
  g_autoptr (NuvashaLauncher) launcher = nuvashalauncher_launcher_new (instance, NULL, NULL);
  launcher->version = g_strdup ("1.20.1");
  if (loader == NUVASHALAUNCHER_LOADER_FORGE)
    g_object_set (instance, "java-path", "/bin/false", NULL);
  else
    launcher->preparation.java_executable = g_strdup ("/bin/false");
  launcher->preparation.cancellable = g_cancellable_new ();
  g_autoptr (NuvashaLauncherTaskScope) scope = nuvashalauncher_task_scope_new_tagged (
    NULL, NULL, NULL, NULL, "nuvashalauncher-task-scope");
  nuvashalauncher_task_scope_return_pointer (scope, g_object_ref (manifest), g_object_unref);
  on_manifest_ready (NULL, G_ASYNC_RESULT (nuvashalauncher_task_scope_task (scope)),
                     launcher_gen_call_new (launcher));
  gint64 deadline = g_get_monotonic_time () + 5 * G_TIME_SPAN_SECOND;
  if (loader == NUVASHALAUNCHER_LOADER_FORGE)
    {
      /* Stop after loading the game document, while the Java probe owns the request. */
      while (launcher->state != NUVASHALAUNCHER_LAUNCH_LAUNCHING && g_get_monotonic_time () < deadline)
        {
          g_main_context_iteration (NULL, FALSE);
          g_usleep (1000);
        }
      g_assert_cmpint (launcher->state, ==, NUVASHALAUNCHER_LAUNCH_LAUNCHING);
      nuvashalauncher_launcher_stop (launcher);
      NuvashaLauncher *weak = launcher;
      g_object_add_weak_pointer (G_OBJECT (launcher), (gpointer *) &weak);
      g_clear_object (&launcher);
      while (weak && g_get_monotonic_time () < deadline)
        {
          g_main_context_iteration (NULL, FALSE);
          g_usleep (1000);
        }
      g_assert_null (weak);
      nuvashalauncher_loaders_set_meta_base_url (NULL);
      return;
    }

  while (launcher->state != NUVASHALAUNCHER_LAUNCH_FAILED && g_get_monotonic_time () < deadline)
    {
      g_main_context_iteration (NULL, FALSE);
      g_usleep (1000);
    }
  g_assert_cmpint (launcher->state, ==, NUVASHALAUNCHER_LAUNCH_FAILED);
  g_assert_nonnull (launcher->launch_error);
  g_assert_cmpuint (requests, ==, loader == NUVASHALAUNCHER_LOADER_VANILLA ? 0 : 1);
  g_assert_null (launcher->preparation.resolved);
  g_assert_cmpuint (nuvashalauncher_downloads_get_all ()->len, ==, 0);
  nuvashalauncher_loaders_set_meta_base_url (NULL);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  root = g_dir_make_tmp ("nuvashalauncher-loader-test-XXXXXX", NULL);
  g_assert_nonnull (root);
  g_setenv ("XDG_CACHE_HOME", root, TRUE);

  g_test_add_func ("/launcher/loader/manifest-error", test_manifest_ready_error_handling);
  g_test_add_func ("/launcher/loader/unsupported-loader", test_manifest_ready_unsupported_loader);

  g_test_add_data_func ("/launcher/loader/vanilla", GINT_TO_POINTER (NUVASHALAUNCHER_LOADER_VANILLA), test_cached_game);
  g_test_add_data_func ("/launcher/loader/fabric", GINT_TO_POINTER (NUVASHALAUNCHER_LOADER_FABRIC), test_cached_game);
  g_test_add_data_func ("/launcher/loader/quilt", GINT_TO_POINTER (NUVASHALAUNCHER_LOADER_QUILT), test_cached_game);
  g_test_add_data_func ("/launcher/loader/cancel-forge", GINT_TO_POINTER (NUVASHALAUNCHER_LOADER_FORGE), test_cached_game);
  int ret = g_test_run ();

  nuvashalauncher_fs_remove_tree (root);
  g_free (root);
  return ret;
}
