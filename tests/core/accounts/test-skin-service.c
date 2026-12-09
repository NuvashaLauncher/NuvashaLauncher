/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "accounts/skin-service.h"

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

int
main (int argc, char **argv)
{
  g_setenv ("NUVASHALAUNCHER_TEST_NO_NETWORK", "1", TRUE);
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/core/skin-service/gobject-and-validation",
                   test_skin_service_gobject_and_url_validation);
  g_test_add_func ("/core/skin-service/isolated-tracker",
                   test_skin_service_isolated_tracker);
  return g_test_run ();
}
