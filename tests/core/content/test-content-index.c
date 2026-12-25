/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "content/content-index.h"
#include "content/content-files.h"
#include "test-common.h"

#include <glib.h>
#include <glib/gstdio.h>

typedef struct {
  GMainLoop *loop;
  guint *completed;
  guint expected;
  NuvashaLauncherTaskScope *operation;
} UpdateWait;

static void
update_done (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
             gpointer user_data)
{
  UpdateWait *wait = user_data;
  g_autoptr (GError) error = NULL;

  if (!nuvashalauncher_content_index_modify_finish (result, &error))
    g_error ("content index update failed: %s", error->message);

  (*wait->completed)++;
  if (*wait->completed == wait->expected)
    g_main_loop_quit (wait->loop);

  nuvashalauncher_task_scope_unref (wait->operation);
  wait->operation = NULL;
  g_free (wait);
}

typedef struct {
  GMainLoop *loop;
  NuvashaLauncherTaskScope *operation;
  GPtrArray *entries;
  GError *error;
} LoadWait;

static void
load_done (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
           gpointer user_data)
{
  LoadWait *wait = user_data;

  wait->entries = nuvashalauncher_content_index_load_finish (result, &wait->error);
  nuvashalauncher_task_scope_unref (wait->operation);
  wait->operation = NULL;
  g_main_loop_quit (wait->loop);
}

static void
start_update (const char *root, NuvashaLauncherContentIndexEntry *entry,
              GMainLoop *loop, guint *completed, guint expected)
{
  UpdateWait *wait = g_new0 (UpdateWait, 1);

  wait->loop = loop;
  wait->completed = completed;
  wait->expected = expected;
  wait->operation = nuvashalauncher_content_index_update_async (
    root, NUVASHALAUNCHER_CONTENT_MOD, entry, update_done, wait);
}

static void
start_remove (const char *root, const char *filename,
              GMainLoop *loop, guint *completed, guint expected)
{
  UpdateWait *wait = g_new0 (UpdateWait, 1);

  wait->loop = loop;
  wait->completed = completed;
  wait->expected = expected;
  wait->operation = nuvashalauncher_content_index_remove_async (
    root, NUVASHALAUNCHER_CONTENT_MOD, filename, update_done, wait);
}

static void
test_concurrent_updates_are_serialized (void)
{
  g_autofree char *root = g_dir_make_tmp ("nuvashalauncher-content-index-XXXXXX", NULL);
  g_autofree char *index_path = NULL;
  g_autofree char *mods_directory = g_build_filename (root, "mods", NULL);
  GMainLoop *loop = g_main_loop_new (NULL, FALSE);
  guint completed = 0;
  NuvashaLauncherContentIndexEntry first = {
    .filename = "first.jar",
    .hash = "first-sha1",
    .hash512 = "first-sha512",
    .download_url = "https://cdn.example/first.jar",
    .env_client = "required",
    .env_server = "required",
    .project_id = "first",
    .project_name = "First",
    .description = "First mod description",
    .metadata_checked = TRUE,
    .version_id = "first-version",
    .version_name = "1.0",
  };
  NuvashaLauncherContentIndexEntry second = {
    .filename = "second.jar",
    .hash = "second-sha1",
    .hash512 = "second-sha512",
    .download_url = "https://cdn.example/second.jar",
    .env_client = "required",
    .env_server = "required",
    .project_id = "second",
    .project_name = "Second",
    .metadata_checked = TRUE,
    .version_id = "second-version",
    .version_name = "1.0",
  };

  g_assert_cmpint (g_mkdir (mods_directory, 0755), ==, 0);

  start_update (root, &first, loop, &completed, 2);
  start_update (root, &second, loop, &completed, 2);
  g_main_loop_run (loop);

  index_path = nuvashalauncher_content_index_path (
    root, NUVASHALAUNCHER_CONTENT_MOD);
  g_assert_true (g_str_has_suffix (index_path, "/.index.json"));
  g_assert_true (g_file_test (index_path, G_FILE_TEST_IS_REGULAR));

  {
    g_autofree char *metadata = NULL;
    gsize length = 0;

    g_assert_true (g_file_get_contents (index_path, &metadata, &length, NULL));
    g_assert_nonnull (g_strstr_len (metadata, (gssize) length, "\"version\":2"));
    g_assert_nonnull (g_strstr_len (metadata, (gssize) length, "first.jar"));
    g_assert_nonnull (g_strstr_len (metadata, (gssize) length, "second.jar"));
  }

  {
    LoadWait load = { .loop = loop };
    load.operation = nuvashalauncher_content_index_load_async (
      root, NUVASHALAUNCHER_CONTENT_MOD, load_done, &load);
    g_main_loop_run (loop);
    g_assert_no_error (load.error);
    g_assert_nonnull (load.entries);
    g_assert_cmpuint (load.entries->len, ==, 2);
    g_ptr_array_unref (load.entries);
  }

  /* Remove + update in the same turn execute in strict FIFO order. */
  completed = 0;
  start_remove (root, "first.jar", loop, &completed, 2);
  NuvashaLauncherContentIndexEntry renamed = first;
  renamed.filename = "first.jar.disabled";
  start_update (root, &renamed, loop, &completed, 2);
  g_main_loop_run (loop);

  {
    LoadWait load = { .loop = loop };
    load.operation = nuvashalauncher_content_index_load_async (
      root, NUVASHALAUNCHER_CONTENT_MOD, load_done, &load);
    g_main_loop_run (loop);
    g_assert_no_error (load.error);
    g_assert_nonnull (load.entries);
    g_assert_cmpuint (load.entries->len, ==, 2);
    gboolean found_disabled = FALSE;
    gboolean found_old = FALSE;
    for (guint i = 0; i < load.entries->len; i++)
      {
        NuvashaLauncherContentIndexEntry *e = g_ptr_array_index (load.entries, i);
        if (g_strcmp0 (e->filename, "first.jar.disabled") == 0)
          {
            g_assert_cmpstr (e->description, ==, first.description);
            g_assert_true (e->metadata_checked);
            found_disabled = TRUE;
          }
        if (g_strcmp0 (e->filename, "first.jar") == 0)
          found_old = TRUE;
        if (g_strcmp0 (e->filename, "second.jar") == 0)
          {
            g_assert_cmpstr (e->description, ==, "");
            g_assert_true (e->metadata_checked);
          }
      }
    g_assert_true (found_disabled);
    g_assert_false (found_old);
    g_ptr_array_unref (load.entries);
  }

  g_main_loop_unref (loop);
  test_remove_tree (root);
}

static void
test_invalid_entry_fails_without_partial_results (void)
{
  g_autofree char *root = g_dir_make_tmp ("nuvashalauncher-content-index-bad-XXXXXX", NULL);
  g_autofree char *directory = g_build_filename (root, "mods", NULL);
  g_autofree char *consolidated = g_build_filename (directory, ".index.json", NULL);
  GMainLoop *loop = g_main_loop_new (NULL, FALSE);

  g_assert_cmpint (g_mkdir_with_parents (directory, 0700), ==, 0);
  g_assert_true (g_file_set_contents (consolidated,
                                      "{\"version\":1,\"entries\":{}}",
                                      -1, NULL));
  {
    LoadWait wait = { .loop = loop };
    wait.operation = nuvashalauncher_content_index_load_async (
      root, NUVASHALAUNCHER_CONTENT_MOD, load_done, &wait);
    g_main_loop_run (loop);
    g_assert_null (wait.entries);
    g_assert_error (wait.error, NUVASHALAUNCHER_CONTENT_INDEX_ERROR,
                    NUVASHALAUNCHER_CONTENT_INDEX_ERROR_INVALID);
    g_clear_error (&wait.error);
  }

  g_main_loop_unref (loop);
  test_remove_tree (root);
  g_print ("ok - an invalid content index fails atomically\n");
}

static void
scan_done (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer user_data)
{
  LoadWait *wait = user_data;
  wait->entries = nuvashalauncher_content_scan_finish (result, &wait->error);
  g_main_loop_quit (wait->loop);
}

static void
test_legacy_timestamp_verifies_hash (void)
{
  g_autofree char *root = g_dir_make_tmp ("nuvashalauncher-content-old-index-XXXXXX", NULL);
  g_autofree char *mods = g_build_filename (root, "mods", NULL);
  g_autofree char *path = g_build_filename (mods, "example.jar", NULL);
  g_autofree char *old_hash = g_compute_checksum_for_string (G_CHECKSUM_SHA1, "old", -1);
  g_autofree char *new_hash = g_compute_checksum_for_string (G_CHECKSUM_SHA1, "new", -1);
  g_autoptr (GMainLoop) loop = g_main_loop_new (NULL, FALSE);
  g_autoptr (GFile) file = g_file_new_for_path (path);
  guint completed = 0;
  NuvashaLauncherContentIndexEntry legacy = {
    .filename = "example.jar", .size = 3, .mtime_usec = 123456,
    .hash = old_hash, .project_id = "example-project"
  };

  g_assert_cmpint (g_mkdir (mods, 0755), ==, 0);
  start_update (root, &legacy, loop, &completed, 1);
  g_main_loop_run (loop);

  for (guint i = 0; i < 2; i++)
    {
      g_autoptr (GFileInfo) time = g_file_info_new ();
      g_assert_true (g_file_set_contents (path, i == 0 ? "old" : "new", 3, NULL));
      g_file_info_set_attribute_uint64 (time, G_FILE_ATTRIBUTE_TIME_MODIFIED, 1700000000 + i);
      g_file_info_set_attribute_uint32 (time, G_FILE_ATTRIBUTE_TIME_MODIFIED_USEC, 123456);
      g_assert_true (g_file_set_attributes_from_info (file, time, G_FILE_QUERY_INFO_NONE, NULL, NULL));

      LoadWait wait = { .loop = loop };
      g_autoptr (NuvashaLauncherTaskScope) operation = nuvashalauncher_content_scan_async (
        root, NUVASHALAUNCHER_CONTENT_MOD, scan_done, &wait);
      g_main_loop_run (loop);
      g_assert_no_error (wait.error);
      g_assert_cmpuint (wait.entries->len, ==, 1);
      NuvashaLauncherContentFile *content = g_ptr_array_index (wait.entries, 0);
      g_assert_cmpstr (content->sha1, ==, i == 0 ? old_hash : new_hash);
      g_assert_cmpstr (content->project_id, ==, i == 0 ? legacy.project_id : NULL);
      g_ptr_array_unref (wait.entries);
    }

  test_remove_tree (root);
}

static void
test_murmur2_and_empty_provider_persistence (void)
{
  g_autofree char *root = g_dir_make_tmp ("nuvashalauncher-content-m2-XXXXXX", NULL);
  g_autofree char *mods = g_build_filename (root, "mods", NULL);
  g_autoptr (GError) error = NULL;
  g_assert_cmpint (g_mkdir (mods, 0755), ==, 0);

  NuvashaLauncherContentIndexEntry local = {
    .filename = "local-only.jar",
    .size = 42,
    .murmur2 = 0x12345678u,
    .metadata_checked = TRUE,
  };
  g_autoptr (GPtrArray) batch = g_ptr_array_new ();
  g_ptr_array_add (batch, &local);
  g_assert_true (nuvashalauncher_content_index_update_batch_sync (
    root, NUVASHALAUNCHER_CONTENT_MOD, batch, &error));
  g_assert_no_error (error);

  g_autoptr (GPtrArray) loaded =
    nuvashalauncher_content_index_load_sync (root, NUVASHALAUNCHER_CONTENT_MOD, &error);
  g_assert_no_error (error);
  g_assert_nonnull (loaded);
  g_assert_cmpuint (loaded->len, ==, 1);

  NuvashaLauncherContentIndexEntry *e = g_ptr_array_index (loaded, 0);
  g_assert_cmpuint (e->murmur2, ==, 0x12345678u);
  /* Local file without project_id must NOT be labeled "Modrinth". */
  g_assert_true (e->provider == NULL || e->provider[0] == '\0');

  test_remove_tree (root);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/content-index/legacy-timestamp", test_legacy_timestamp_verifies_hash);
  g_test_add_func ("/content-index/concurrent-updates",
                   test_concurrent_updates_are_serialized);
  g_test_add_func ("/content-index/invalid-entry",
                   test_invalid_entry_fails_without_partial_results);
  g_test_add_func ("/content-index/murmur2-and-empty-provider",
                   test_murmur2_and_empty_provider_persistence);
  return g_test_run ();
}
