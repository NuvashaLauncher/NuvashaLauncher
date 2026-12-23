/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "curseforge/curseforge.h"

#include <libsoup/soup.h>
#include <string.h>

typedef struct {
  GMainLoop *loop;
  gpointer result;
  GError *error;
} AsyncWait;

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
                 GHashTable        *query G_GNUC_UNUSED,
                 gpointer           user_data G_GNUC_UNUSED)
{
  SoupMessageHeaders *req_headers = soup_server_message_get_request_headers (msg);
  const char *api_key = soup_message_headers_get_one (req_headers, "x-api-key");

  if (g_strcmp0 (api_key, "test-cf-key") != 0)
    {
      soup_server_message_set_status (msg, 403, "Forbidden");
      return;
    }

  if (g_str_equal (path, "/v1/mods/search"))
    {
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

static void
test_no_api_key_error (void)
{
  nuvashalauncher_curseforge_set_api_key (NULL);
  nuvashalauncher_curseforge_set_base_url ("http://127.0.0.1:1/v1");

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
test_mock_http_search_and_fingerprints (void)
{
  g_autoptr (SoupServer) server = soup_server_new (NULL, NULL);
  soup_server_add_handler (server, NULL, mock_cf_handler, NULL, NULL);

  g_autoptr (GError) error = NULL;
  if (!soup_server_listen_local (server, 0, 0, &error))
    {
      g_test_skip ("local loopback socket unavailable in sandbox");
      return;
    }

  GSList *uris = soup_server_get_uris (server);
  g_assert_nonnull (uris);
  g_autofree char *uri_str = g_uri_to_string (uris->data);
  g_slist_free_full (uris, (GDestroyNotify) g_uri_unref);

  g_autofree char *base_url = g_strconcat (uri_str, "v1", NULL);
  nuvashalauncher_curseforge_set_api_key ("test-cf-key");
  nuvashalauncher_curseforge_set_base_url (base_url);

  /* 1. Search */
  {
    AsyncWait w = { .loop = g_main_loop_new (NULL, FALSE) };
    NuvashaLauncherCurseforgeSearchQuery q = {
      .type = NUVASHALAUNCHER_CONTENT_MOD,
      .query = "sodium",
      .minecraft_version = "1.20.1",
      .loader = "fabric",
      .page_size = 20,
    };
    NuvashaLauncherTaskScope *op =
      nuvashalauncher_curseforge_search_async (&q, on_search_done, &w);
    g_main_loop_run (w.loop);
    nuvashalauncher_task_scope_unref (op);
    g_main_loop_unref (w.loop);

    g_assert_no_error (w.error);
    g_assert_nonnull (w.result);
    g_autoptr (NuvashaLauncherCurseforgeSearchResult) res = w.result;
    g_assert_cmpuint (res->projects->len, ==, 1);
  }

  /* 2. Fingerprints POST */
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
  }

  nuvashalauncher_curseforge_set_api_key (NULL);
  nuvashalauncher_curseforge_set_base_url (NULL);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/curseforge/network/no-api-key", test_no_api_key_error);
  g_test_add_func ("/curseforge/network/search-and-fingerprints", test_mock_http_search_and_fingerprints);
  return g_test_run ();
}
