/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_DOWNLOAD_MODPACK_DIALOG_PRIVATE_H
#define NUVASHALAUNCHER_DOWNLOAD_MODPACK_DIALOG_PRIVATE_H
#include "widgets/ui-feedback.h"

#include "download-modpack-dialog.h"
#include "download/download.h"
#include "download/downloads.h"
#include "modpack/modpack.h"
#include "modrinth/modrinth.h"

struct _NuvashaLauncherDownloadModpackDialog
{
  AdwDialog parent_instance;

  NuvashaLauncherInstanceManager *manager; /* owned */

  AdwNavigationView *nav;

  /* Browse page widgets. */
  GtkEntry *search_entry;
  GtkDropDown *filter_version_dropdown;
  GtkStringList *filter_version_model;
  NuvashaLauncherTaskScope *version_catalog;
  GPtrArray *filter_versions; /* selected strings */
  GPtrArray *filter_loaders;  /* selected strings */
  GPtrArray *filter_categories; /* selected strings */
  GtkBox *filter_categories_box;
  gboolean categories_loaded;
  gboolean use_curseforge;
  NuvashaLauncherTaskScope *categories_op;
  char *sort;
  AdwStatusPage *results_status;
  AdwViewStack *results_stack; /* one state at a time: loading, results,
                                  empty or error */
  GtkListView *results_list_view;
  GListStore *results_store;
  GtkBox *loading_more;       /* spinner row at the bottom of the list */
  gboolean stale_results;
  GtkBox *retry_row;          /* inline retry row when a page fails */
  GtkLabel *retry_label;
  AdwStatusPage *error_status; /* the status page of the error state */
  guint offset;
  guint64 total;
  gboolean loading_page;      /* a page is on its way */
  gboolean append;            /* the page being fetched follows the list */
  guint search_generation;   /* rejects answers from older searches */
  GHashTable *seen_ids;       /* project id -> NULL, no duplicate rows */

  gboolean closed;
  GCancellable *search; /* kills an in-flight search */
  guint debounce;

  GtkActionBar *selection_bar;
  GtkLabel *selection_label;
  GHashTable *selected_projects;
  AdwDialog *version_picker;
};


void modpack_load_categories (NuvashaLauncherDownloadModpackDialog *self);
void build_browse_page (NuvashaLauncherDownloadModpackDialog *);
void modpack_dialog_install_batch (NuvashaLauncherDownloadModpackDialog *self,
                                  GPtrArray *projects);
void modpack_dialog_clear_selection (NuvashaLauncherDownloadModpackDialog *self);
void modpack_choose_version (NuvashaLauncherDownloadModpackDialog *,
                             NuvashaLauncherCatalogProject *);
void push_failure (NuvashaLauncherDownloadModpackDialog *, const GError *);

typedef void (*ModpackInstallFinishedFunc) (gboolean success, gpointer user_data);

void start_modpack_direct_install_with_manager (NuvashaLauncherInstanceManager *manager,
                                                NuvashaLauncherCatalogProject *project,
                                                NuvashaLauncherCatalogVersion *version,
                                                ModpackInstallFinishedFunc on_finished,
                                                gpointer user_data,
                                                GDestroyNotify destroy_data);
typedef struct {
  NuvashaLauncherInstanceManager *manager;
  NuvashaLauncherInstance *instance;
  NuvashaLauncherTaskScope *scope;
} ModpackInstallIconData;

char *modpack_install_unique_instance_name (NuvashaLauncherInstanceManager *manager,
                                            const char                     *base_name);
void modpack_install_on_icon_finished (GObject      *source,
                                       GAsyncResult *result,
                                       gpointer      user_data);

#endif
