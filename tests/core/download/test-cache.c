/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "download/cache.h"
#include "util/fs.h"

#include <glib/gstdio.h>
#include <utime.h>

typedef struct
{
  GMainLoop *loop;
  gboolean ok;
  GError *error;
} CacheWait;

static void
on_cache_done (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer user_data)
{
  CacheWait *wait = user_data;

  wait->ok = g_task_propagate_boolean (G_TASK (result), &wait->error);
  g_main_loop_quit (wait->loop);
}

static void
test_cache_directories_and_clear_and_prune (void)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *tmp = g_dir_make_tmp ("nuvasha-cache-XXXXXX", &error);
  g_assert_no_error (error);

  g_setenv ("XDG_CACHE_HOME", tmp, TRUE);

  g_autofree char *api_dir = nuvashalauncher_cache_get_api_directory ();
  g_autofree char *files_dir = nuvashalauncher_cache_get_files_directory ();
  g_autofree char *mr_api_dir =
    nuvashalauncher_cache_get_provider_api_directory (NUVASHALAUNCHER_CACHE_PROVIDER_MODRINTH);
  g_autofree char *mr_files_dir =
    nuvashalauncher_cache_get_provider_files_directory (NUVASHALAUNCHER_CACHE_PROVIDER_MODRINTH);
  g_autofree char *cf_api_dir =
    nuvashalauncher_cache_get_provider_api_directory (NUVASHALAUNCHER_CACHE_PROVIDER_CURSEFORGE);
  g_autofree char *cf_files_dir =
    nuvashalauncher_cache_get_provider_files_directory (NUVASHALAUNCHER_CACHE_PROVIDER_CURSEFORGE);
  g_autofree char *img_ext_dir = nuvashalauncher_cache_get_images_external_directory ();
  g_autofree char *img_loc_dir = nuvashalauncher_cache_get_images_local_directory ();
  g_autofree char *capes_dir = nuvashalauncher_cache_get_capes_directory ();
  g_autofree char *versions_dir = nuvashalauncher_cache_get_versions_directory ();
  g_autofree char *java_cache_file = nuvashalauncher_cache_get_java_file ();
  g_assert_true (g_str_has_prefix (api_dir, tmp));
  g_assert_true (g_str_has_prefix (files_dir, tmp));
  g_assert_true (g_str_has_suffix (api_dir, "/nuvashalauncher/api"));
  g_assert_true (g_str_has_suffix (files_dir, "/nuvashalauncher/files"));
  g_assert_true (g_str_has_suffix (mr_api_dir, "/nuvashalauncher/modrinth/api"));
  g_assert_true (g_str_has_suffix (mr_files_dir, "/nuvashalauncher/modrinth/files"));
  g_assert_true (g_str_has_suffix (cf_api_dir, "/nuvashalauncher/curseforge/api"));
  g_assert_true (g_str_has_suffix (cf_files_dir, "/nuvashalauncher/curseforge/files"));
  g_assert_true (g_str_has_suffix (img_ext_dir, "/nuvashalauncher/images/external"));
  g_assert_true (g_str_has_suffix (img_loc_dir, "/nuvashalauncher/images/local"));
  g_assert_true (g_str_has_suffix (capes_dir, "/nuvashalauncher/images/capes"));
  g_assert_true (g_str_has_suffix (versions_dir, "/nuvashalauncher/versions"));
  g_assert_true (g_str_has_suffix (java_cache_file, "/nuvashalauncher/java-cache.json"));

  g_assert_cmpint (g_mkdir_with_parents (api_dir, 0755), ==, 0);
  g_assert_cmpint (g_mkdir_with_parents (files_dir, 0755), ==, 0);
  g_assert_cmpint (g_mkdir_with_parents (mr_api_dir, 0755), ==, 0);
  g_assert_cmpint (g_mkdir_with_parents (mr_files_dir, 0755), ==, 0);
  g_assert_cmpint (g_mkdir_with_parents (cf_api_dir, 0755), ==, 0);
  g_assert_cmpint (g_mkdir_with_parents (cf_files_dir, 0755), ==, 0);
  g_assert_cmpint (g_mkdir_with_parents (img_ext_dir, 0755), ==, 0);
  g_assert_cmpint (g_mkdir_with_parents (img_loc_dir, 0755), ==, 0);
  g_assert_cmpint (g_mkdir_with_parents (capes_dir, 0755), ==, 0);

  g_autofree char *old_api = g_build_filename (api_dir, "old.json", NULL);
  g_autofree char *fresh_api = g_build_filename (api_dir, "fresh.json", NULL);
  g_autofree char *cached_file = g_build_filename (files_dir, "artifact.jar", NULL);
  g_autofree char *old_mr_api = g_build_filename (mr_api_dir, "old-mr.json", NULL);
  g_autofree char *fresh_mr_api = g_build_filename (mr_api_dir, "fresh-mr.json", NULL);
  g_autofree char *mr_file = g_build_filename (mr_files_dir, "modrinth.jar", NULL);
  g_autofree char *old_cf_api = g_build_filename (cf_api_dir, "old-cf.json", NULL);
  g_autofree char *fresh_cf_api = g_build_filename (cf_api_dir, "fresh-cf.json", NULL);
  g_autofree char *cf_file = g_build_filename (cf_files_dir, "curseforge.jar", NULL);

  g_assert_true (g_file_set_contents (old_api, "{}", -1, &error));
  g_assert_no_error (error);
  g_assert_true (g_file_set_contents (fresh_api, "{}", -1, &error));
  g_assert_no_error (error);
  g_assert_true (g_file_set_contents (cached_file, "jar", -1, &error));
  g_assert_no_error (error);
  g_assert_true (g_file_set_contents (old_mr_api, "{}", -1, &error));
  g_assert_no_error (error);
  g_assert_true (g_file_set_contents (fresh_mr_api, "{}", -1, &error));
  g_assert_no_error (error);
  g_assert_true (g_file_set_contents (mr_file, "jar", -1, &error));
  g_assert_no_error (error);
  g_assert_true (g_file_set_contents (old_cf_api, "{}", -1, &error));
  g_assert_no_error (error);
  g_assert_true (g_file_set_contents (fresh_cf_api, "{}", -1, &error));
  g_assert_no_error (error);
  g_assert_true (g_file_set_contents (cf_file, "jar", -1, &error));
  g_assert_no_error (error);

  /* Age old API entries by 2 hours so prune with 60s max age removes only them. */
  struct utimbuf old_times = {
    .actime = (time_t) (g_get_real_time () / 1000000 - 7200),
    .modtime = (time_t) (g_get_real_time () / 1000000 - 7200)
  };
  g_assert_cmpint (utime (old_api, &old_times), ==, 0);
  g_assert_cmpint (utime (old_mr_api, &old_times), ==, 0);
  g_assert_cmpint (utime (old_cf_api, &old_times), ==, 0);

  CacheWait prune_wait = { .loop = g_main_loop_new (NULL, FALSE) };
  NuvashaLauncherTaskScope *prune_scope =
    nuvashalauncher_cache_prune_async (60, on_cache_done, &prune_wait);
  g_main_loop_run (prune_wait.loop);
  nuvashalauncher_task_scope_unref (prune_scope);
  g_main_loop_unref (prune_wait.loop);
  g_assert_no_error (prune_wait.error);
  g_assert_true (prune_wait.ok);

  g_assert_false (g_file_test (old_api, G_FILE_TEST_EXISTS));
  g_assert_true (g_file_test (fresh_api, G_FILE_TEST_EXISTS));
  g_assert_true (g_file_test (cached_file, G_FILE_TEST_EXISTS));
  g_assert_false (g_file_test (old_mr_api, G_FILE_TEST_EXISTS));
  g_assert_true (g_file_test (fresh_mr_api, G_FILE_TEST_EXISTS));
  g_assert_true (g_file_test (mr_file, G_FILE_TEST_EXISTS));
  g_assert_false (g_file_test (old_cf_api, G_FILE_TEST_EXISTS));
  g_assert_true (g_file_test (fresh_cf_api, G_FILE_TEST_EXISTS));
  g_assert_true (g_file_test (cf_file, G_FILE_TEST_EXISTS));

  /* A second if-due prune immediately afterward should be skipped. */
  g_assert_null (nuvashalauncher_cache_prune_if_due_async (60, NULL, NULL));

  CacheWait skip_wait = { .loop = g_main_loop_new (NULL, FALSE) };
  NuvashaLauncherTaskScope *skip_scope =
    nuvashalauncher_cache_prune_if_due_async (60, on_cache_done, &skip_wait);
  g_assert_nonnull (skip_scope);
  g_main_loop_run (skip_wait.loop);
  nuvashalauncher_task_scope_unref (skip_scope);
  g_main_loop_unref (skip_wait.loop);
  g_assert_no_error (skip_wait.error);
  g_assert_false (skip_wait.ok);

  /* Now clear all caches and verify everything under nuvashalauncher cache is gone. */
  CacheWait clear_wait = { .loop = g_main_loop_new (NULL, FALSE) };
  NuvashaLauncherTaskScope *clear_scope =
    nuvashalauncher_cache_clear_all_async (on_cache_done, &clear_wait);
  g_main_loop_run (clear_wait.loop);
  nuvashalauncher_task_scope_unref (clear_scope);
  g_main_loop_unref (clear_wait.loop);
  g_assert_no_error (clear_wait.error);
  g_assert_true (clear_wait.ok);

  g_assert_false (g_file_test (fresh_api, G_FILE_TEST_EXISTS));
  g_assert_false (g_file_test (cached_file, G_FILE_TEST_EXISTS));
  g_assert_false (g_file_test (fresh_mr_api, G_FILE_TEST_EXISTS));
  g_assert_false (g_file_test (mr_file, G_FILE_TEST_EXISTS));
  g_assert_false (g_file_test (fresh_cf_api, G_FILE_TEST_EXISTS));
  g_assert_false (g_file_test (cf_file, G_FILE_TEST_EXISTS));

  nuvashalauncher_fs_remove_tree (tmp);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/core/cache/dirs-prune-clear", test_cache_directories_and_clear_and_prune);
  return g_test_run ();
}
