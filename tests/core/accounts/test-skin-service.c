/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "accounts/skin-service.h"
#include "accounts/minecraft-services.h"

typedef struct
{
  guint busy_notifications;
  guint error_count;
  GError *last_error;
} SignalSpy;

static void
on_busy_notify (GObject *object G_GNUC_UNUSED,
                GParamSpec *pspec G_GNUC_UNUSED,
                gpointer user_data)
{
  SignalSpy *spy = user_data;
  spy->busy_notifications++;
}

static void
on_service_error (NuvashaLauncherSkinService *service G_GNUC_UNUSED,
                  const GError               *error,
                  gpointer                    user_data)
{
  SignalSpy *spy = user_data;
  spy->error_count++;
  g_clear_error (&spy->last_error);
  if (error != NULL)
    spy->last_error = g_error_copy (error);
}

static void
test_skin_service_gobject_and_url_validation (void)
{
  NuvashaLauncherAccount account = {
    .id = (char *) "acc-1",
    .uuid = (char *) "00000000-0000-0000-0000-000000000001",
    .name = (char *) "Tester",
    .type = NUVASHALAUNCHER_ACCOUNT_MICROSOFT,
    .access_token = (char *) "fake-token",
    .expires_at = G_MAXINT64
  };
  SignalSpy spy = { 0 };
  g_autoptr (NuvashaLauncherSkinService) service =
    nuvashalauncher_skin_service_new (&account);

  g_assert_true (NUVASHALAUNCHER_IS_SKIN_SERVICE (service));
  g_assert_false (nuvashalauncher_skin_service_get_busy (service));
  g_assert_false (nuvashalauncher_skin_service_background_work_active ());

  g_signal_connect (service, "notify::busy", G_CALLBACK (on_busy_notify), &spy);
  g_signal_connect (service, "error", G_CALLBACK (on_service_error), &spy);

  /* Plain HTTP and malformed URLs must be rejected immediately without
   * flipping busy or incrementing the background operation counter. */
  nuvashalauncher_skin_service_upload_skin (service, "http://example.com/skin.png", "CLASSIC");
  nuvashalauncher_skin_service_upload_skin (service, "javascript:alert(1)", "SLIM");
  nuvashalauncher_skin_service_upload_skin (service, "https://[bad-url", "CLASSIC");
  nuvashalauncher_skin_service_upload_skin (service, NULL, "CLASSIC");

  g_assert_false (nuvashalauncher_skin_service_get_busy (service));
  g_assert_false (nuvashalauncher_skin_service_background_work_active ());
  g_assert_cmpuint (spy.busy_notifications, ==, 0);

  /* Uploading a nonexistent local file:// URI must transition busy TRUE -> FALSE
   * and emit the "error" signal. */
  nuvashalauncher_skin_service_upload_skin (service,
                                            "file:///nonexistent-nuvasha-skin-test.png",
                                            "SLIM");
  g_assert_true (nuvashalauncher_skin_service_get_busy (service));
  g_assert_true (nuvashalauncher_skin_service_background_work_active ());

  while (nuvashalauncher_skin_service_get_busy (service))
    g_main_context_iteration (NULL, TRUE);

  g_assert_false (nuvashalauncher_skin_service_get_busy (service));
  g_assert_false (nuvashalauncher_skin_service_background_work_active ());
  g_assert_cmpuint (spy.busy_notifications, >=, 2);
  g_assert_cmpuint (spy.error_count, ==, 1);
  g_assert_nonnull (spy.last_error);
  g_clear_error (&spy.last_error);
}

static void
on_tracker_idle (NuvashaLauncherSkinActivityTracker *tracker G_GNUC_UNUSED,
                 gpointer                            user_data)
{
  guint *idle_count = user_data;
  (*idle_count)++;
}

static void
test_skin_service_isolated_tracker (void)
{
  NuvashaLauncherAccount account = {
    .id = (char *) "acc-iso",
    .uuid = (char *) "00000000-0000-0000-0000-000000000002",
    .name = (char *) "Isolated",
    .type = NUVASHALAUNCHER_ACCOUNT_MICROSOFT,
    .access_token = (char *) "fake-token",
    .expires_at = G_MAXINT64
  };
  g_autoptr (NuvashaLauncherSkinActivityTracker) tracker =
    nuvashalauncher_skin_activity_tracker_new ();
  g_autoptr (NuvashaLauncherSkinService) service =
    nuvashalauncher_skin_service_new_with_tracker (&account, tracker);
  guint idle_count = 0;

  g_signal_connect (tracker, "idle", G_CALLBACK (on_tracker_idle), &idle_count);

  nuvashalauncher_skin_service_upload_skin (
    service, "file:///nonexistent-nuvasha-isolated-test.png", "CLASSIC");
  g_assert_true (nuvashalauncher_skin_activity_tracker_get_active (tracker));
  g_assert_false (nuvashalauncher_skin_service_background_work_active ());

  while (nuvashalauncher_skin_activity_tracker_get_active (tracker))
    g_main_context_iteration (NULL, TRUE);

  g_assert_false (nuvashalauncher_skin_activity_tracker_get_active (tracker));
  g_assert_cmpuint (idle_count, >=, 1);
}

typedef struct {
  guint notifications;
  guint removed_notifications;
} IdleWatches;

static void
count_removed_watch (gpointer user_data)
{
  IdleWatches *watches = user_data;
  watches->removed_notifications++;
}

static void
remove_later_watch (gpointer user_data)
{
  IdleWatches *watches = user_data;
  watches->notifications++;
  nuvashalauncher_skin_service_remove_idle_watch (count_removed_watch, watches);
}

static void
test_idle_watches_after_concurrent_uploads (void)
{
  NuvashaLauncherAccount account = {
    .id = (char *) "watch-account",
    .uuid = (char *) "00000000-0000-0000-0000-000000000003",
    .name = (char *) "Watch",
    .type = NUVASHALAUNCHER_ACCOUNT_MICROSOFT,
    .access_token = (char *) "fake-token",
    .expires_at = G_MAXINT64
  };
  g_autoptr (NuvashaLauncherSkinService) first =
    nuvashalauncher_skin_service_new (&account);
  g_autoptr (NuvashaLauncherSkinService) second =
    nuvashalauncher_skin_service_new (&account);
  IdleWatches watches = { 0 };
  nuvashalauncher_skin_service_add_idle_watch (remove_later_watch, &watches);
  nuvashalauncher_skin_service_add_idle_watch (remove_later_watch, &watches);
  nuvashalauncher_skin_service_add_idle_watch (count_removed_watch, &watches);

  const char *missing = "file:///nonexistent-nuvasha-watch-test.png";
  nuvashalauncher_skin_service_upload_skin (first, missing, "CLASSIC");
  nuvashalauncher_skin_service_upload_skin (second, missing, "SLIM");
  g_assert_true (nuvashalauncher_skin_service_get_busy (first));
  g_assert_true (nuvashalauncher_skin_service_get_busy (second));
  g_assert_true (nuvashalauncher_skin_service_background_work_active ());

  gint64 deadline = g_get_monotonic_time () + 5 * G_TIME_SPAN_SECOND;
  while (nuvashalauncher_skin_service_background_work_active () &&
         g_get_monotonic_time () < deadline)
    {
      g_main_context_iteration (NULL, FALSE);
      g_usleep (1000);
    }

  nuvashalauncher_skin_service_remove_idle_watch (remove_later_watch, &watches);
  nuvashalauncher_skin_service_remove_idle_watch (count_removed_watch, &watches);
  g_assert_false (nuvashalauncher_skin_service_get_busy (first));
  g_assert_false (nuvashalauncher_skin_service_get_busy (second));
  g_assert_false (nuvashalauncher_skin_service_background_work_active ());
  g_assert_cmpuint (watches.notifications, ==, 1);
  g_assert_cmpuint (watches.removed_notifications, ==, 0);
}

/* Route only this executable's HTTP requests to the local fixture. */
static char *origin;
extern __typeof__ (soup_message_new) __real_soup_message_new;
extern __typeof__ (soup_message_new) __wrap_soup_message_new;

SoupMessage *
__wrap_soup_message_new (const char *method, const char *url)
{
  if (origin == NULL)
    return __real_soup_message_new (method, url);
  g_autoptr (GUri) uri = g_uri_parse (url, G_URI_FLAGS_NONE, NULL);
  g_assert_nonnull (uri);
  g_assert_cmpstr (g_uri_get_scheme (uri), ==, "https");
  g_assert_cmpstr (g_uri_get_host (uri), ==,
                   g_str_equal (method, "GET") ? "skins.invalid" : "api.minecraftservices.com");
  g_autofree char *local = g_strconcat (origin, g_uri_get_path (uri), NULL);
  return __real_soup_message_new (method, local);
}

typedef struct {
  guint posts;
  guint capes;
  guint removed;
  guint uploaded;
  guint deleted;
  gboolean throttle;
} Profile;

static void
profile_request (SoupServer *server G_GNUC_UNUSED, SoupServerMessage *msg,
                 const char *path, GHashTable *query G_GNUC_UNUSED, gpointer data)
{
  Profile *profile = data;
  const char *method = soup_server_message_get_method (msg);
  const char *auth = soup_message_headers_get_one (
    soup_server_message_get_request_headers (msg), "Authorization");
  SoupMessageBody *body = soup_server_message_get_request_body (msg);
  soup_server_message_set_status (msg, 200, NULL);
  if (g_str_equal (method, "GET"))
    {
      g_assert_null (auth);
      if (g_str_equal (path, "/missing"))
        soup_server_message_set_status (msg, 404, NULL);
      else if (g_str_equal (path, "/invalid"))
        soup_server_message_set_response (msg, "text/plain", SOUP_MEMORY_STATIC, "invalid", 7);
      else if (g_str_equal (path, "/large"))
        soup_server_message_set_response (msg, "image/png", SOUP_MEMORY_TAKE,
                                          g_malloc0 (1048577), 1048577);
      else
        {
          g_assert_cmpstr (path, ==, "/skin.png");
          gsize size;
          g_autofree guchar *png = g_base64_decode (
            "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNk"
            "+A8AAQUBAScY42YAAAAASUVORK5CYII=", &size);
          soup_server_message_set_response (msg, "image/png", SOUP_MEMORY_COPY, (char *) png, size);
        }
      return;
    }
  g_assert_cmpstr (auth, ==, "Bearer test-only");
  if (g_str_equal (path, "/minecraft/profile/skins"))
    {
      g_assert_cmpstr (method, ==, "POST");
      g_autoptr (GBytes) bytes = soup_message_body_flatten (body);
      g_autoptr (SoupMultipart) parts = soup_multipart_new_from_message (
        soup_server_message_get_request_headers (msg), bytes);
      g_assert_nonnull (parts);
      g_assert_cmpint (soup_multipart_get_length (parts), ==, 2);
      SoupMessageHeaders *headers;
      GBytes *part;
      g_assert_true (soup_multipart_get_part (parts, 0, &headers, &part));
      g_assert_cmpstr (soup_message_headers_get_content_type (headers, NULL), ==, "image/png");
      g_assert_cmpuint (g_bytes_get_size (part), >, 8);
      g_assert_true (soup_multipart_get_part (parts, 1, &headers, &part));
      g_assert_cmpmem (g_bytes_get_data (part, NULL), g_bytes_get_size (part), "SLIM", 4);
      profile->posts++;
      if (profile->throttle && profile->posts == 1)
        {
          soup_server_message_set_status (msg, 429, NULL);
          soup_message_headers_replace (soup_server_message_get_response_headers (msg),
                                        "Retry-After", "1");
          return;
        }
    }
  else if (g_str_equal (path, "/minecraft/profile/capes/active"))
    {
      if (g_str_equal (method, "PUT"))
        {
          g_assert_cmpuint (profile->uploaded, ==, 1);
          g_assert_cmpstr (body->data, ==, "{\"capeId\":\"latest\"}");
          profile->capes++;
        }
      else
        {
          g_assert_cmpstr (method, ==, "DELETE");
          profile->removed++;
        }
    }
  else
    {
      g_assert_cmpstr (path, ==, "/minecraft/profile/skins/active");
      g_assert_cmpstr (method, ==, "DELETE");
    }
  soup_server_message_set_response (msg, "application/json", SOUP_MEMORY_STATIC, "{}", 2);
}

static void
count_success (NuvashaLauncherSkinService *service G_GNUC_UNUSED, gpointer data)
{
  (*(guint *) data)++;
}

static void
wait_for_profile (NuvashaLauncherSkinService *service, guint *counter)
{
  gint64 until = g_get_monotonic_time () + 8 * G_TIME_SPAN_SECOND;
  while ((nuvashalauncher_skin_service_get_busy (service) || (counter && !*counter)) &&
         g_get_monotonic_time () < until)
    {
      g_main_context_iteration (NULL, FALSE);
      g_usleep (1000);
    }
  gboolean busy;
  g_object_get (service, "busy", &busy, NULL);
  g_assert_false (busy);
  if (counter)
    g_assert_cmpuint (*counter, ==, 1);
  g_assert_false (nuvashalauncher_skin_service_background_work_active ());
}

static void
test_profile_requests (void)
{
  Profile profile = { .throttle = TRUE };
  SignalSpy spy = { 0 };
  NuvashaLauncherAccount account = {
    .id = "test", .name = "Player", .uuid = "00000000-0000-0000-0000-000000000004",
    .type = NUVASHALAUNCHER_ACCOUNT_MICROSOFT, .access_token = "test-only",
    .expires_at = G_MAXINT64
  };
  g_autoptr (SoupServer) server = soup_server_new (NULL, NULL);
  soup_server_add_handler (server, NULL, profile_request, &profile, NULL);
  g_assert_true (soup_server_listen_local (server, 0, SOUP_SERVER_LISTEN_IPV4_ONLY, NULL));
  GSList *uris = soup_server_get_uris (server);
  origin = g_strdup_printf ("http://127.0.0.1:%d", g_uri_get_port (uris->data));
  g_slist_free_full (uris, (GDestroyNotify) g_uri_unref);
  g_autoptr (NuvashaLauncherSkinService) service = nuvashalauncher_skin_service_new (&account);
  g_signal_connect (service, "error", G_CALLBACK (on_service_error), &spy);
  g_signal_connect (service, "upload-succeeded", G_CALLBACK (count_success), &profile.uploaded);
  g_signal_connect (service, "delete-succeeded", G_CALLBACK (count_success), &profile.deleted);
  const char *bad[] = { "https://skins.invalid/missing", "https://skins.invalid/invalid",
                        "https://skins.invalid/large" };
  for (guint i = 0; i < G_N_ELEMENTS (bad); i++)
    {
      nuvashalauncher_skin_service_upload_skin (service, bad[i], "CLASSIC");
      wait_for_profile (service, NULL);
      g_assert_cmpuint (spy.error_count, ==, i + 1);
      g_assert_cmpuint (profile.posts, ==, 0);
    }
  nuvashalauncher_skin_service_upload_skin (service, "https://skins.invalid/skin.png", "classic");
  nuvashalauncher_skin_service_upload_skin (service, "https://skins.invalid/skin.png", "slim");
  nuvashalauncher_skin_service_set_cape (service, "old");
  nuvashalauncher_skin_service_set_cape (service, "latest");
  wait_for_profile (service, &profile.capes);
  g_assert_cmpuint (profile.posts, ==, 2);
  g_assert_cmpuint (spy.error_count, ==, 4);
  g_assert_error (spy.last_error, NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR,
                  NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR_RATE_LIMITED);
  nuvashalauncher_skin_service_set_cape (service, NULL);
  nuvashalauncher_skin_service_delete_active_skin (service, NULL);
  wait_for_profile (service, &profile.deleted);
  g_assert_cmpuint (profile.removed, ==, 1);
  g_clear_error (&spy.last_error);
  g_clear_pointer (&origin, g_free);
}

int
main (int argc, char **argv)
{
  g_setenv ("NUVASHALAUNCHER_TEST_NO_NETWORK", "1", TRUE);
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/core/skin-service/gobject-and-validation",
                   test_skin_service_gobject_and_url_validation);
  g_test_add_func ("/core/skin-service/isolated-tracker",
                   test_skin_service_isolated_tracker);
  g_test_add_func ("/core/skin-service/concurrent-idle-watches",
                   test_idle_watches_after_concurrent_uploads);
  g_test_add_func ("/core/skin-service/profile-requests", test_profile_requests);
  return g_test_run ();
}
