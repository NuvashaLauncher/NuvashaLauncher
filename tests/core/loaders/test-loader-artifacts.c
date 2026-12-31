#define _GNU_SOURCE

#include "loaders/loaders-private.h"
#include "util/fs.h"

#include <glib/gstdio.h>
#include <sys/stat.h>
#include <unistd.h>
#include <string.h>

static char *
tmp_dir (void)
{
  g_autoptr (GError) error = NULL;
  char *path = g_dir_make_tmp ("nuvashalauncher-artifacts-XXXXXX", &error);
  g_assert_no_error (error);
  g_assert_nonnull (path);
  return path;
}

static InstallRequest
request_for (char *root, GPtrArray *pending)
{
  InstallRequest request = { 0 };
  request.loader = NUVASHALAUNCHER_LOADER_FORGE;
  request.root = root;
  request.libraries_dir = g_build_filename (root, "libraries", NULL);
  request.pending = pending;
  return request;
}

static void
test_artifact_queueing (void)
{
  g_autofree char *root = tmp_dir ();
  g_autofree char *existing = g_build_filename (
    root, "libraries", "net", "minecraftforge", "forge", "47.2.0",
    "forge-47.2.0.jar", NULL);
  g_autofree char *target = g_build_filename (root, "target.jar", NULL);
  g_autoptr (GPtrArray) pending = g_ptr_array_new_with_free_func (install_file_free);
  InstallRequest request = request_for (root, pending);

  g_autofree char *existing_dir = g_path_get_dirname (existing);
  g_assert_cmpint (g_mkdir_with_parents (existing_dir, 0700), ==, 0);
  g_assert_true (g_file_set_contents (existing, "cached", -1, NULL));

  queue_artifact (&request, "net.minecraftforge:forge:47.2.0", FALSE);
  g_assert_cmpuint (pending->len, ==, 0);

  g_assert_cmpint (g_remove (existing), ==, 0);
  g_assert_cmpint (symlink (target, existing), ==, 0);
  {
    GStatBuf info;
    g_assert_cmpint (g_lstat (existing, &info), ==, 0);
    g_assert_true (S_ISLNK (info.st_mode));
  }
  queue_artifact (&request, "net.minecraftforge:forge:47.2.0", TRUE);
  g_assert_cmpuint (pending->len, ==, 1);
  {
    InstallFile *file = g_ptr_array_index (pending, 0);
    g_assert_cmpint (file->kind, ==, FILE_FETCH);
    g_assert_true (file->optional);
    g_assert_nonnull (strstr (file->url,
                             "/net/minecraftforge/forge/47.2.0/forge-47.2.0.jar"));
    g_assert_cmpstr (file->path, ==, existing);
  }

  /* An argument can name the tool before its mandatory classpath entry. */
  queue_artifact (&request, "net.minecraftforge:forge:47.2.0", FALSE);
  g_assert_cmpuint (pending->len, ==, 1);
  InstallFile *required = g_ptr_array_index (pending, 0);
  g_assert_false (required->optional);

  queue_artifact (&request, "../../escape", FALSE);
  g_assert_cmpuint (pending->len, ==, 1);

  g_free (request.libraries_dir);
  nuvashalauncher_fs_remove_tree (root);
  g_print ("ok - cached artifacts are reused, symlinks are refetched, and unsafe coordinates are rejected\n");
}

static void
test_unpacked_queueing (void)
{
  g_autofree char *root = tmp_dir ();
  g_autofree char *existing = g_build_filename (root, "config", "a.cfg", NULL);
  g_autoptr (GPtrArray) pending = g_ptr_array_new_with_free_func (install_file_free);
  InstallRequest request = request_for (root, pending);

  queue_unpacked (&request, "/config/a.cfg");
  g_assert_cmpuint (pending->len, ==, 1);
  {
    InstallFile *file = g_ptr_array_index (pending, 0);
    g_assert_cmpint (file->kind, ==, FILE_UNPACK);
    g_assert_cmpstr (file->entry, ==, "config/a.cfg");
    g_assert_cmpstr (file->path, ==, existing);
    g_assert_false (file->optional);
  }

  queue_unpacked (&request, "../outside");
  queue_unpacked (&request, "");
  g_assert_cmpuint (pending->len, ==, 1);

  g_autofree char *existing_dir = g_path_get_dirname (existing);
  g_assert_cmpint (g_mkdir_with_parents (existing_dir, 0700), ==, 0);
  g_assert_true (g_file_set_contents (existing, "already here", -1, NULL));
  queue_unpacked (&request, "/config/a.cfg");
  g_assert_cmpuint (pending->len, ==, 1);

  g_free (request.libraries_dir);
  nuvashalauncher_fs_remove_tree (root);
  g_print ("ok - unpacked entries normalize leading slashes and preserve existing files\n");
}

static void
test_artifact_path (void)
{
  g_autofree char *root = tmp_dir ();
  g_autoptr (GPtrArray) pending = g_ptr_array_new_with_free_func (install_file_free);
  InstallRequest request = request_for (root, pending);

  g_autofree char *valid = artifact_path (&request, "net.minecraftforge:forge:47.2.0");
  g_autofree char *expected = g_build_filename (
    root, "libraries", "net", "minecraftforge", "forge", "47.2.0",
    "forge-47.2.0.jar", NULL);
  g_assert_cmpstr (valid, ==, expected);

  g_assert_null (artifact_path (&request, NULL));
  g_assert_null (artifact_path (&request, ""));
  g_assert_null (artifact_path (&request, "not-a-coordinate"));
  g_assert_null (artifact_path (&request, "../../escape:artifact:1.0"));

  g_free (request.libraries_dir);
  nuvashalauncher_fs_remove_tree (root);
  g_print ("ok - artifact_path resolves valid coordinates and rejects invalid ones\n");
}

static void
test_artifact_queueing_profile_metadata (void)
{
  g_autofree char *root = tmp_dir ();
  g_autoptr (GPtrArray) pending = g_ptr_array_new_with_free_func (install_file_free);
  InstallRequest request = request_for (root, pending);
  g_autoptr (JsonParser) parser = json_parser_new ();
  g_autoptr (GError) error = NULL;

  const char *profile_json =
    "{"
    "  \"libraries\": ["
    "    \"not-an-object\","
    "    { \"no_name\": true },"
    "    { \"name\": 123 },"
    "    {"
    "      \"name\": \"com.example:custom:1.0\","
    "      \"downloads\": {"
    "        \"artifact\": {"
    "          \"url\": \"https://example.invalid/custom-1.0.jar\","
    "          \"sha1\": \"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\""
    "        }"
    "      }"
    "    },"
    "    {"
    "      \"name\": \"com.example:custom:1.0\","
    "      \"downloads\": {"
    "        \"artifact\": {"
    "          \"url\": \"https://example.invalid/duplicate-ignored.jar\","
    "          \"sha1\": \"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\""
    "        }"
    "      }"
    "    },"
    "    {"
    "      \"name\": \"com.example:bundled:2.0\","
    "      \"downloads\": {"
    "        \"artifact\": {"
    "          \"url\": \"\","
    "          \"sha1\": \"cccccccccccccccccccccccccccccccccccccccc\""
    "        }"
    "      }"
    "    },"
    "    {"
    "      \"name\": \"com.example:fallback:3.0\""
    "    },"
    "    {"
    "      \"name\": \"com.example:emptysha:4.0\","
    "      \"downloads\": {"
    "        \"artifact\": {"
    "          \"url\": \"https://example.invalid/emptysha-4.0.jar\","
    "          \"sha1\": \"\""
    "        }"
    "      }"
    "    }"
    "  ]"
    "}";

  g_assert_true (json_parser_load_from_data (parser, profile_json, -1, &error));
  g_assert_no_error (error);
  request.profile = parser;

  /* Existing file is NOT skipped when profile provides a non-empty SHA-1. */
  g_autofree char *custom_path = g_build_filename (
    root, "libraries", "com", "example", "custom", "1.0", "custom-1.0.jar", NULL);
  g_autofree char *custom_dir = g_path_get_dirname (custom_path);
  g_assert_cmpint (g_mkdir_with_parents (custom_dir, 0700), ==, 0);
  g_assert_true (g_file_set_contents (custom_path, "stale", -1, NULL));

  queue_artifact (&request, "com.example:custom:1.0", FALSE);
  /* Duplicate coordinate is deduplicated while already pending. */
  queue_artifact (&request, "com.example:custom:1.0", TRUE);
  g_assert_cmpuint (pending->len, ==, 1);
  {
    InstallFile *file = g_ptr_array_index (pending, 0);
    g_assert_cmpint (file->kind, ==, FILE_FETCH);
    g_assert_cmpstr (file->url, ==, "https://example.invalid/custom-1.0.jar");
    g_assert_cmpstr (file->sha1, ==, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
    g_assert_cmpstr (file->path, ==, custom_path);
    g_assert_false (file->optional);
  }

  /* Empty URL in profile metadata queues an unpack from maven/<relative>. */
  queue_artifact (&request, "com.example:bundled:2.0", TRUE);
  g_assert_cmpuint (pending->len, ==, 2);
  {
    InstallFile *file = g_ptr_array_index (pending, 1);
    g_assert_cmpint (file->kind, ==, FILE_UNPACK);
    g_assert_null (file->url);
    g_assert_cmpstr (file->entry, ==, "maven/com/example/bundled/2.0/bundled-2.0.jar");
    g_assert_cmpstr (file->sha1, ==, "cccccccccccccccccccccccccccccccccccccccc");
    g_assert_true (file->optional);
  }

  /* Profile entry without downloads falls back to loader Maven URL. */
  queue_artifact (&request, "com.example:fallback:3.0", FALSE);
  g_assert_cmpuint (pending->len, ==, 3);
  {
    InstallFile *file = g_ptr_array_index (pending, 2);
    g_assert_cmpint (file->kind, ==, FILE_FETCH);
    g_assert_nonnull (strstr (file->url, "/com/example/fallback/3.0/fallback-3.0.jar"));
    g_assert_null (file->sha1);
  }

  /* Empty SHA-1 in profile treats existing regular file as cached. */
  g_autofree char *emptysha_path = g_build_filename (
    root, "libraries", "com", "example", "emptysha", "4.0", "emptysha-4.0.jar", NULL);
  g_autofree char *emptysha_dir = g_path_get_dirname (emptysha_path);
  g_assert_cmpint (g_mkdir_with_parents (emptysha_dir, 0700), ==, 0);
  g_assert_true (g_file_set_contents (emptysha_path, "cached", -1, NULL));
  queue_artifact (&request, "com.example:emptysha:4.0", FALSE);
  g_assert_cmpuint (pending->len, ==, 3);

  g_clear_pointer (&request.profile_libraries, g_hash_table_unref);
  g_free (request.libraries_dir);
  nuvashalauncher_fs_remove_tree (root);
  g_print ("ok - profile metadata handles custom URLs, SHA-1, bundled unpack, fallback, and dedup\n");
}

static void
test_artifact_queueing_invalid_profile_and_unpacked_edges (void)
{
  g_autofree char *root = tmp_dir ();
  g_autoptr (GPtrArray) pending = g_ptr_array_new_with_free_func (install_file_free);
  InstallRequest request = request_for (root, pending);
  g_autoptr (JsonParser) parser = json_parser_new ();
  g_autoptr (GError) error = NULL;

  /* Non-array "libraries" falls back cleanly to loader Maven URL. */
  g_assert_true (json_parser_load_from_data (parser, "{ \"libraries\": {} }", -1, &error));
  g_assert_no_error (error);
  request.profile = parser;

  queue_artifact (&request, "com.example:plain:1.0", FALSE);
  queue_artifact (&request, "com.example:plain:1.0", FALSE);
  g_assert_cmpuint (pending->len, ==, 1);

  /* Unpacked edge cases: NULL, slashes-only, multiple leading slashes, symlink. */
  queue_unpacked (&request, NULL);
  queue_unpacked (&request, "///");
  g_assert_cmpuint (pending->len, ==, 1);

  queue_unpacked (&request, "///nested/dir/patch.bin");
  g_assert_cmpuint (pending->len, ==, 2);
  {
    InstallFile *file = g_ptr_array_index (pending, 1);
    g_autofree char *expected = g_build_filename (root, "nested", "dir", "patch.bin", NULL);
    g_assert_cmpint (file->kind, ==, FILE_UNPACK);
    g_assert_cmpstr (file->entry, ==, "nested/dir/patch.bin");
    g_assert_cmpstr (file->path, ==, expected);
  }

  g_autofree char *link_path = g_build_filename (root, "link.cfg", NULL);
  g_autofree char *link_target = g_build_filename (root, "real.cfg", NULL);
  g_assert_cmpint (symlink (link_target, link_path), ==, 0);
  queue_unpacked (&request, "/link.cfg");
  g_assert_cmpuint (pending->len, ==, 3);

  g_clear_pointer (&request.profile_libraries, g_hash_table_unref);
  g_free (request.libraries_dir);
  nuvashalauncher_fs_remove_tree (root);
  g_print ("ok - non-array profile libraries and unpacked edge cases behave safely\n");
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/loaders/artifact-queueing", test_artifact_queueing);
  g_test_add_func ("/loaders/unpacked-queueing", test_unpacked_queueing);
  g_test_add_func ("/loaders/artifact-path", test_artifact_path);
  g_test_add_func ("/loaders/artifact-queueing-profile-metadata",
                   test_artifact_queueing_profile_metadata);
  g_test_add_func ("/loaders/artifact-queueing-invalid-profile-and-unpacked-edges",
                   test_artifact_queueing_invalid_profile_and_unpacked_edges);
  return g_test_run ();
}
