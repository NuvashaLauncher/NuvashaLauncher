/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "main-window-private.h"
#include "download/download.h"
#include "download/downloads.h"
#include "util/i18n.h"
#include "widgets/download-row.h"
#include "widgets/ui-feedback.h"

void
download_row_free (gpointer data G_GNUC_UNUSED)
{
  /* Rows are child widgets owned by self->downloads.list. */
}

static void
on_download_cancel (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  nuvashalauncher_download_cancel (NUVASHALAUNCHER_DOWNLOAD (user_data));
}

/* Format transfer progress for the download row. */
static char *
download_count_text (NuvashaLauncherDownload *download)
{
  guint64 total = nuvashalauncher_download_get_total (download);
  guint64 done = nuvashalauncher_download_get_done (download);

  if (total == 0)
    return g_strdup ("");

  if (nuvashalauncher_download_get_unit (download) == NUVASHALAUNCHER_DOWNLOAD_UNIT_BYTES)
    {
      gboolean gigabytes = total >= (G_GUINT64_CONSTANT (1) << 30);
      double divisor = gigabytes ? 1024.0 * 1024.0 * 1024.0
                                 : 1024.0 * 1024.0;

      return g_strdup_printf ("%.1f/%.1f %s", (double) done / divisor,
                              (double) total / divisor,
                              gigabytes ? "GB" : "MB");
    }

  return g_strdup_printf ("%" G_GUINT64_FORMAT "/%" G_GUINT64_FORMAT, done,
                          total);
}

static void
clear_download_rows (NuvashaLauncherMainWindow *self)
{
  GHashTableIter iter;
  gpointer key;
  gpointer value;

  if (self->downloads.rows == NULL)
    return;

  g_hash_table_iter_init (&iter, self->downloads.rows);
  while (g_hash_table_iter_next (&iter, &key, &value))
    {
      GtkWidget *row = GTK_WIDGET (value);
      if (self->downloads.list != NULL && row != NULL &&
          gtk_widget_get_parent (row) == GTK_WIDGET (self->downloads.list))
        gtk_box_remove (GTK_BOX (self->downloads.list), row);
      g_hash_table_iter_remove (&iter);
    }
}

void
refresh_downloads (NuvashaLauncherMainWindow *self)
{
  GPtrArray *jobs = nuvashalauncher_downloads_get_all ();
  GHashTableIter iter;
  gpointer key;
  gpointer value;
  gboolean has_jobs = jobs->len > 0;

  if (self->downloads.list == NULL)
    return;

  gtk_widget_set_visible (GTK_WIDGET (self->downloads.button), has_jobs);
  gtk_widget_set_visible (GTK_WIDGET (self->downloads.spinner), has_jobs);
  gtk_widget_set_visible (GTK_WIDGET (self->downloads.icon), !has_jobs);

  if (!has_jobs)
    {
      GtkPopover *popover = self->downloads.popover != NULL
        ? self->downloads.popover
        : gtk_menu_button_get_popover (GTK_MENU_BUTTON (self->downloads.button));

      if (popover != NULL)
        gtk_popover_popdown (popover);

      clear_download_rows (self);
      return;
    }

  if (self->downloads.popover == NULL ||
      !gtk_widget_get_visible (GTK_WIDGET (self->downloads.popover)))
    return;

  if (g_hash_table_size (self->downloads.rows) > 0)
    {
      g_autoptr (GHashTable) active_jobs = g_hash_table_new (g_direct_hash, g_direct_equal);

      for (guint i = 0; i < jobs->len; i++)
        g_hash_table_add (active_jobs, g_ptr_array_index (jobs, i));

      g_hash_table_iter_init (&iter, self->downloads.rows);
      while (g_hash_table_iter_next (&iter, &key, &value))
        {
          if (!g_hash_table_contains (active_jobs, key))
            {
              gtk_box_remove (GTK_BOX (self->downloads.list), GTK_WIDGET (value));
              g_hash_table_iter_remove (&iter);
            }
        }
    }

  for (guint i = 0; i < jobs->len; i++)
    {
      NuvashaLauncherDownload *download = NUVASHALAUNCHER_DOWNLOAD (g_ptr_array_index (jobs, i));
      NuvashaLauncherDownloadRow *row = g_hash_table_lookup (self->downloads.rows, download);
      const char *phase = nuvashalauncher_download_get_detail (download);
      g_autofree char *count = download_count_text (download);
      guint64 done = nuvashalauncher_download_get_done (download);
      guint64 total = nuvashalauncher_download_get_total (download);

      if (row == NULL)
        {
          row = nuvashalauncher_download_row_new ();
          gtk_label_set_text (nuvashalauncher_download_row_get_title (row),
                              nuvashalauncher_download_get_title (download));
          g_signal_connect_object (nuvashalauncher_download_row_get_cancel (row), "clicked",
                                   G_CALLBACK (on_download_cancel), download, 0);
          gtk_box_append (GTK_BOX (self->downloads.list), GTK_WIDGET (row));
          g_hash_table_insert (self->downloads.rows, download, row);
        }

      gtk_label_set_text (nuvashalauncher_download_row_get_phase (row),
                          phase != NULL ? phase : "");
      gtk_label_set_text (nuvashalauncher_download_row_get_count (row), count);

      if (total > 0)
        gtk_progress_bar_set_fraction (
          nuvashalauncher_download_row_get_bar (row),
          CLAMP ((double) done / (double) total, 0.0, 1.0));
      else
        gtk_progress_bar_pulse (nuvashalauncher_download_row_get_bar (row));
    }
}

void
on_downloads_popover_show (GtkWidget *popover G_GNUC_UNUSED, gpointer user_data)
{
  refresh_downloads (NUVASHALAUNCHER_MAIN_WINDOW (user_data));
}

void
on_downloads_popover_closed (GtkWidget *popover G_GNUC_UNUSED, gpointer user_data)
{
  clear_download_rows (NUVASHALAUNCHER_MAIN_WINDOW (user_data));
}

void
on_downloads_changed (NuvashaLauncherDownloads *downloads G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherMainWindow *self = user_data;

  refresh_downloads (self);
  nuvashalauncher_main_window_maybe_quit_background (self);
}
