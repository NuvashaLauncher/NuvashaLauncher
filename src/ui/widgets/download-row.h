/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Shared progress/cancel row widget (ui/download-row.ui) used by the
 * downloads popover and the content update progress popover. */

#ifndef NUVASHALAUNCHER_DOWNLOAD_ROW_H
#define NUVASHALAUNCHER_DOWNLOAD_ROW_H

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define NUVASHALAUNCHER_TYPE_DOWNLOAD_ROW (nuvashalauncher_download_row_get_type ())
G_DECLARE_FINAL_TYPE (NuvashaLauncherDownloadRow, nuvashalauncher_download_row,
                      NUVASHALAUNCHER, DOWNLOAD_ROW, GtkBox)

NuvashaLauncherDownloadRow *nuvashalauncher_download_row_new (void);

GtkLabel       *nuvashalauncher_download_row_get_title  (NuvashaLauncherDownloadRow *self);
GtkLabel       *nuvashalauncher_download_row_get_phase  (NuvashaLauncherDownloadRow *self);
GtkLabel       *nuvashalauncher_download_row_get_count  (NuvashaLauncherDownloadRow *self);
GtkProgressBar *nuvashalauncher_download_row_get_bar    (NuvashaLauncherDownloadRow *self);
GtkButton      *nuvashalauncher_download_row_get_cancel (NuvashaLauncherDownloadRow *self);

G_END_DECLS

#endif /* NUVASHALAUNCHER_DOWNLOAD_ROW_H */
