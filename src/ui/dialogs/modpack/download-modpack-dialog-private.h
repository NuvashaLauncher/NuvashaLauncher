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

  /* The cache of one downloaded pack, reused while the dialog lives. */
  char *pack_path;
  gboolean imported;

  /* User selections from the details page. */
  NuvashaLauncherCatalogProject *project;
  NuvashaLauncherCatalogVersion *version;

  NuvashaLauncherModpack *modpack; /* owned, parsed from pack_path */

  /* Browse page widgets. */
  GtkEntry *search_entry;
  GtkDropDown *filter_version_dropdown;
  GtkStringList *filter_version_model;
  NuvashaLauncherTaskScope *version_catalog;
  GtkPopover *filter_popover;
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
  GtkBox *retry_row;          /* inline retry row when a page fails */
  GtkLabel *retry_label;
  AdwStatusPage *error_status; /* the status page of the error state */
  guint offset;
  guint64 total;
  gboolean loading_page;      /* a page is on its way */
  gboolean append;            /* the page being fetched follows the list */
  guint search_generation;   /* rejects answers from older searches */
  GHashTable *seen_ids;       /* project id -> NULL, no duplicate rows */

  /* State for the pack details / version selection. */
  AdwEntryRow *name_entry;

  /* No install page is needed; installation appears in the header and the
   * dialog closes when it starts. */

  /* Pack download shown in the header. Weak: the
     manager owns it, and the pointer goes NULL when it is let go. It is
     the same entry for both phases, the compressed pack and the extract. */
  NuvashaLauncherDownload *pack_download;

  /* Operation being retried after an error. */
  gboolean fail_is_install;

  /* Set when closed. Installation continues, but pack downloads are
   * cancelled and callbacks must not access widgets. */
  gboolean closed;

  /* Optional-file switches and their corresponding files. Reset on each
   * visit. */
  GPtrArray *opt_switch_rows; /* AdwSwitchRow*/
  GPtrArray *opt_files;       /* borrowed/self counterpart list */


  /* The running parts. */
  GCancellable *search; /* kills an in-flight search */
  GCancellable *fetch;  /* kills a version fetch, the pack get and install */
  guint debounce;
  guint import_idle;
  NuvashaLauncherTaskScope *scope;
  GPtrArray *hits;

  char *directory;     /* where the instance goes, NULL for the default */
  char *instance_name; /* name entered on the details page */
  char *icon_url;      /* URL of the project icon, NULL when it has none */
  char *icon_path;     /* the fetched icon of the pack, NULL when it has
                          none; the new instance is given it */

  GtkActionBar *selection_bar;
  GtkLabel *selection_label;
  GtkButton *selection_button;
  GHashTable *selected_projects;
  AdwDialog *version_picker;
};


void operation_done (gpointer user_data);
void details_watch (gpointer field, GtkWidget *widget);
void modpack_load_categories (NuvashaLauncherDownloadModpackDialog *self);
void build_browse_page (NuvashaLauncherDownloadModpackDialog *, gboolean start_search);
void modpack_dialog_install_batch (NuvashaLauncherDownloadModpackDialog *self,
                                  GPtrArray *projects);
void modpack_dialog_clear_selection (NuvashaLauncherDownloadModpackDialog *self);
void modpack_choose_version (NuvashaLauncherDownloadModpackDialog *,
                             NuvashaLauncherCatalogProject *);
GtkWidget *build_error_page (NuvashaLauncherDownloadModpackDialog *, const char *,
                             const char *, GCallback, GCallback);
void push_failure (NuvashaLauncherDownloadModpackDialog *, const char *, const GError *, GCallback);
void push_error (NuvashaLauncherDownloadModpackDialog *, const char *, const char *,
                 GCallback);
void dialog_details_show_again (NuvashaLauncherDownloadModpackDialog *);
void on_pack_parsed (GObject *, GAsyncResult *, gpointer);

typedef void (*ModpackInstallFinishedFunc) (gboolean success, gpointer user_data);

void start_modpack_direct_install (NuvashaLauncherDownloadModpackDialog *self,
                                   NuvashaLauncherCatalogProject *project,
                                   NuvashaLauncherCatalogVersion *version,
                                   ModpackInstallFinishedFunc on_finished,
                                   gpointer user_data,
                                   GDestroyNotify destroy_data);
void start_modpack_direct_install_with_manager (NuvashaLauncherInstanceManager *manager,
                                                NuvashaLauncherCatalogProject *project,
                                                NuvashaLauncherCatalogVersion *version,
                                                ModpackInstallFinishedFunc on_finished,
                                                gpointer user_data,
                                                GDestroyNotify destroy_data);
gboolean dialog_start_features (NuvashaLauncherDownloadModpackDialog *);
void start_install (NuvashaLauncherDownloadModpackDialog *);
void remove_pack_file (NuvashaLauncherDownloadModpackDialog *);
void on_error_back (GtkButton *, gpointer);
void on_error_retry_fetch (GtkButton *, gpointer);
void on_error_retry_install (GtkButton *, gpointer);
typedef struct {
  NuvashaLauncherInstanceManager *manager;
  NuvashaLauncherInstance *instance;
  NuvashaLauncherTaskScope *scope;
} ModpackInstallIconData;

char *modpack_install_create_private_temp_path (GError **error);
char *modpack_install_unique_instance_name (NuvashaLauncherInstanceManager *manager,
                                            const char                     *base_name);
void modpack_install_on_icon_finished (GObject      *source,
                                       GAsyncResult *result,
                                       gpointer      user_data);

#endif
