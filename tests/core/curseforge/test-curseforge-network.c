/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "curseforge/curseforge.h"
#include "download/cache.h"
#include "util/fs.h"

#include <libsoup/soup.h>
#include <string.h>

typedef struct {
  GMainLoop *loop;
  gpointer result;
  GError *error;
} AsyncWait;

typedef struct {
  guint search_hits;
  const char *loader;
  const char *loaders;
  const char *categories;
  guint fingerprint_hits;
} MockServerStats;

static void
on_search_done (GObject *source G_GNUC_UNUSED, GAsyncResult *res, gpointer user_data)
{
  AsyncWait *w = user_data;
  w->result = nuvashalauncher_curseforge_search_finish (res, &w->error);
  g_main_loop_quit (w->loop);
}

static void
on_fingerprints_done (GObject *source G_GNUC_UNUSED, GAsyncResult *res, gpointer user_data)
{
  AsyncWait *w = user_data;
  w->result = nuvashalauncher_curseforge_fingerprints_finish (res, &w->error);
  g_main_loop_quit (w->loop);
}

static void
mock_cf_handler (SoupServer        *server G_GNUC_UNUSED,
                 SoupServerMessage *msg,
                 const char        *path,
                 GHashTable        *query,
                 gpointer           user_data)
{
  MockServerStats *stats = user_data;
  SoupMessageHeaders *req_headers = soup_server_message_get_request_headers (msg);
  const char *api_key = soup_message_headers_get_one (req_headers, "x-api-key");

  if (g_strcmp0 (api_key, "test-cf-key") != 0 &&
      g_strcmp0 (api_key, "test-cf-key-2") != 0)
    {
      soup_server_message_set_status (msg, 403, "Forbidden");
      return;
    }

  if (g_str_equal (path, "/v1/mods/search"))
    {
      if (stats != NULL)
        {
          stats->search_hits++;
          g_assert_cmpstr (g_hash_table_lookup (query, "modLoaderType"), ==, stats->loader);
          g_assert_cmpstr (g_hash_table_lookup (query, "modLoaderTypes"), ==, stats->loaders);
          g_assert_cmpstr (g_hash_table_lookup (query, "categoryIds"), ==, stats->categories);
        }
      const char *body =
        "{\"data\":[{\"id\":12345,\"slug\":\"sodium\",\"name\":\"Sodium\","
        "\"summary\":\"Rendering engine\",\"downloadCount\":9999}],"
        "\"pagination\":{\"index\":0,\"pageSize\":20,\"totalCount\":1}}";
      soup_server_message_set_status (msg, 200, "OK");
      soup_server_message_set_response (msg, "application/json", SOUP_MEMORY_COPY,
                                        body, strlen (body));
      return;
    }

  if (g_str_equal (path, "/v1/fingerprints/432"))
    {
      if (stats != NULL)
        stats->fingerprint_hits++;
      const char *body =
        "{\"data\":{\"exactMatches\":[{\"id\":12345,\"file\":{\"id\":67890,\"modId\":12345,"
        "\"displayName\":\"sodium-1.0\",\"fileName\":\"sodium.jar\","
        "\"fileFingerprint\":424242,\"releaseType\":1}}]}}";
      soup_server_message_set_status (msg, 200, "OK");
      soup_server_message_set_response (msg, "application/json", SOUP_MEMORY_COPY,
                                        body, strlen (body));
      return;
    }

  soup_server_message_set_status (msg, 404, "Not Found");
}

static guint
count_files_and_check_no_secret (const char *dir_path, const char *secret)
{
  GDir *dir = g_dir_open (dir_path, 0, NULL);
  if (dir == NULL)
    return 0;

  guint count = 0;
  const char *name = NULL;
  while ((name = g_dir_read_name (dir)) != NULL)
    {
      g_assert_null (strstr (name, secret));
      g_autofree char *full = g_build_filename (dir_path, name, NULL);
      g_autofree char *contents = NULL;
      if (g_file_get_contents (full, &contents, NULL, NULL))
        g_assert_null (strstr (contents, secret));
      count++;
    }
  g_dir_close (dir);
  return count;
}

static void
test_no_api_key_error (void)
{
  nuvashalauncher_curseforge_set_api_key (NULL);
  nuvashalauncher_curseforge_client_set_base_url (
    nuvashalauncher_curseforge_client_get_default (), "http://127.0.0.1:1/v1");

  AsyncWait w = { .loop = g_main_loop_new (NULL, FALSE) };
  NuvashaLauncherCurseforgeSearchQuery q = {
    .type = NUVASHALAUNCHER_CONTENT_MOD,
    .query = "jei",
    .minecraft_version = "1.20.1",
    .loader = "fabric",
    .page_size = 10,
  };
  NuvashaLauncherTaskScope *op =
    nuvashalauncher_curseforge_search_async (&q, on_search_done, &w);
  g_main_loop_run (w.loop);
  nuvashalauncher_task_scope_unref (op);
  g_main_loop_unref (w.loop);

  g_assert_null (w.result);
  g_assert_error (w.error, NUVASHALAUNCHER_CURSEFORGE_ERROR,
                  NUVASHALAUNCHER_CURSEFORGE_ERROR_NO_API_KEY);
  g_clear_error (&w.error);
}

static void
check_search (NuvashaLauncherCurseforgeSearchQuery *query, MockServerStats *stats, guint hits)
{
  AsyncWait w = { .loop = g_main_loop_new (NULL, FALSE) };
  NuvashaLauncherTaskScope *op =
    nuvashalauncher_curseforge_search_async (query, on_search_done, &w);
  g_main_loop_run (w.loop);
  nuvashalauncher_task_scope_unref (op);
  g_main_loop_unref (w.loop);
  g_assert_no_error (w.error);
  g_autoptr (NuvashaLauncherCurseforgeSearchResult) res = w.result;
  g_assert_nonnull (res);
  g_assert_cmpuint (res->projects->len, ==, 1);
  g_assert_cmpuint (stats->search_hits, ==, hits);
}

static void
test_mock_http_search_and_fingerprints (void)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *cache_tmp = g_dir_make_tmp ("nuvasha-cf-cache-XXXXXX", &error);
  g_assert_no_error (error);
  g_setenv ("XDG_CACHE_HOME", cache_tmp, TRUE);

  MockServerStats stats = { 0 };
  g_autoptr (SoupServer) server = soup_server_new (NULL, NULL);
  soup_server_add_handler (server, NULL, mock_cf_handler, &stats, NULL);

  if (!soup_server_listen_local (server, 0, 0, &error))
    {
      nuvashalauncher_fs_remove_tree (cache_tmp);
      g_test_skip ("local loopback socket unavailable in sandbox");
      return;
    }

  GSList *uris = soup_server_get_uris (server);
  g_assert_nonnull (uris);
  g_autofree char *uri_str = g_uri_to_string (uris->data);
  g_slist_free_full (uris, (GDestroyNotify) g_uri_unref);

  g_autofree char *base_url = g_strconcat (uri_str, "v1", NULL);
  nuvashalauncher_curseforge_set_api_key ("test-cf-key");
  nuvashalauncher_curseforge_client_set_base_url (
    nuvashalauncher_curseforge_client_get_default (), base_url);

  NuvashaLauncherCurseforgeSearchQuery q = {
    .type = NUVASHALAUNCHER_CONTENT_MOD,
    .query = "sodium",
    .minecraft_version = "1.20.1",
    .loader = "fabric",
    .page_size = 20,
  };

  stats.loader = "4";
  AsyncWait cancelled = { .loop = g_main_loop_new (NULL, FALSE) };
  g_autoptr (NuvashaLauncherTaskScope) first =
    nuvashalauncher_curseforge_search_async (&q, on_search_done, &cancelled);
  nuvashalauncher_task_scope_cancel (first);
  check_search (&q, &stats, 1);
  if (cancelled.error == NULL && cancelled.result == NULL)
    g_main_loop_run (cancelled.loop);
  g_main_loop_unref (cancelled.loop);
  g_assert_null (cancelled.result);
  g_assert_error (cancelled.error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
  g_clear_error (&cancelled.error);
  check_search (&q, &stats, 1); /* Cache hit until the API key changes. */
  nuvashalauncher_curseforge_set_api_key ("test-cf-key-2");
  check_search (&q, &stats, 2);

  g_autoptr (GPtrArray) loaders = g_ptr_array_new ();
  g_ptr_array_add (loaders, "quilt");
  g_ptr_array_add (loaders, "fabric");
  g_ptr_array_add (loaders, "neoforge");
  g_autoptr (GPtrArray) categories = g_ptr_array_new ();
  g_ptr_array_add (categories, "42");
  g_ptr_array_add (categories, "invalid");
  g_ptr_array_add (categories, "43");
  q.loaders = loaders;
  q.category_ids = categories;
  stats.loader = NULL;
  stats.loaders = "[5,4,6,1]";
  stats.categories = "[42,43]";
  check_search (&q, &stats, 3);

  /* Legacy Forge suppresses the whole loader filter, even after other IDs. */
  q.minecraft_version = "1.12.2";
  g_ptr_array_add (loaders, "forge");
  stats.loaders = NULL;
  check_search (&q, &stats, 4);

  /* Empty batches still finish asynchronously without contacting the server. */
  {
    AsyncWait w = { .loop = g_main_loop_new (NULL, FALSE) };
    NuvashaLauncherTaskScope *op =
      nuvashalauncher_curseforge_fingerprints_async (NULL, 0, on_fingerprints_done, &w);
    g_assert_null (w.result);
    g_main_loop_run (w.loop);
    nuvashalauncher_task_scope_unref (op);
    g_main_loop_unref (w.loop);
    g_assert_no_error (w.error);
    g_autoptr (GPtrArray) matches = w.result;
    g_assert_nonnull (matches);
    g_assert_cmpuint (matches->len, ==, 0);
    g_assert_cmpuint (stats.fingerprint_hits, ==, 0);
  }

  /* 2. Fingerprints POST (cold miss -> cached on disk, reused on repeat,
   *    distinct body misses) */
  {
    AsyncWait w = { .loop = g_main_loop_new (NULL, FALSE) };
    guint32 fps[] = { 424242 };
    NuvashaLauncherTaskScope *op =
      nuvashalauncher_curseforge_fingerprints_async (fps, 1, on_fingerprints_done, &w);
    g_main_loop_run (w.loop);
    nuvashalauncher_task_scope_unref (op);
    g_main_loop_unref (w.loop);

    g_assert_no_error (w.error);
    g_assert_nonnull (w.result);
    g_autoptr (GPtrArray) matches = w.result;
    g_assert_cmpuint (matches->len, ==, 1);
    NuvashaLauncherCurseforgeFingerprintMatch *m = g_ptr_array_index (matches, 0);
    g_assert_cmpuint (m->mod_id, ==, 12345);
    g_assert_cmpuint (m->file->file_id, ==, 67890);
    g_assert_cmpuint (stats.fingerprint_hits, ==, 1);
  }

  {
    AsyncWait w = { .loop = g_main_loop_new (NULL, FALSE) };
    guint32 fps[] = { 424242 };
    NuvashaLauncherTaskScope *op =
      nuvashalauncher_curseforge_fingerprints_async (fps, 1, on_fingerprints_done, &w);
    g_main_loop_run (w.loop);
    nuvashalauncher_task_scope_unref (op);
    g_main_loop_unref (w.loop);

    g_assert_no_error (w.error);
    g_assert_nonnull (w.result);
    g_autoptr (GPtrArray) matches = w.result;
    g_assert_cmpuint (matches->len, ==, 1);
    g_assert_cmpuint (stats.fingerprint_hits, ==, 1);
  }

  {
    AsyncWait w = { .loop = g_main_loop_new (NULL, FALSE) };
    guint32 fps[] = { 999999 };
    NuvashaLauncherTaskScope *op =
      nuvashalauncher_curseforge_fingerprints_async (fps, 1, on_fingerprints_done, &w);
    g_main_loop_run (w.loop);
    nuvashalauncher_task_scope_unref (op);
    g_main_loop_unref (w.loop);

    g_assert_no_error (w.error);
    g_assert_nonnull (w.result);
    g_autoptr (GPtrArray) matches = w.result;
    g_assert_cmpuint (matches->len, ==, 1);
    g_assert_cmpuint (stats.fingerprint_hits, ==, 2);
  }

  /* Verify entries live under curseforge/api/ and never expose raw keys */
  g_autofree char *cf_api_dir =
    nuvashalauncher_cache_get_provider_api_directory (NUVASHALAUNCHER_CACHE_PROVIDER_CURSEFORGE);
  g_assert_cmpuint (count_files_and_check_no_secret (cf_api_dir, "test-cf-key"), ==,
                    stats.search_hits + stats.fingerprint_hits);

  nuvashalauncher_curseforge_client_clear_cache (
    nuvashalauncher_curseforge_client_get_default ());
  g_assert_false (g_file_test (cf_api_dir, G_FILE_TEST_EXISTS));

  nuvashalauncher_curseforge_set_api_key (NULL);
  nuvashalauncher_curseforge_client_set_base_url (
    nuvashalauncher_curseforge_client_get_default (), NULL);
  nuvashalauncher_fs_remove_tree (cache_tmp);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/curseforge/network/no-api-key", test_no_api_key_error);
  g_test_add_func ("/curseforge/network/search-and-fingerprints", test_mock_http_search_and_fingerprints);
  return g_test_run ();
}
