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
    g_assert_nonnull (g_strstr_len (metadata, (gssize) length, "\"schema_version\" : 1"));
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
  g_autofree char *corrupt = g_build_filename (directory, ".index.json.corrupt", NULL);
  GMainLoop *loop = g_main_loop_new (NULL, FALSE);

  g_assert_cmpint (g_mkdir_with_parents (directory, 0700), ==, 0);

  /* Unsupported schema_version must be left intact and report an error, not quarantined. */
  const char *future = "{\"schema_version\":99,\"entries\":{}}";
  g_assert_true (g_file_set_contents (consolidated, future, -1, NULL));
  {
    LoadWait wait = { .loop = loop };
    wait.operation = nuvashalauncher_content_index_load_async (
      root, NUVASHALAUNCHER_CONTENT_MOD, load_done, &wait);
    g_main_loop_run (loop);
    g_assert_error (wait.error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
    g_clear_error (&wait.error);
    g_assert_null (wait.entries);
    g_assert_true (g_file_test (consolidated, G_FILE_TEST_EXISTS));
    g_assert_false (g_file_test (corrupt, G_FILE_TEST_EXISTS));
  }

  /* Truly corrupt JSON is quarantined cleanly. */
  g_assert_true (g_file_set_contents (consolidated, "{not valid json", -1, NULL));
  {
    LoadWait wait = { .loop = loop };
    wait.operation = nuvashalauncher_content_index_load_async (
      root, NUVASHALAUNCHER_CONTENT_MOD, load_done, &wait);
    g_main_loop_run (loop);
    g_assert_no_error (wait.error);
    g_assert_nonnull (wait.entries);
    g_assert_cmpuint (wait.entries->len, ==, 0);
    g_assert_true (g_file_test (corrupt, G_FILE_TEST_EXISTS));
    g_ptr_array_unref (wait.entries);
  }

  g_main_loop_unref (loop);
  test_remove_tree (root);
  g_print ("ok - unsupported content index stays intact and corrupt index is quarantined\n");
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

static void
test_full_field_roundtrip_and_sorting (void)
{
  g_autofree char *root = g_dir_make_tmp ("nuvashalauncher-content-index-full-XXXXXX", NULL);
  g_autofree char *mods = g_build_filename (root, "mods", NULL);
  g_autoptr (GError) error = NULL;
  g_assert_cmpint (g_mkdir (mods, 0755), ==, 0);

  g_autoptr (GPtrArray) provided = g_ptr_array_new ();
  g_ptr_array_add (provided, (gpointer) "alias-a");
  g_autoptr (GPtrArray) req = g_ptr_array_new ();
  g_ptr_array_add (req, (gpointer) "dep-req");
  g_autoptr (GPtrArray) opt = g_ptr_array_new ();
  g_ptr_array_add (opt, (gpointer) "dep-opt");
  g_autoptr (GPtrArray) inc = g_ptr_array_new ();
  g_ptr_array_add (inc, (gpointer) "dep-bad");

  g_autofree char *in_folder_icon = g_build_filename (mods, "zeta-pack", "pack.png", NULL);
  NuvashaLauncherContentIndexEntry z_entry = {
    .filename = "zeta.jar",
    .size = 1024,
    .mtime_usec = 1700000000123456,
    .murmur2 = 0xCAFEBABEu,
    .hash = "sha1-zeta",
    .hash512 = "sha512-zeta",
    .download_url = "https://cdn.example/zeta.jar",
    .env_client = "optional",
    .env_server = "unsupported",
    .provider = "CurseForge",
    .project_id = "99999",
    .local_id = "zeta",
    .local_version = "2.0.0",
    .project_name = "Zeta Mod",
    .description = "A full-field test entry",
    .authors = "Alice, Bob",
    .homepage = "https://example.org/zeta",
    .license = "MIT",
    .update_locked = TRUE,
    .icon_url = "https://cdn.example/zeta.png",
    .metadata_checked = TRUE,
    .local_icon_member = "assets/zeta/icon.png",
    .local_icon_path = in_folder_icon,
    .version_id = "54321",
    .version_name = "Zeta 2.0.0",
    .provided_ids = provided,
    .required_dependencies = req,
    .optional_dependencies = opt,
    .incompatible_dependencies = inc,
  };
  NuvashaLauncherContentIndexEntry a_entry = {
    .filename = "alpha.jar",
    .size = 128,
    .mtime_usec = 1700000000000000,
    .env_client = "required",
    .env_server = "required",
  };

  g_autoptr (GPtrArray) batch = g_ptr_array_new ();
  g_ptr_array_add (batch, &z_entry);
  g_ptr_array_add (batch, &a_entry);
  g_assert_true (nuvashalauncher_content_index_update_batch_sync (
    root, NUVASHALAUNCHER_CONTENT_MOD, batch, &error));
  g_assert_no_error (error);

  /* Verify pretty-printed, sorted alphabetically (alpha before zeta), and compact. */
  g_autofree char *index_path = nuvashalauncher_content_index_path (root, NUVASHALAUNCHER_CONTENT_MOD);
  g_autofree char *raw = NULL;
  g_assert_true (g_file_get_contents (index_path, &raw, NULL, &error));
  g_assert_no_error (error);
  const char *pos_alpha = strstr (raw, "\"alpha.jar\"");
  const char *pos_zeta = strstr (raw, "\"zeta.jar\"");
  g_assert_nonnull (pos_alpha);
  g_assert_nonnull (pos_zeta);
  g_assert_true (pos_alpha < pos_zeta);
  g_assert_null (strstr (raw, "\"manifest_version\""));
  g_assert_null (strstr (raw, "\"required\""));
  g_assert_null (strstr (raw, "\"filename\""));
  g_assert_nonnull (strstr (raw, "\"zeta-pack/pack.png\""));

  /* Verify every field survives load roundtrip. */
  g_autoptr (GPtrArray) loaded =
    nuvashalauncher_content_index_load_sync (root, NUVASHALAUNCHER_CONTENT_MOD, &error);
  g_assert_no_error (error);
  g_assert_cmpuint (loaded->len, ==, 2);

  gboolean found_zeta = FALSE;
  for (guint i = 0; i < loaded->len; i++)
    {
      NuvashaLauncherContentIndexEntry *e = g_ptr_array_index (loaded, i);
      if (g_strcmp0 (e->filename, "zeta.jar") == 0)
        {
          found_zeta = TRUE;
          g_assert_cmpuint (e->size, ==, 1024);
          g_assert_cmpint (e->mtime_usec, ==, 1700000000123456);
          g_assert_cmpuint (e->murmur2, ==, 0xCAFEBABEu);
          g_assert_cmpstr (e->hash, ==, "sha1-zeta");
          g_assert_cmpstr (e->hash512, ==, "sha512-zeta");
          g_assert_cmpstr (e->download_url, ==, "https://cdn.example/zeta.jar");
          g_assert_cmpstr (e->env_client, ==, "optional");
          g_assert_cmpstr (e->env_server, ==, "unsupported");
          g_assert_cmpstr (e->provider, ==, "CurseForge");
          g_assert_cmpstr (e->project_id, ==, "99999");
          g_assert_cmpstr (e->local_id, ==, "zeta");
          g_assert_cmpstr (e->local_version, ==, "2.0.0");
          g_assert_cmpstr (e->project_name, ==, "Zeta Mod");
          g_assert_cmpstr (e->description, ==, "A full-field test entry");
          g_assert_cmpstr (e->authors, ==, "Alice, Bob");
          g_assert_cmpstr (e->homepage, ==, "https://example.org/zeta");
          g_assert_cmpstr (e->license, ==, "MIT");
          g_assert_true (e->update_locked);
          g_assert_cmpstr (e->icon_url, ==, "https://cdn.example/zeta.png");
          g_assert_true (e->metadata_checked);
          g_assert_cmpstr (e->local_icon_member, ==, "assets/zeta/icon.png");
          g_assert_cmpstr (e->local_icon_path, ==, in_folder_icon);
          g_assert_cmpstr (e->version_id, ==, "54321");
          g_assert_cmpstr (e->version_name, ==, "Zeta 2.0.0");
          g_assert_cmpuint (e->provided_ids->len, ==, 1);
          g_assert_cmpstr (g_ptr_array_index (e->provided_ids, 0), ==, "alias-a");
          g_assert_cmpuint (e->required_dependencies->len, ==, 1);
          g_assert_cmpstr (g_ptr_array_index (e->required_dependencies, 0), ==, "dep-req");
          g_assert_cmpuint (e->optional_dependencies->len, ==, 1);
          g_assert_cmpstr (g_ptr_array_index (e->optional_dependencies, 0), ==, "dep-opt");
          g_assert_cmpuint (e->incompatible_dependencies->len, ==, 1);
          g_assert_cmpstr (g_ptr_array_index (e->incompatible_dependencies, 0), ==, "dep-bad");
        }
      else if (g_strcmp0 (e->filename, "alpha.jar") == 0)
        {
          g_assert_cmpstr (e->env_client, ==, "required");
          g_assert_cmpstr (e->env_server, ==, "required");
          g_assert_false (e->update_locked);
          g_assert_false (e->metadata_checked);
        }
    }
  g_assert_true (found_zeta);

  test_remove_tree (root);
}

static void
test_fractional_counts (void)
{
  g_autofree char *root = g_dir_make_tmp ("nuvasha-counts-XXXXXX", NULL);
  g_autofree char *mods = g_build_filename (root, "mods", NULL);
  g_autofree char *jar = g_build_filename (mods, "local.jar", NULL);
  g_autofree char *index = g_build_filename (mods, ".index.json", NULL);
  g_assert_cmpint (g_mkdir (mods, 0700), ==, 0);
  g_assert_true (g_file_set_contents (jar, "verified", -1, NULL));
  g_autofree char *hash = g_compute_checksum_for_string (G_CHECKSUM_SHA1, "verified", -1);
  g_autofree char *json = g_strdup_printf (
    "{\"schema_version\":1,\"entries\":{\"local.jar\":{\"size\":1.5,\"project_id\":\"saved\","
    "\"hashes\":{\"sha1\":\"%s\"}},\"other.jar\":{\"size\":12}}}", hash);
  g_assert_true (g_file_set_contents (index, json, -1, NULL));
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) entries =
    nuvashalauncher_content_index_load_sync (root, NUVASHALAUNCHER_CONTENT_MOD, &error);
  g_assert_no_error (error);
  g_assert_cmpuint (entries->len, ==, 2);
  for (guint i = 0; i < entries->len; i++)
    {
      NuvashaLauncherContentIndexEntry *entry = g_ptr_array_index (entries, i);
      if (g_str_equal (entry->filename, "local.jar"))
        {
          g_assert_cmpuint (entry->size, ==, 8);
          g_assert_cmpstr (entry->project_id, ==, "saved");
        }
      else
        g_assert_cmpuint (entry->size, ==, 12);
    }
  test_remove_tree (root);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/content-index/legacy-timestamp", test_legacy_timestamp_verifies_hash);
  g_test_add_func ("/content-index/concurrent-updates",
                   test_concurrent_updates_are_serialized);
  g_test_add_func ("/content-index/fractional-counts", test_fractional_counts);
  g_test_add_func ("/content-index/invalid-entry",
                   test_invalid_entry_fails_without_partial_results);
  g_test_add_func ("/content-index/murmur2-and-empty-provider",
                   test_murmur2_and_empty_provider_persistence);
  g_test_add_func ("/content-index/full-field-roundtrip-and-sorting",
                   test_full_field_roundtrip_and_sorting);
  return g_test_run ();
}
