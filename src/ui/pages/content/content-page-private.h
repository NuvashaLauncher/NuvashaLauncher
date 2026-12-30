/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_CONTENT_PAGE_PRIVATE_H
#define NUVASHALAUNCHER_CONTENT_PAGE_PRIVATE_H

#include "content-page.h"
#include "widgets/ui-feedback.h"
#include "content/content-browser-model.h"
#include "content/content-install-model.h"

typedef struct {
  NuvashaLauncherContentPage *page; /* weak */

  /* The operation this watch was made for, when the caller started one.
     Released with the watch, so the answer never outlives its handle. */
  NuvashaLauncherTaskScope *operation;
  guint64 generation;
} PageWatch;

typedef struct {
  NuvashaLauncherCatalogVersion *version; /* the newer version, owned */
  char *title;
  char *path;
  gboolean disabled;
} ContentUpdateItem;

void update_batch_next (NuvashaLauncherContentPage *self);
void plan_stopped (NuvashaLauncherContentPage *self);
void nuvashalauncher_content_page_start_update_batch (NuvashaLauncherContentPage *self,
                                                      GPtrArray *items);
void nuvashalauncher_content_page_update_failed (NuvashaLauncherContentPage *self,
                                                 gboolean reload);

PageWatch *page_watch_new (NuvashaLauncherContentPage *self);
void page_watch_free (PageWatch *watch);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (PageWatch, page_watch_free)
void installed_filter_rows (NuvashaLauncherContentPage *self);
void persist_identified_file (NuvashaLauncherContentPage *self,
                              NuvashaLauncherContentFile *file);
void queue_persist_identified_file (NuvashaLauncherContentPage *self,
                                    NuvashaLauncherContentFile *file);
void flush_dirty_index_files (NuvashaLauncherContentPage *self);
char *description_line (const char *text, guint max_sentences);
void reload_installed (NuvashaLauncherContentPage *self);
void rescan_installed (NuvashaLauncherContentPage *self);
gboolean content_page_can_edit (NuvashaLauncherContentPage *self);

struct _NuvashaLauncherContentPage
{
  GtkBox parent_instance;

  NuvashaLauncher *world_launcher;
  NuvashaLauncherInstance *instance; /* own reference */
  NuvashaLauncherContentType type;
  char *minecraft_version;
  char *loader; /* NULL for the content that needs none */
  char *base_directory; /* override directory for the content page */
  char *folder; /* the folder of the instance this content lives in */

  /* Borrowed widget-tree references; cleared in dispose() before async
   * callbacks can use them. */
  AdwStatusPage *no_loader_status;
  AdwToastOverlay *toasts;
  AdwBanner *banner; /* failure message */
  AdwViewStack *stack;

  /* Toolbar containing the active list actions and view switcher. */
  GtkBox *bar;
  GtkBox *bar_spacer; /* expands between actions and switcher */
  GtkBox *switcher;
  AdwHeaderBar *header_bar;
  gboolean compact_header;
  GtkStack *search_stack;
  GtkToggleButton *switcher_installed; /* the Installed button of the pair */
  GtkToggleButton *switcher_browse;    /* the Browse button of the pair */
  struct {
    GtkWidget *search_bar;
    GtkEntry *search_entry;
    GtkButton *search_button;
    GtkListView *list_view;
    GListStore *store;
    GtkCustomFilter *filter;
    GtkFilterListModel *filter_model;
    GtkScrolledWindow *scroller;
    AdwStatusPage *status;
    AdwSpinner *loading;
    GtkPopover *actions_popover;
    GSimpleActionGroup *actions; /* owned by the popover */
    GPtrArray *files;     /* NuvashaLauncherContentFile* */
    GHashTable *items;    /* path -> ContentFileRowItem* (owned by store) */
    char *search_needle;
    GCancellable *scan;
    GFileMonitor *folder_monitor;
    GFileMonitor *parent_monitor;
    guint folder_refresh_source;
    guint64 scan_generation;
    gboolean loaded;
    gboolean identifying;
    guint index_flush_source;
    GtkWidget *sidebar_spinner; /* weak, owned by the sidebar row */
    gpointer update_run;
    GCancellable *update_cancellable;
  } installed;

  NuvashaLauncherContentInstallModel *install_model;

  struct {
    GtkListView *list_view;
    GListStore *store;
    GtkScrolledWindow *results_scroller;
    AdwStatusPage *results_status;
    AdwSpinner *results_loading;
    GtkEntry *search_entry;
    GtkWidget *search_bar;
    GtkBox *filter_box;
    GtkPopover *filter_popover;
    GtkBox *retry_row;    /* inline retry row when a page fails */
    GtkLabel *retry_label;

    NuvashaLauncherContentBrowserModel *model;
    GtkActionBar *selection_bar;
    GtkLabel *selection_label;
    GtkButton *selection_button;
    GHashTable *selected_projects;
    GPtrArray *loaders;
    char *sort;
    gboolean use_curseforge;
    gboolean filter_dirty;
    guint64 search_generation;
    AdwDialog *version_picker;
  } browse;
};

GtkListView *nuvashalauncher_content_page_create_browse_list_view (
  NuvashaLauncherContentPage *self);
GtkListView *nuvashalauncher_content_page_create_installed_list_view (
  NuvashaLauncherContentPage *self);
void nuvashalauncher_content_page_clear_installed_items (
  NuvashaLauncherContentPage *self);
void nuvashalauncher_content_page_populate_installed_items (
  NuvashaLauncherContentPage *self);
void nuvashalauncher_content_page_remove_installed_item (
  NuvashaLauncherContentPage *self, const char *path);
void nuvashalauncher_content_page_refresh_file (
  NuvashaLauncherContentPage *self, NuvashaLauncherContentFile *file);

/* Internal page-construction callbacks shared with the UI module. */
void nuvashalauncher_content_page_build_installed (NuvashaLauncherContentPage *self);
void nuvashalauncher_content_page_set_installed_search_visible (
  NuvashaLauncherContentPage *self, gboolean visible);
void nuvashalauncher_content_page_build_browse (NuvashaLauncherContentPage *self);
void nuvashalauncher_content_page_build_actions (NuvashaLauncherContentPage *self);
void nuvashalauncher_content_page_build_bar (NuvashaLauncherContentPage *self);
void nuvashalauncher_content_page_sync_toolbar (NuvashaLauncherContentPage *self);
void nuvashalauncher_content_page_on_batch_install_clicked (GtkButton *button,
                                                            gpointer user_data);
void nuvashalauncher_content_page_clear_selection (NuvashaLauncherContentPage *self);
void nuvashalauncher_content_page_start_batch_plan (NuvashaLauncherContentPage *self,
                                                    GPtrArray *projects);

void nuvashalauncher_content_page_on_installed_search_changed (GtkEditable *editable,
                                                   gpointer user_data);
void nuvashalauncher_content_page_on_open_folder_clicked (GtkButton *button,
                                              gpointer user_data);
void nuvashalauncher_content_page_on_update_all_clicked (GtkButton *button,
                                                        gpointer user_data);
void nuvashalauncher_content_page_stop_update_check (NuvashaLauncherContentPage *self);
void nuvashalauncher_content_page_on_search_changed (GtkEditable *editable,
                                         gpointer user_data);
gboolean nuvashalauncher_content_page_on_search_key (GtkEventControllerKey *controller,
                                         guint keyval, guint keycode,
                                         GdkModifierType state,
                                         gpointer user_data);
void nuvashalauncher_content_page_on_filter_clicked (GtkWidget *popover,
                                          gpointer user_data);
void nuvashalauncher_content_page_on_retry_page_clicked (GtkButton *button,
                                             gpointer user_data);
void nuvashalauncher_content_page_on_scroll_changed (GtkAdjustment *adjustment,
                                         gpointer user_data);
gboolean nuvashalauncher_content_page_on_content_search_key (GtkEventControllerKey *controller,
                                                 guint keyval, guint keycode,
                                                 GdkModifierType state,
                                                 gpointer user_data);
void nuvashalauncher_content_page_reset_for_tab_switch (NuvashaLauncherContentPage *self);
void nuvashalauncher_content_page_run_search (NuvashaLauncherContentPage *self, gboolean append);
void nuvashalauncher_content_page_on_stack_switched (GObject *stack, GParamSpec *pspec,
                                         gpointer user_data);
void on_banner_dismiss (AdwBanner *banner, gpointer user_data);
void show_toast (NuvashaLauncherContentPage *self, const char *message);
void watch_widget (gpointer field, GtkWidget *widget);
typedef void (*ContentInstallFinishedFunc) (gboolean success, gpointer user_data);

void start_plan_direct (NuvashaLauncherContentPage *self,
                        NuvashaLauncherCatalogVersion *version,
                        const char *title,
                        ContentInstallFinishedFunc on_finished,
                        gpointer user_data,
                        GDestroyNotify destroy_data);
GPtrArray *content_versions_finish (GAsyncResult *result, gboolean use_curseforge, GError **error);
NuvashaLauncherContentFile *installed_project_file (NuvashaLauncherContentPage *self,
                                       const char *project_id);
void remove_duplicate_project_files (NuvashaLauncherContentPage *self,
                                     const char *project_id,
                                     const char *keep_path);
void show_error (NuvashaLauncherContentPage *self, const char *what, GError *error);
char *content_page_base_directory (NuvashaLauncherContentPage *self);
void nuvashalauncher_content_page_choose_version (NuvashaLauncherContentPage *self,
                                                  NuvashaLauncherCatalogProject *project);
const char *version_name_of (NuvashaLauncherCatalogVersion *version);
gboolean nuvashalauncher_content_page_toggle_file (NuvashaLauncherContentPage *self,
                                                   NuvashaLauncherContentFile *file);
gboolean content_is_curseforge_project_id (const char *project_id);
const char *nuvashalauncher_content_page_file_display_name (NuvashaLauncherContentFile *file);
void nuvashalauncher_content_page_delete_file (NuvashaLauncherContentPage *self,
                                               NuvashaLauncherContentFile *file);
GPtrArray *nuvashalauncher_content_page_find_dependents (NuvashaLauncherContentPage *self,
                                                         NuvashaLauncherContentFile *target);
void content_page_add_remote_dependency (GPtrArray **destination, const char *value);
void content_page_request_project_title (NuvashaLauncherContentPage *self,
                                         const char                 *project_id);
void content_page_request_missing_project_titles (NuvashaLauncherContentPage *self,
                                                  GPtrArray                  *project_ids);
void content_page_request_missing_cf_project_titles (NuvashaLauncherContentPage *self,
                                                     GPtrArray                  *mod_ids);
void queue_persist_identified_file (NuvashaLauncherContentPage *self,
                                    NuvashaLauncherContentFile *file);

#endif /* NUVASHALAUNCHER_CONTENT_PAGE_PRIVATE_H */
