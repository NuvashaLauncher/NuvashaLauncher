/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_INSTANCE_PAGE_PRIVATE_H
#define NUVASHALAUNCHER_INSTANCE_PAGE_PRIVATE_H

#include "instance-page.h"
#include "content/content-catalog.h"
#include "widgets/java-row.h"
#include "widgets/loader-row.h"
#include "pages/logs-page.h"
#include "download/download.h"
#include "download/downloads.h"
#include "widgets/ui-feedback.h"

void instance_page_show_error (NuvashaLauncherInstancePage *self, const GError *error);

struct _NuvashaLauncherInstancePage
{
  GtkBox parent_instance;

  NuvashaLauncherInstanceManager *manager;
  NuvashaLauncherInstance *instance;
  NuvashaLauncherSettings *settings;
  NuvashaLauncher *launcher;
  gboolean export_include_transient;
  NuvashaLauncherTaskScope *scope;

  /* Borrowed from the widget tree of the page. Cleared in dispose(),
   * because the tree can go away while a running operation still keeps
   * this page alive. */
  AdwToastOverlay *toast_overlay;
  AdwActionRow *icon_row;
  GtkLabel *icon_path_label; /* the icon path inside the chooser button */
  AdwViewStack *stack; /* the view stack holding the pages of the instance */
  AdwNavigationView *navigation;
  AdwOverlaySplitView *split_view;
  GtkButton *show_sidebar_button;
  GtkButton *hide_sidebar_button;
  AdwHeaderBar *content_header;
  AdwDialog *modpack_picker;
  GtkToggleButton *sidebar_search_button;
  gboolean syncing_search_button;
  GtkWidget *attached_header_page;
  GtkListBox *sidebar_list;
  GtkListBox *stats_list; /* the Stats row, pinned under the sidebar */
  gboolean syncing_sidebar;

  /* Directory chooser and move-progress spinner. */
  AdwActionRow *directory_row;
  GtkButton *directory_change;
  GtkLabel *directory_path_label; /* the path inside the chooser button */
  AdwSpinner *directory_spinner;

  /* Java picker and required major version. */
  NuvashaLauncherJavaRow *java_row;
  GtkAdjustment *min_memory_adjustment;
  GtkWidget *permgen_row;
  AdwComboRow *account_row;
  gboolean account_row_syncing;
  int required_java;

  /* The manifest and version-document reads the Java warning is built
     from. One at a time: a new version picked stops the last read. */
  NuvashaLauncherTaskScope *versions_operation;
  guint versions_generation;
  NuvashaLauncherDownload *export_download;
  NuvashaLauncherTaskScope *export_operation;
  char *export_name;
  char *export_summary;
  char *export_version;
  gboolean export_as_zip;
  gboolean export_chooser_pending;

  /* Loader controls and current persisted values for rollback. */
  GtkWidget *minecraft_version_row;
  NuvashaLauncherLoaderRow *loader_row;
  AdwExpanderRow *patches_row;
  GPtrArray *patch_child_rows;
  NuvashaLauncherLoader loader;
  char *loader_version;
};

char *instance_string (NuvashaLauncherInstance *instance, const char *property);
GtkWidget *instance_page_dialog_parent (NuvashaLauncherInstancePage *self);
void instance_page_reload_pack_components (NuvashaLauncherInstancePage *self);
void rebuild_content_pages (NuvashaLauncherInstancePage *self);
void invalidate_directory_dependent_tabs (NuvashaLauncherInstancePage *self);
GtkWidget *instance_page_modpack_action_new (NuvashaLauncherInstancePage *self);
GtkWidget *create_settings_page (NuvashaLauncherInstancePage *self);
GtkWidget *create_stats_page (NuvashaLauncherInstancePage *self);
gboolean nuvashalauncher_settings_page_has_search (GtkWidget *widget);
gboolean nuvashalauncher_settings_page_is_search_visible (GtkWidget *widget);
void nuvashalauncher_settings_page_set_search_visible (GtkWidget *widget, gboolean visible);
void nuvashalauncher_settings_page_attach_header (GtkWidget *widget, AdwHeaderBar *header);
void nuvashalauncher_settings_page_detach_header (GtkWidget *widget, AdwHeaderBar *header);
gpointer nuvashalauncher_preferences_search_attach (AdwPreferencesPage *page);
gpointer nuvashalauncher_preferences_search_add_group (gpointer search, AdwPreferencesGroup *group);
void nuvashalauncher_preferences_search_add_row (gpointer group, GtkWidget *row);
void instance_page_show_toast (NuvashaLauncherInstancePage *self, const char *message);
void update_directory_row (NuvashaLauncherInstancePage *self);
void on_change_directory_clicked (GtkButton *, gpointer);
void on_duplicate_clicked (GtkButton *, gpointer);
void on_launch_offline_clicked (GtkButton *, gpointer);
void on_create_shortcut_clicked (GtkButton *, gpointer);
void on_open_folder_clicked (GtkButton *, gpointer);
void on_export_clicked (GtkButton *, gpointer);
void on_delete_clicked (GtkButton *, gpointer);
void instance_page_report_chooser_error (NuvashaLauncherInstancePage *self, GError *error);
int instance_page_lock_modpack_update (NuvashaLauncherInstancePage *page,
                                       const NuvashaLauncherCatalogFile *file);
void instance_page_start_cf_modpack_update (NuvashaLauncherInstancePage   *page,
                                            const char                    *project_id,
                                            NuvashaLauncherCatalogVersion *version);

#endif
