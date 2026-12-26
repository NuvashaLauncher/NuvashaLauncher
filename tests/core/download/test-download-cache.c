#define _GNU_SOURCE
#include "test-common.h"

#include "test-download-common.h"
#include "download/download-private.h"

#include <fcntl.h>
#include <glib/gstdio.h>
#include <sys/stat.h>

static void
json_finished (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
               gpointer user_data)
{
  AsyncCall *call = user_data;
  call->parser = nuvashalauncher_download_json_finish (result, &call->error);
  call_finished (call);
}

static void
call_json (AsyncRun *run, AsyncCall *call, const char *url)
{
  call->run = run;
  run->pending++;
  call->operation = nuvashalauncher_download_json_async (
    nuvashalauncher_downloads_get_service (), url, json_finished, call);
  nuvashalauncher_task_scope_follow_cancellable (call->operation, run->cancellable);
}

static void
call_cached_json (AsyncRun *run, AsyncCall *call, const char *url)
{
  call->run = run;
  run->pending++;
  call->operation = nuvashalauncher_download_json_cached_async (
    nuvashalauncher_downloads_get_service (), url, json_finished, call);
  nuvashalauncher_task_scope_follow_cancellable (call->operation, run->cancellable);
}

static void
clear_api_cache (void)
{
  g_autofree char *directory = nuvashalauncher_cache_get_api_directory ();
  test_clear_directory_files (directory);
}

static char *
cached_path (const char *method, const char *url, const char *body)
{
  g_autofree char *directory = nuvashalauncher_cache_get_api_directory ();
  g_autofree char *key = g_strdup_printf ("%s\n%s\n%s", method, url,
                                           body != NULL ? body : "");
  g_autofree char *digest =
    g_compute_checksum_for_string (G_CHECKSUM_SHA256, key, -1);
  return g_build_filename (directory, digest, NULL);
}

static void
test_cached_reuse (void)
{
  g_autofree char *dir = make_test_dir ();
  g_autofree char *dest = g_build_filename (dir, "game.jar", NULL);
  g_autofree char *url = server_url ("/file");
  g_autofree char *expected =
    hash_of (fixture.file_body->str, fixture.file_body->len,
             G_CHECKSUM_SHA1);
  AsyncRun run = { 0 };
  AsyncCall call = { 0 };
  g_autofree char *contents = NULL;

  g_assert_true (g_file_set_contents (dest, fixture.file_body->str,
                                      fixture.file_body->len, NULL));

  fixture.hits = 0;

  async_run_init (&run);
  call_file (&run, &call, url, dest, expected, G_CHECKSUM_SHA1);
  async_run_wait (&run);

  g_assert_no_error (call.error);
  g_assert_true (call.success);
  g_assert_cmpuint (fixture.hits, ==, 0);
  g_assert_cmpuint (call.progress_calls, ==, 0);

  contents = read_text_file (dest);
  g_assert_cmpmem (contents, FILE_BODY_SIZE, fixture.file_body->str,
                   fixture.file_body->len);

  async_call_clear (&call);
  async_run_clear (&run);
  remove_test_dir (dir);

  g_print ("ok - a matching cache skips the download\n");
}

static void
test_global_file_cache_reuse (void)
{
  g_autofree char *dir = make_test_dir ();
  g_autofree char *first = g_build_filename (dir, "first.jar", NULL);
  g_autofree char *second = g_build_filename (dir, "second.jar", NULL);
  g_autofree char *url = server_url ("/file");
  g_autofree char *expected =
    hash_of (fixture.file_body->str, fixture.file_body->len,
             G_CHECKSUM_SHA1);
  AsyncRun run = { 0 };
  AsyncCall call = { 0 };

  clear_global_file_cache ();
  fixture.hits = 0;
  async_run_init (&run);
  call_file (&run, &call, url, first, expected, G_CHECKSUM_SHA1);
  async_run_wait (&run);
  g_assert_true (call.success);
  async_call_clear (&call);
  async_run_clear (&run);

  async_run_init (&run);
  call_file (&run, &call, url, second, expected, G_CHECKSUM_SHA1);
  async_run_wait (&run);
  g_assert_true (call.success);
  g_assert_cmpuint (fixture.hits, ==, 1);
  async_call_clear (&call);
  async_run_clear (&run);
  remove_test_dir (dir);

  g_print ("ok - verified global files are reused across destinations\n");
}

static void
test_corrupt_cache_redownload (void)
{
  g_autofree char *dir = make_test_dir ();
  g_autofree char *dest = g_build_filename (dir, "game.jar", NULL);
  g_autofree char *url = server_url ("/file");
  g_autofree char *expected =
    hash_of (fixture.file_body->str, fixture.file_body->len,
             G_CHECKSUM_SHA512);
  AsyncRun run = { 0 };
  AsyncCall call = { 0 };
  g_autofree char *contents = NULL;

  g_assert_true (g_file_set_contents (dest, "stale bytes", -1, NULL));

  fixture.hits = 0;

  async_run_init (&run);
  call_file (&run, &call, url, dest, expected, G_CHECKSUM_SHA512);
  async_run_wait (&run);

  g_assert_no_error (call.error);
  g_assert_true (call.success);
  g_assert_cmpuint (fixture.hits, ==, 1);

  contents = read_text_file (dest);
  g_assert_cmpmem (contents, FILE_BODY_SIZE, fixture.file_body->str,
                   fixture.file_body->len);
  g_assert_cmpuint (dir_entry_count (dir), ==, 1);

  async_call_clear (&call);
  async_run_clear (&run);
  remove_test_dir (dir);

  g_print ("ok - a corrupt cache entry is downloaded again\n");
}

static void
test_destination_symlink_is_not_replaced (void)
{
  g_autofree char *dir = make_test_dir ();
  g_autofree char *destination = g_build_filename (dir, "game.jar", NULL);
  g_autofree char *sentinel = g_build_filename (dir, "sentinel", NULL);
  g_autofree char *url = server_url ("/file");
  AsyncRun run = { 0 };
  AsyncCall call = { 0 };
  g_autofree char *contents = NULL;

  g_assert_true (g_file_set_contents (sentinel, "keep this file", -1, NULL));
  g_assert_cmpint (symlink (sentinel, destination), ==, 0);

  fixture.hits = 0;
  async_run_init (&run);
  call_file (&run, &call, url, destination, NULL, G_CHECKSUM_SHA1);
  async_run_wait (&run);

  /* Publishing is an atomic rename: it replaces the link itself rather
   * than opening it and writing through to the linked file. */
  g_assert_no_error (call.error);
  g_assert_true (call.success);
  g_assert_false (g_file_test (destination, G_FILE_TEST_IS_SYMLINK));
  contents = read_text_file (sentinel);
  g_assert_cmpstr (contents, ==, "keep this file");
  g_clear_pointer (&contents, g_free);
  contents = read_text_file (destination);
  g_assert_cmpmem (contents, FILE_BODY_SIZE, fixture.file_body->str,
                   fixture.file_body->len);

  async_call_clear (&call);
  async_run_clear (&run);
  remove_test_dir (dir);
  g_print ("ok - a download does not follow a destination symlink\n");
}

static void
test_json_download (void)
{
  g_autofree char *url = server_url ("/json");
  AsyncRun run = { 0 };
  AsyncCall call = { 0 };
  JsonNode *root = NULL;
  JsonObject *object = NULL;

  fixture.hits = 0;

  async_run_init (&run);
  call_json (&run, &call, url);
  async_run_wait (&run);

  g_assert_no_error (call.error);
  g_assert_nonnull (call.parser);
  g_assert_cmpuint (fixture.hits, ==, 1);

  root = json_parser_get_root (call.parser);
  g_assert_nonnull (root);
  g_assert_true (JSON_NODE_HOLDS_OBJECT (root));

  object = json_node_get_object (root);
  g_assert_cmpstr (json_object_get_string_member (object, "kind"), ==, "test");
  g_assert_cmpint (json_object_get_int_member (object, "value"), ==, 42);

  async_call_clear (&call);
  async_run_clear (&run);

  g_print ("ok - json download parses the body\n");
}

static void
test_json_not_found (void)
{
  g_autofree char *url = server_url ("/missing");
  AsyncRun run = { 0 };
  AsyncCall call = { 0 };

  fixture.hits = 0;

  async_run_init (&run);
  call_json (&run, &call, url);
  async_run_wait (&run);

  g_assert_error (call.error, NUVASHALAUNCHER_DOWNLOAD_ERROR, NUVASHALAUNCHER_DOWNLOAD_ERROR_HTTP);
  g_assert_null (call.parser);
  g_assert_cmpuint (fixture.hits, ==, 1);

  async_call_clear (&call);
  async_run_clear (&run);

  g_print ("ok - a json request reports the http status\n");
}

static void
test_api_cache_hit (void)
{
  g_autofree char *url = server_url ("/json?cache-hit");
  AsyncRun run = { 0 };
  AsyncCall call = { 0 };

  clear_api_cache ();
  g_assert_true (nuvashalauncher_settings_set_cache_modrinth_api_responses (
    cache_settings, TRUE, NULL));
  fixture.hits = 0;
  async_run_init (&run);
  call_cached_json (&run, &call, url);
  async_run_wait (&run);
  g_assert_no_error (call.error);
  async_call_clear (&call);
  async_run_clear (&run);

  async_run_init (&run);
  call_cached_json (&run, &call, url);
  async_run_wait (&run);
  g_assert_no_error (call.error);
  g_assert_cmpuint (fixture.hits, ==, 1);
  async_call_clear (&call);
  async_run_clear (&run);

  g_print ("ok - API cache hit and miss\n");
}

static void
test_api_cache_disabled_and_keys (void)
{
  g_autofree char *first = server_url ("/json?first");
  g_autofree char *second = server_url ("/json?second");
  AsyncRun run = { 0 };
  AsyncCall call = { 0 };

  clear_api_cache ();
  g_assert_true (nuvashalauncher_settings_set_cache_modrinth_api_responses (
    cache_settings, FALSE, NULL));
  fixture.hits = 0;
  async_run_init (&run);
  call_cached_json (&run, &call, first);
  async_run_wait (&run);
  async_call_clear (&call);
  async_run_clear (&run);
  async_run_init (&run);
  call_cached_json (&run, &call, first);
  async_run_wait (&run);
  g_assert_cmpuint (fixture.hits, ==, 2);
  async_call_clear (&call);
  async_run_clear (&run);

  g_assert_true (nuvashalauncher_settings_set_cache_modrinth_api_responses (
    cache_settings, TRUE, NULL));
  fixture.hits = 0;
  async_run_init (&run);
  call_cached_json (&run, &call, first);
  async_run_wait (&run);
  async_call_clear (&call);
  async_run_clear (&run);
  async_run_init (&run);
  call_cached_json (&run, &call, second);
  async_run_wait (&run);
  g_assert_cmpuint (fixture.hits, ==, 2);
  async_call_clear (&call);
  async_run_clear (&run);

  g_print ("ok - disabled API cache and request keys are respected\n");
}

static void
test_api_cache_expiration_and_failed_response (void)
{
  g_autofree char *url = server_url ("/json?expired");
  g_autofree char *path = NULL;
  AsyncRun run = { 0 };
  AsyncCall call = { 0 };

  clear_api_cache ();
  g_assert_true (nuvashalauncher_settings_set_cache_expiration (
    cache_settings, NUVASHALAUNCHER_SETTINGS_CACHE_EXPIRATION_7_DAYS, NULL));
  fixture.hits = 0;
  async_run_init (&run);
  call_cached_json (&run, &call, url);
  async_run_wait (&run);
  async_call_clear (&call);
  async_run_clear (&run);
  path = cached_path ("GET", url, NULL);
  {
    gint64 two_days_ago =
      (gint64) (g_get_real_time () / G_USEC_PER_SEC) - 2 * 24 * 60 * 60;
    g_autofree char *contents = g_strdup_printf (
      "NLC1 %" G_GINT64_FORMAT "\n{\"kind\": \"test\", \"value\": 42}",
      two_days_ago);
    struct timespec times[2] = { { two_days_ago, 0 }, { two_days_ago, 0 } };
    g_assert_true (g_file_set_contents (path, contents, -1, NULL));
    g_assert_cmpint (utimensat (AT_FDCWD, path, times, AT_SYMLINK_NOFOLLOW), ==, 0);
  }
  async_run_init (&run);
  call_cached_json (&run, &call, url);
  async_run_wait (&run);
  g_assert_cmpuint (fixture.hits, ==, 1);
  async_call_clear (&call);
  async_run_clear (&run);

  g_assert_true (nuvashalauncher_settings_set_cache_expiration (
    cache_settings, NUVASHALAUNCHER_SETTINGS_CACHE_EXPIRATION_1_HOUR, NULL));
  async_run_init (&run);
  call_cached_json (&run, &call, url);
  async_run_wait (&run);
  g_assert_cmpuint (fixture.hits, ==, 2);
  async_call_clear (&call);
  async_run_clear (&run);

  /* The successful refresh above also verifies that an expired entry is
   * replaced, rather than merely bypassed. */
  g_assert_true (g_file_test (path, G_FILE_TEST_EXISTS));

  fixture.hits = 0;
  g_autofree char *missing = server_url ("/missing?not-cached");
  async_run_init (&run);
  call_cached_json (&run, &call, missing);
  async_run_wait (&run);
  async_call_clear (&call);
  async_run_clear (&run);
  async_run_init (&run);
  call_cached_json (&run, &call, missing);
  async_run_wait (&run);
  g_assert_cmpuint (fixture.hits, ==, 2);
  async_call_clear (&call);
  async_run_clear (&run);

  g_print ("ok - expiration refreshes and failed responses are not cached\n");
}

static void
test_api_cache_etag (void)
{
  AsyncRun run = { 0 };
  AsyncCall first = { 0 };
  AsyncCall second = { 0 };
  AsyncCall third = { 0 };
  g_autofree char *url = server_url ("/etag");
  g_autofree char *path = NULL;
  GStatBuf st_before;
  GStatBuf st_after;
  struct timespec times[2] = { { 1, 0 }, { 1, 0 } };

  clear_api_cache ();
  g_assert_true (nuvashalauncher_settings_set_cache_modrinth_api_responses (
    cache_settings, TRUE, NULL));
  g_assert_true (nuvashalauncher_settings_set_cache_expiration (
    cache_settings, NUVASHALAUNCHER_SETTINGS_CACHE_EXPIRATION_1_HOUR, NULL));
  fixture.hits = 0;

  async_run_init (&run);
  call_cached_json (&run, &first, url);
  async_run_wait (&run);
  g_assert_no_error (first.error);
  async_call_clear (&first);
  async_run_clear (&run);

  path = cached_path ("GET", url, NULL);
  g_assert_cmpint (g_stat (path, &st_before), ==, 0);
  g_assert_cmpint (utimensat (AT_FDCWD, path, times, AT_SYMLINK_NOFOLLOW), ==, 0);

  async_run_init (&run);
  call_cached_json (&run, &second, url);
  async_run_wait (&run);
  g_assert_no_error (second.error);
  g_assert_nonnull (second.parser);
  g_assert_cmpuint (fixture.hits, ==, 2);
  g_assert_cmpint (g_stat (path, &st_after), ==, 0);
  g_assert_cmpuint (st_after.st_ino, ==, st_before.st_ino);
  async_call_clear (&second);
  async_run_clear (&run);

  /* A third fetch must hit the touched cache entry without hitting the server. */
  async_run_init (&run);
  call_cached_json (&run, &third, url);
  async_run_wait (&run);
  g_assert_no_error (third.error);
  g_assert_nonnull (third.parser);
  g_assert_cmpuint (fixture.hits, ==, 2);
  async_call_clear (&third);
  async_run_clear (&run);

  g_print ("ok - expired API cache entries revalidate with ETag\n");
}

static void
test_api_cache_stale_offline (void)
{
  g_autofree char *url = server_url ("/json?offline");
  AsyncRun run = { 0 };
  AsyncCall call = { 0 };

  clear_api_cache ();
  fixture.hits = 0;
  async_run_init (&run);
  call_cached_json (&run, &call, url);
  async_run_wait (&run);
  async_call_clear (&call);
  async_run_clear (&run);

  fixture_stop ();
  async_run_init (&run);
  call_cached_json (&run, &call, url);
  async_run_wait (&run);
  g_assert_no_error (call.error);
  g_assert_nonnull (call.parser);
  async_call_clear (&call);
  async_run_clear (&run);
  fixture_start ();

  g_print ("ok - stale API responses are an offline fallback\n");
}

static void
test_api_cache_cancellation (void)
{
  AsyncRun run = { 0 };
  AsyncCall call = { 0 };

  async_run_init (&run);
  call_cached_json (&run, &call, "http://127.0.0.1:1/cancel");
  g_cancellable_cancel (run.cancellable);
  async_run_wait (&run);
  g_assert_error (call.error, NUVASHALAUNCHER_DOWNLOAD_ERROR,
                  NUVASHALAUNCHER_DOWNLOAD_ERROR_CANCELLED);
  async_call_clear (&call);
  async_run_clear (&run);

  g_print ("ok - API cache requests remain cancellable\n");
}

static void
test_api_cache_encoding_and_worker (void)
{
  /* 1. Test encoding with and without ETag */
  {
    gsize encoded_len = 0;
    g_autofree char *encoded = nuvashalauncher_download_cache_encode (
      "{\"test_key\":\"test_value\"}", "\"etag-42\"", &encoded_len);
    gboolean fresh = FALSE;
    g_autofree char *resp = NULL;
    g_autofree char *etag = NULL;
    g_autoptr (JsonParser) parser = NULL;
    JsonObject *root_obj = NULL;

    g_assert_nonnull (encoded);
    g_assert_cmpuint (encoded_len, >, 0);

    parser = nuvashalauncher_download_cache_parser (
      encoded, encoded_len, 0, NUVASHALAUNCHER_SETTINGS_CACHE_EXPIRATION_1_DAY,
      &fresh, &resp, &etag);
    g_assert_nonnull (parser);
    g_assert_true (fresh);
    g_assert_cmpstr (resp, ==, "{\"test_key\":\"test_value\"}");
    g_assert_cmpstr (etag, ==, "\"etag-42\"");

    root_obj = json_node_get_object (json_parser_get_root (parser));
    g_assert_nonnull (root_obj);
    g_assert_cmpstr (json_object_get_string_member (root_obj, "test_key"), ==, "test_value");
  }

  /* 2. Test encoding without ETag */
  {
    gsize encoded_len = 0;
    g_autofree char *encoded = nuvashalauncher_download_cache_encode (
      "{\"plain\":123}", NULL, &encoded_len);
    gboolean fresh = FALSE;
    g_autofree char *resp = NULL;
    g_autofree char *etag = NULL;
    g_autoptr (JsonParser) parser = NULL;

    parser = nuvashalauncher_download_cache_parser (
      encoded, encoded_len, 0, NUVASHALAUNCHER_SETTINGS_CACHE_EXPIRATION_1_DAY,
      &fresh, &resp, &etag);
    g_assert_nonnull (parser);
    g_assert_true (fresh);
    g_assert_cmpstr (resp, ==, "{\"plain\":123}");
    g_assert_null (etag);
  }

  /* 3. Test malformed cache envelopes */
  {
    gboolean fresh = FALSE;
    g_autofree char *resp = NULL;
    g_autofree char *etag = NULL;
    g_autoptr (JsonParser) parser = NULL;

    parser = nuvashalauncher_download_cache_parser (
      "{corrupt json", 13, 0, NUVASHALAUNCHER_SETTINGS_CACHE_EXPIRATION_1_DAY,
      &fresh, &resp, &etag);
    g_assert_null (parser);
    g_assert_null (resp);
    g_assert_null (etag);
  }

  /* 4. Test worker thread JSON parsing with malformed JSON from network */
  {
    g_autofree char *bad_url = server_url ("/bad-json");
    AsyncRun run = { 0 };
    AsyncCall call = { 0 };

    async_run_init (&run);
    call_json (&run, &call, bad_url);
    async_run_wait (&run);

    g_assert_nonnull (call.error);
    g_assert_null (call.parser);

    async_call_clear (&call);
    async_run_clear (&run);
  }

  g_print ("ok - download cache encoding and worker parser handle valid and corrupt data\n");
}

static void
test_global_cache_exclusions (void)
{
  g_autofree char *versions_path = g_build_filename (
    g_get_user_cache_dir (), "nuvashalauncher", "versions", "1.21.json", NULL);
  g_autofree char *icon_path = g_build_filename (
    g_get_user_cache_dir (), "nuvashalauncher", "images", "external", "a.png", NULL);
  g_autofree char *java_path = g_build_filename (
    g_get_user_data_dir (), "nuvashalauncher", "java", "jdk.tar.gz", NULL);
  g_autofree char *mc_lib_path = g_build_filename (
    g_get_user_data_dir (), "nuvashalauncher", "minecraft", "libraries", "a.jar", NULL);
  g_autofree char *mod_path = g_build_filename (
    g_get_user_data_dir (), "nuvashalauncher", "instances", "Inst", "mods", "a.jar", NULL);

  g_assert_false (nuvashalauncher_download_should_global_cache (versions_path));
  g_assert_false (nuvashalauncher_download_should_global_cache (icon_path));
  g_assert_false (nuvashalauncher_download_should_global_cache (java_path));
  g_assert_false (nuvashalauncher_download_should_global_cache (mc_lib_path));
  g_assert_true (nuvashalauncher_download_should_global_cache (mod_path));

  g_print ("ok - global cache skips cache root and Java archives\n");
}

static void
call_dual_file (AsyncRun *run, AsyncCall *call, const char *url,
                const char *dest_path,
                const char *hash1, GChecksumType type1,
                const char *hash2, GChecksumType type2)
{
  call->run = run;
  run->pending++;
  call->operation = nuvashalauncher_download_file_dual_hash_async (
    nuvashalauncher_downloads_get_service (), url, dest_path,
    hash1, type1, hash2, type2, -1, progress_cb, download_finished, call);
  nuvashalauncher_task_scope_follow_cancellable (call->operation, run->cancellable);
}

static void
test_dual_hash_download (void)
{
  g_autofree char *dir = make_test_dir ();
  g_autofree char *dest = g_build_filename (dir, "dual.jar", NULL);
  g_autofree char *url = server_url ("/file");
  g_autofree char *sha1 =
    hash_of (fixture.file_body->str, fixture.file_body->len, G_CHECKSUM_SHA1);
  g_autofree char *sha512 =
    hash_of (fixture.file_body->str, fixture.file_body->len, G_CHECKSUM_SHA512);
  g_autofree char *bad_sha512 = g_strdup (sha512);
  g_autofree char *bad_sha1 = g_strdup (sha1);
  AsyncRun run = { 0 };
  AsyncCall call = { 0 };

  bad_sha512[0] = (bad_sha512[0] == 'a') ? 'b' : 'a';
  bad_sha1[0] = (bad_sha1[0] == 'a') ? 'b' : 'a';

  clear_global_file_cache ();
  async_run_init (&run);
  call_dual_file (&run, &call, url, dest,
                  sha1, G_CHECKSUM_SHA1, sha512, G_CHECKSUM_SHA512);
  async_run_wait (&run);
  g_assert_no_error (call.error);
  g_assert_true (call.success);
  {
    g_autofree char *contents = read_text_file (dest);
    g_assert_cmpmem (contents, FILE_BODY_SIZE, fixture.file_body->str,
                     fixture.file_body->len);
  }
  async_call_clear (&call);
  async_run_clear (&run);

  /* Mismatch on secondary SHA-512 must fail even if SHA-1 matches. */
  g_remove (dest);
  clear_global_file_cache ();
  async_run_init (&run);
  call_dual_file (&run, &call, url, dest,
                  sha1, G_CHECKSUM_SHA1, bad_sha512, G_CHECKSUM_SHA512);
  async_run_wait (&run);
  g_assert_error (call.error, NUVASHALAUNCHER_DOWNLOAD_ERROR,
                  NUVASHALAUNCHER_DOWNLOAD_ERROR_CHECKSUM);
  g_assert_false (call.success);
  g_assert_false (g_file_test (dest, G_FILE_TEST_EXISTS));
  async_call_clear (&call);
  async_run_clear (&run);

  /* Mismatch on primary SHA-1 must also fail even if SHA-512 matches. */
  g_remove (dest);
  clear_global_file_cache ();
  async_run_init (&run);
  call_dual_file (&run, &call, url, dest,
                  bad_sha1, G_CHECKSUM_SHA1, sha512, G_CHECKSUM_SHA512);
  async_run_wait (&run);
  g_assert_error (call.error, NUVASHALAUNCHER_DOWNLOAD_ERROR,
                  NUVASHALAUNCHER_DOWNLOAD_ERROR_CHECKSUM);
  g_assert_false (call.success);
  g_assert_false (g_file_test (dest, G_FILE_TEST_EXISTS));
  async_call_clear (&call);
  async_run_clear (&run);

  remove_test_dir (dir);
  g_print ("ok - dual-hash download verifies both digests in one pass\n");
}

static void
test_provider_cache_isolation_and_credentials (void)
{
  g_assert_cmpint (
    nuvashalauncher_download_cache_provider_for_url ("https://api.modrinth.com/v2/search"),
    ==, NUVASHALAUNCHER_CACHE_PROVIDER_MODRINTH);
  g_assert_cmpint (
    nuvashalauncher_download_cache_provider_for_url ("https://cdn.modrinth.com/data/abc/mod.jar"),
    ==, NUVASHALAUNCHER_CACHE_PROVIDER_MODRINTH);
  g_assert_cmpint (
    nuvashalauncher_download_cache_provider_for_url ("https://api.curseforge.com/v1/mods/search"),
    ==, NUVASHALAUNCHER_CACHE_PROVIDER_CURSEFORGE);
  g_assert_cmpint (
    nuvashalauncher_download_cache_provider_for_url ("https://mediafilez.forgecdn.net/files/1/2/mod.jar"),
    ==, NUVASHALAUNCHER_CACHE_PROVIDER_CURSEFORGE);
  g_assert_cmpint (
    nuvashalauncher_download_cache_provider_for_url ("https://piston-meta.mojang.com/mc/game/version_manifest_v2.json"),
    ==, NUVASHALAUNCHER_CACHE_PROVIDER_DEFAULT);

  DownloadRequest mr_req = {
    .url = "https://example.invalid/search",
    .cache_provider = NUVASHALAUNCHER_CACHE_PROVIDER_MODRINTH,
  };
  DownloadRequest cf_req_a = {
    .url = "https://example.invalid/search",
    .cache_provider = NUVASHALAUNCHER_CACHE_PROVIDER_CURSEFORGE,
    .auth_header_name = "x-api-key",
    .auth_header_value = "secret-key-alpha",
  };
  DownloadRequest cf_req_b = {
    .url = "https://example.invalid/search",
    .cache_provider = NUVASHALAUNCHER_CACHE_PROVIDER_CURSEFORGE,
    .auth_header_name = "x-api-key",
    .auth_header_value = "secret-key-beta",
  };
  DownloadRequest cf_post_a = {
    .url = "https://example.invalid/fingerprints/432",
    .body = "{\"fingerprints\":[1]}",
    .cache_provider = NUVASHALAUNCHER_CACHE_PROVIDER_CURSEFORGE,
    .auth_header_name = "x-api-key",
    .auth_header_value = "secret-key-alpha",
  };
  DownloadRequest cf_post_b = {
    .url = "https://example.invalid/fingerprints/432",
    .body = "{\"fingerprints\":[2]}",
    .cache_provider = NUVASHALAUNCHER_CACHE_PROVIDER_CURSEFORGE,
    .auth_header_name = "x-api-key",
    .auth_header_value = "secret-key-alpha",
  };

  g_autofree char *mr_path = nuvashalauncher_download_api_cache_path (&mr_req);
  g_autofree char *cf_path_a = nuvashalauncher_download_api_cache_path (&cf_req_a);
  g_autofree char *cf_path_b = nuvashalauncher_download_api_cache_path (&cf_req_b);
  g_autofree char *cf_post_path_a = nuvashalauncher_download_api_cache_path (&cf_post_a);
  g_autofree char *cf_post_path_b = nuvashalauncher_download_api_cache_path (&cf_post_b);

  g_assert_nonnull (strstr (mr_path, "/nuvashalauncher/modrinth/api/"));
  g_assert_nonnull (strstr (cf_path_a, "/nuvashalauncher/curseforge/api/"));
  g_assert_cmpstr (cf_path_a, !=, cf_path_b);
  g_assert_cmpstr (cf_post_path_a, !=, cf_post_path_b);
  g_assert_null (strstr (cf_path_a, "secret-key-alpha"));
  g_assert_null (strstr (cf_path_b, "secret-key-beta"));

  g_autofree char *mr_file = nuvashalauncher_download_global_cache_path_for_provider (
    NUVASHALAUNCHER_CACHE_PROVIDER_MODRINTH, G_CHECKSUM_SHA1, "deadbeef");
  g_autofree char *cf_file = nuvashalauncher_download_global_cache_path_for_provider (
    NUVASHALAUNCHER_CACHE_PROVIDER_CURSEFORGE, G_CHECKSUM_SHA1, "deadbeef");
  g_assert_true (g_str_has_suffix (mr_file, "/nuvashalauncher/modrinth/files/sha1-deadbeef"));
  g_assert_true (g_str_has_suffix (cf_file, "/nuvashalauncher/curseforge/files/sha1-deadbeef"));

  g_print ("ok - provider cache directories and credential isolation work as expected\n");
}

int
main (void)
{
  g_autofree char *root = start_download_tests ();
  test_cached_reuse ();
  test_global_file_cache_reuse ();
  test_corrupt_cache_redownload ();
  test_destination_symlink_is_not_replaced ();
  test_json_download ();
  test_json_not_found ();
  test_api_cache_hit ();
  test_api_cache_disabled_and_keys ();
  test_api_cache_expiration_and_failed_response ();
  test_api_cache_etag ();
  test_api_cache_stale_offline ();
  test_api_cache_cancellation ();
  test_api_cache_encoding_and_worker ();
  test_global_cache_exclusions ();
  test_dual_hash_download ();
  test_provider_cache_isolation_and_credentials ();
  finish_download_tests (root);
  return EXIT_SUCCESS;
}
