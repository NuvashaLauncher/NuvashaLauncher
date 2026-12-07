/* Shared helpers for NuvashaLauncher unit and integration tests. */
#pragma once

#include "fs.h"
#include "secret-store.h"

#include <glib.h>
#include <string.h>

static inline gboolean
test_log_is_broadway_frame_timing_warning (const GLogField *fields,
                                           gsize            n_fields)
{
  for (gsize i = 0; i < n_fields; i++)
    {
      if (g_strcmp0 (fields[i].key, "MESSAGE") == 0 &&
          fields[i].value != NULL &&
          strstr ((const char *) fields[i].value, "gdk_frame_timings_submitted") != NULL)
        return TRUE;
    }

  return FALSE;
}

static inline GLogWriterOutput
test_broadway_log_writer (GLogLevelFlags   log_level,
                          const GLogField *fields,
                          gsize            n_fields,
                          gpointer         user_data)
{
  (void) user_data;

  if (test_log_is_broadway_frame_timing_warning (fields, n_fields))
    return G_LOG_WRITER_HANDLED;

  return g_log_writer_default (log_level, fields, n_fields, NULL);
}

static inline gboolean
test_broadway_fatal_handler (const char    *log_domain G_GNUC_UNUSED,
                             GLogLevelFlags log_level G_GNUC_UNUSED,
                             const char    *message,
                             gpointer       user_data G_GNUC_UNUSED)
{
  return message == NULL ||
         strstr (message, "gdk_frame_timings_submitted") == NULL;
}

static inline void
test_install_broadway_log_filter (void)
{
  g_log_set_writer_func (test_broadway_log_writer, NULL, NULL);
  g_test_log_set_fatal_handler (test_broadway_fatal_handler, NULL);
}

static inline char *
test_make_tmp_dir (const char *prefix)
{
  g_autofree char *tmpl = g_strdup_printf ("%s-XXXXXX", prefix);
  g_autoptr (GError) error = NULL;
  char *dir = g_dir_make_tmp (tmpl, &error);

  g_assert_no_error (error);
  g_assert_nonnull (dir);
  return dir;
}

static inline void
test_remove_tree (const char *path)
{
  if (path != NULL)
    nuvashalauncher_fs_remove_tree (path);
}

static inline char *
test_read_file (const char *path)
{
  char *contents = NULL;
  g_autoptr (GError) error = NULL;

  g_assert_true (g_file_get_contents (path, &contents, NULL, &error));
  g_assert_no_error (error);
  return contents;
}

static inline void
test_drain_context (void)
{
  while (g_main_context_pending (NULL))
    g_main_context_iteration (NULL, FALSE);
}

static inline void
test_secret_store_quit_cb (GObject *source G_GNUC_UNUSED,
                           GAsyncResult *result G_GNUC_UNUSED,
                           gpointer user_data)
{
  g_main_loop_quit ((GMainLoop *) user_data);
}

static inline void
test_secret_store_remove_account (const char *id)
{
  GMainLoop *loop = g_main_loop_new (g_main_context_get_thread_default (), FALSE);
  nuvashalauncher_secret_store_remove_account_async (id, NULL, test_secret_store_quit_cb, loop);
  g_main_loop_run (loop);
  g_main_loop_unref (loop);
}

static inline void
test_secret_store_clear_active (void)
{
  GMainLoop *loop = g_main_loop_new (g_main_context_get_thread_default (), FALSE);
  nuvashalauncher_secret_store_clear_active_async (NULL, test_secret_store_quit_cb, loop);
  g_main_loop_run (loop);
  g_main_loop_unref (loop);
}
