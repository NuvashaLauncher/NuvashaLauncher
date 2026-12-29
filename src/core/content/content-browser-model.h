/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_CONTENT_BROWSER_MODEL_H
#define NUVASHALAUNCHER_CONTENT_BROWSER_MODEL_H

#include <gio/gio.h>

#include "content/content-catalog.h"
#include "util/task.h"

G_BEGIN_DECLS

#define NUVASHALAUNCHER_TYPE_CONTENT_BROWSER_MODEL (nuvashalauncher_content_browser_model_get_type ())
G_DECLARE_FINAL_TYPE (NuvashaLauncherContentBrowserModel,
                      nuvashalauncher_content_browser_model,
                      NUVASHALAUNCHER, CONTENT_BROWSER_MODEL,
                      GObject)

NuvashaLauncherContentBrowserModel *nuvashalauncher_content_browser_model_new (void);
void nuvashalauncher_content_browser_model_free (NuvashaLauncherContentBrowserModel *model);

#define NUVASHALAUNCHER_CONTENT_BROWSER_META_CACHE_MAX 1024

struct _NuvashaLauncherContentBrowserModel
{
  GObject parent_instance;
  GHashTable *project_icons;        /* project id -> icon URL */
  GQueue *project_icon_order;       /* oldest head -> newest tail (char*) */
  GHashTable *project_icon_nodes;   /* project id -> GList* in order */
  GHashTable *project_titles;       /* project id -> title */
  GQueue *project_title_order;      /* oldest head -> newest tail (char*) */
  GHashTable *project_title_nodes;  /* project id -> GList* in order */
  char *query;
  GPtrArray *categories;            /* char* */
  GPtrArray *results;               /* NuvashaLauncherCatalogProject* */
  guint offset;
  guint64 total_hits;
  gboolean categories_loaded;
  gboolean searched;
  gboolean loading_page;
  gboolean pending_append;
  GHashTable *seen_ids;
  GCancellable *more;
  guint debounce_source;
  NuvashaLauncherTaskScope *scope;
  GCancellable *cancellable;
};

GCancellable *nuvashalauncher_content_browser_model_begin_search (
  NuvashaLauncherContentBrowserModel *model,
  gboolean                            append);
gboolean nuvashalauncher_content_browser_model_finish_page (
  NuvashaLauncherContentBrowserModel *model,
  guint64                             total_hits);
gboolean nuvashalauncher_content_browser_model_fail_page (
  NuvashaLauncherContentBrowserModel *model);
void nuvashalauncher_content_browser_model_set_project_icon (
  NuvashaLauncherContentBrowserModel *model,
  const char                         *project_id,
  const char                         *icon_url);
void nuvashalauncher_content_browser_model_set_project_title (
  NuvashaLauncherContentBrowserModel *model,
  const char                         *project_id,
  const char                         *title);
const NuvashaLauncherCatalogProject *nuvashalauncher_content_browser_model_accept_project (
  NuvashaLauncherContentBrowserModel *model,
  NuvashaLauncherCatalogProject     *project);
void nuvashalauncher_content_browser_model_advance_offset (
  NuvashaLauncherContentBrowserModel *model,
  guint                               shown);
gboolean nuvashalauncher_content_browser_model_has_more (
  const NuvashaLauncherContentBrowserModel *model);
void nuvashalauncher_content_browser_model_set_query (
  NuvashaLauncherContentBrowserModel *model,
  const char                         *query);

G_END_DECLS

#endif /* NUVASHALAUNCHER_CONTENT_BROWSER_MODEL_H */
