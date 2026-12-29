#include "test-download-common.h"

static void
released_done (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
               gpointer user_data)
{
  guint *finished = user_data;

  (void) nuvashalauncher_download_file_finish (result, NULL);
  (*finished)--;
}

static void
test_many_at_once (void)
{
  enum { MANY_DOWNLOADS = 32 }; /* Exceed the bulk transfer limit. */
  g_autofree char *dir = make_test_dir ();
  g_autofree char *url = server_url ("/file");
  g_autofree char *expected = fixture_file_hash (G_CHECKSUM_SHA256);
  AsyncRun run = { 0 };
  AsyncCall calls[MANY_DOWNLOADS] = { 0 };
  char *destinations[MANY_DOWNLOADS] = { 0 };

  fixture.hits = 0;
  clear_global_file_cache ();

  async_run_init (&run);

  for (guint i = 0; i < MANY_DOWNLOADS; i++)
    {
      g_autofree char *name = g_strdup_printf ("f%u.jar", i);

      /* Submit the last file while earlier transfers hold network slots. */
      if (i == MANY_DOWNLOADS - 1)
        {
          NuvashaLauncherDownloadService *service = nuvashalauncher_downloads_get_service ();
          run.watchdog = g_timeout_add_seconds (30, async_timeout, &run);
          while (!run.timed_out && run.pending && nuvashalauncher_download_service_active (service) < 4)
            g_main_context_iteration (NULL, TRUE);
          g_assert_false (run.timed_out);
          g_source_remove (run.watchdog);
          g_assert_cmpuint (nuvashalauncher_download_service_active (service), >=, 4);
        }

      destinations[i] = g_build_filename (dir, name, NULL);
      call_file (&run, &calls[i], url, destinations[i], expected,
                 G_CHECKSUM_SHA256);
    }

  async_run_wait (&run);

  for (guint i = 0; i < MANY_DOWNLOADS; i++)
    {
      g_autofree char *contents = NULL;

      g_assert_no_error (calls[i].error);
      g_assert_true (calls[i].success);

      contents = read_text_file (destinations[i]);
      g_assert_cmpmem (contents, FILE_BODY_SIZE, fixture.file_body->str,
                       fixture.file_body->len);

      async_call_clear (&calls[i]);
    }

  /* The first wave fills the transfer slots; queued requests may reuse the
   * verified global file cache as soon as that wave completes. */
  g_assert_cmpuint (fixture.hits, >, 0);
  g_assert_cmpuint (fixture.hits, <=, MANY_DOWNLOADS);
  g_assert_cmpuint (dir_entry_count (dir), ==, MANY_DOWNLOADS);

  for (guint i = 0; i < MANY_DOWNLOADS; i++)
    g_free (destinations[i]);

  async_run_clear (&run);
  nuvashalauncher_fs_remove_tree (dir);
}

static void
test_released_download_outlives_its_row (void)
{
  g_autofree char *dir = make_test_dir ();
  g_autofree char *url = server_url ("/file");
  g_autofree char *expected = fixture_file_hash (G_CHECKSUM_SHA256);
  g_autoptr (GCancellable) row = g_cancellable_new ();
  guint finished = 0;
  gint64 deadline = 0;

  clear_global_file_cache ();

  for (guint round = 0; round < 20; round++)
    {
      g_autofree char *name = g_strdup_printf ("f%u.mrpack", round);
      g_autofree char *path = g_build_filename (dir, name, NULL);

      finished++;
      nuvashalauncher_task_scope_release_when_done (
        nuvashalauncher_download_file_async (nuvashalauncher_downloads_get_service (), url, path, expected, G_CHECKSUM_SHA256, NULL,
                                 released_done, &finished),
        row);

      /* The row is dropped between starting and finishing, which is what
         closing the header while a download runs looks like. */
      if (round == 5)
        g_cancellable_cancel (row);
    }

  /* Everything the wave started is answered, and the release each one
     owes the request state is delivered. */
  deadline = g_get_monotonic_time () + 30 * G_TIME_SPAN_SECOND;

  while (finished > 0 && g_get_monotonic_time () < deadline)
    g_main_context_iteration (NULL, TRUE);

  g_assert_cmpuint (finished, ==, 0);
  nuvashalauncher_fs_remove_tree (dir);

  g_print ("ok - a released download outlives the row that cancelled it\n");
}

#include "download/download-private.h"

static void
test_adaptive_bulk_concurrency (void)
{
  NuvashaLauncherDownloadService *service = nuvashalauncher_downloads_get_service ();

  /* Throttle backs off to the floor (4) without dropping below it. */
  for (guint i = 0; i < 6; i++)
    nuvashalauncher_download_service_note_throttle (service);
  g_assert_cmpuint (nuvashalauncher_download_service_bulk_limit (service), ==, 4);

  /* Clean bulk completions ramp concurrency back up toward the 20-slot ceiling. */
  for (guint i = 0; i < 32; i++)
    nuvashalauncher_download_service_note_success (service, TRUE);
  g_assert_cmpuint (nuvashalauncher_download_service_bulk_limit (service), ==, 20);

  /* A single throttle event halves the limit cleanly. */
  nuvashalauncher_download_service_note_throttle (service);
  g_assert_cmpuint (nuvashalauncher_download_service_bulk_limit (service), ==, 10);

  g_print ("ok - adaptive bulk concurrency ramps up on success and backs off on throttling\n");
}

int
main (void)
{
  g_autofree char *root = start_download_tests ();
  /* Repeat the burst to exercise slot reuse and cleanup between rounds. */
  for (guint round = 0; round < 5; round++)
    test_many_at_once ();
  g_print ("ok - download queue survives repeated bursts\n");
  test_released_download_outlives_its_row ();
  test_adaptive_bulk_concurrency ();
  finish_download_tests (root);
  return EXIT_SUCCESS;
}
