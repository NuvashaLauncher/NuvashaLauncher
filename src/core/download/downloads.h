/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* NuvashaLauncherDownloads: the downloads that are running right now.
 *
 * A download is started by a dialog or a content page, but it is owned
 * here, not there: closing the dialog that began an install does not
 * stop it, and the header of the main window can show everything that is
 * still on its way, from anywhere in the app.
 *
 * The manager is a process-wide singleton. Each entry carries the title,
 * detail, progress, and cancellable needed by its row,
 * so cancelling is one call away from the UI that shows it. */

#ifndef NUVASHALAUNCHER_DOWNLOADS_H
#define NUVASHALAUNCHER_DOWNLOADS_H

#include "download.h"
#include <gio/gio.h>
#include <glib-object.h>

G_BEGIN_DECLS

typedef enum {
  NUVASHALAUNCHER_DOWNLOAD_MODPACK,
  NUVASHALAUNCHER_DOWNLOAD_MOD,
  NUVASHALAUNCHER_DOWNLOAD_RESOURCE_PACK,
  NUVASHALAUNCHER_DOWNLOAD_SHADER,
  NUVASHALAUNCHER_DOWNLOAD_DATAPACK,
  NUVASHALAUNCHER_DOWNLOAD_UPDATE,
  NUVASHALAUNCHER_DOWNLOAD_JAVA,
  NUVASHALAUNCHER_DOWNLOAD_GAME
} NuvashaLauncherDownloadKind;

/* Progress units: files for installs, bytes for transfers. */
typedef enum {
  NUVASHALAUNCHER_DOWNLOAD_UNIT_COUNT,
  NUVASHALAUNCHER_DOWNLOAD_UNIT_BYTES
} NuvashaLauncherDownloadUnit;

#define NUVASHALAUNCHER_TYPE_DOWNLOAD (nuvashalauncher_download_get_type ())

G_DECLARE_FINAL_TYPE (NuvashaLauncherDownload, nuvashalauncher_download, NUVASHALAUNCHER, DOWNLOAD, GObject)

#define NUVASHALAUNCHER_TYPE_DOWNLOADS (nuvashalauncher_downloads_get_type ())

G_DECLARE_FINAL_TYPE (NuvashaLauncherDownloads, nuvashalauncher_downloads, NUVASHALAUNCHER, DOWNLOADS, GObject)

/* Process-wide download manager and isolated instances for contexts/tests. */
NuvashaLauncherDownloads *nuvashalauncher_downloads_new (void);
NuvashaLauncherDownloads *nuvashalauncher_downloads_get_default (void);
NuvashaLauncherDownloadService *nuvashalauncher_downloads_get_own_service (NuvashaLauncherDownloads *self);
NuvashaLauncherDownloadService *nuvashalauncher_downloads_get_service (void);
void nuvashalauncher_downloads_set_own_redirect_validator (
  NuvashaLauncherDownloads            *self,
  NuvashaLauncherDownloadRedirectFunc  validator);
void nuvashalauncher_downloads_set_redirect_validator (NuvashaLauncherDownloadRedirectFunc validator);

/* Active UI-operation key tracking (e.g. "java:<dir>", "modpack:<id>",
 * "content:<id>") owned by the download manager rather than file-scoped
 * UI globals. */
gboolean nuvashalauncher_downloads_has_active_key (const char *ns, const char *key);
void     nuvashalauncher_downloads_mark_active_key (const char *ns, const char *key, GCancellable *cancellable);
GCancellable *nuvashalauncher_downloads_ref_active_cancellable (const char *ns, const char *key);
void     nuvashalauncher_downloads_unmark_active_key (const char *ns, const char *key);

/* Starts an entry and returns it. The manager owns it while it is
 * running: @title is copied. (transfer none) */
NuvashaLauncherDownload *nuvashalauncher_downloads_add (NuvashaLauncherDownloadKind kind, const char *title);

/* The detail line under the title, e.g. "12 of 40 files". */
void nuvashalauncher_download_set_detail (NuvashaLauncherDownload *self, const char *detail);

/* How far along the download is, counted in files. @total 0 means "not
 * known yet", which the UI shows as an activity spinner rather than a
 * bar. */
void nuvashalauncher_download_set_progress (NuvashaLauncherDownload *self, guint64 done,
                                guint64 total);

/* How far along a single transfer is, counted in bytes. @total 0 means
 * the server did not announce a length. */
void nuvashalauncher_download_set_bytes (NuvashaLauncherDownload *self, guint64 done, guint64 total);

/* The cancellable the running operation holds: cancelling the row stops
 * the work. (transfer none) */
GCancellable *nuvashalauncher_download_get_cancellable (NuvashaLauncherDownload *self);

void nuvashalauncher_download_cancel (NuvashaLauncherDownload *self);

/* Takes the entry out of the manager and unrefs the manager's hold on
 * it. Whoever still holds a reference (a completion callback) owns it
 * from then on. */
void nuvashalauncher_download_finish (NuvashaLauncherDownload *self);

guint nuvashalauncher_downloads_count (void);

/* Number of files selected across content pages for later installation. */
guint nuvashalauncher_downloads_picked (void);

void nuvashalauncher_downloads_picked_add (gint delta);

/* (transfer none) every running download, in the order it started. Never
 * NULL; do not modify. */
GPtrArray *nuvashalauncher_downloads_get_all (void);

const char *nuvashalauncher_download_get_title (NuvashaLauncherDownload *self);
const char *nuvashalauncher_download_get_detail (NuvashaLauncherDownload *self);
NuvashaLauncherDownloadKind nuvashalauncher_download_get_kind (NuvashaLauncherDownload *self);
NuvashaLauncherDownloadUnit nuvashalauncher_download_get_unit (NuvashaLauncherDownload *self);
guint64 nuvashalauncher_download_get_done (NuvashaLauncherDownload *self);
guint64 nuvashalauncher_download_get_total (NuvashaLauncherDownload *self);

G_END_DECLS

#endif /* NUVASHALAUNCHER_DOWNLOADS_H */
