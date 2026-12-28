/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* NuvashaLauncherIcons: the icon of a project, fetched once and kept in a cache.
 *
 * A list of search results shows an icon for every row. Fetching them
 * with the same download module the rest of nuvashalauncher uses keeps the retry and
 * rate limit rules in one place, and keeping them under the user's cache
 * directory means a project is downloaded once and then read from disk.
 *
 * Nothing here blocks: a row gets a widget at once and the image appears
 * in it when it arrives. A project with no icon, or one that could not
 * be fetched, keeps the placeholder the caller put there. */

#ifndef NUVASHALAUNCHER_ICONS_H
#define NUVASHALAUNCHER_ICONS_H

#include <adwaita.h>

#include "util/task.h"

G_BEGIN_DECLS

static inline void
nuvashalauncher_icon_cancel_load (GCancellable **load)
{
  g_cancellable_cancel (*load);
  g_clear_object (load);
}

/* The square every icon of a list is shown in. */
#define NUVASHALAUNCHER_ICON_SIZE 64

/* A square widget for one row: it shows @placeholder until an icon is
 * put in it. Nothing is downloaded here. */
GtkWidget *nuvashalauncher_icon_widget_new (const char *placeholder_icon_name);
GtkWidget *nuvashalauncher_icon_widget_new_pack_placeholder (void);

/* Puts @path in @widget, scaled to fit the square and never stretched.
 * TRUE when the file could be decoded and is now shown, FALSE when it
 * could not, in which case @widget keeps the placeholder it already
 * has: an image the toolkit cannot read must not become a blank hole. */
gboolean nuvashalauncher_icon_widget_set_file (GtkWidget *widget, const char *path);

/* Puts @texture in @widget, sized to fit the square. */
gboolean nuvashalauncher_icon_widget_set_texture (GtkWidget *widget, GdkTexture *texture);

/* Resets @widget to show its placeholder image. */
void nuvashalauncher_icon_widget_clear (GtkWidget *widget);

/* Resets @widget to placeholder, then loads @url into it (bound to @cancellable). */
void nuvashalauncher_icon_widget_bind_url (GtkWidget *widget, const char *url,
                                           GCancellable *cancellable);

/* Resets @widget to placeholder, then decodes and displays @path asynchronously
 * (or immediately from the in-memory texture LRU cache), bound to @cancellable. */
void nuvashalauncher_icon_widget_bind_file (GtkWidget    *widget,
                                            const char   *path,
                                            GCancellable *cancellable);

/* Fetches @url into the icon cache and calls @callback when it is there.
 * The answer is the path of the cached file, or NULL when there is no
 * url, the download failed or it was cancelled. The callback is handed
 * the widget to put it in and may be called after the widget is gone;
 * the caller must therefore pass a widget it keeps alive for the length
 * of the call, or check it in the callback.
 *
 * The callback never runs before this returns, so the caller can store
 * the operation handle here and release it from the callback.
 *
 * (transfer full) the operation, released with nuvashalauncher_task_scope_unref().
 *
 * (transfer full) the path, which the caller frees. */
NuvashaLauncherTaskScope *nuvashalauncher_icon_load_async (const char        *url,
                                   GAsyncReadyCallback callback,
                                   gpointer           user_data);

/* (transfer full). NULL when no icon is available. */
char *nuvashalauncher_icon_load_finish (GAsyncResult *result, GError **error);

/* Description images share the icon download queue and disk cache. The
 * caller owns the returned operation and the decoded, display-sized pixbuf. */
NuvashaLauncherTaskScope *nuvashalauncher_project_image_load_async (
  const char *url, GAsyncReadyCallback callback, gpointer user_data);
GdkPixbuf *nuvashalauncher_project_image_load_finish (GAsyncResult *result, GError **error);

/* The directory the icons are kept in, for a test to look at.
 * (transfer full) */
char *nuvashalauncher_icon_cache_directory (void);

/* Drops the in-memory decoded icon textures (leaving cached files on disk). */
void nuvashalauncher_icon_texture_cache_clear (void);

typedef struct
{
  GtkWidget *icon;
  NuvashaLauncherTaskScope *operation;
} NuvashaLauncherIconLoad;

void nuvashalauncher_icon_load_free (NuvashaLauncherIconLoad *load);
void nuvashalauncher_icon_load_apply (NuvashaLauncherIconLoad *load, GAsyncResult *result);
void nuvashalauncher_icon_load_ready (GObject *source, GAsyncResult *result,
                                      gpointer user_data);
NuvashaLauncherIconLoad *nuvashalauncher_icon_load_start (GtkWidget *icon, const char *url);

G_END_DECLS

#endif /* NUVASHALAUNCHER_ICONS_H */
