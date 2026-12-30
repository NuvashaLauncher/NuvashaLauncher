/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_MAIN_WINDOW_PRIVATE_H
#define NUVASHALAUNCHER_MAIN_WINDOW_PRIVATE_H

#include "main-window.h"
#include "main-window-model.h"
#include "instance-inspector.h"
#include "launcher/launcher.h"
#include "accounts/accounts.h"
#include "download/downloads.h"
#include "util/settings.h"
#include "users/users-popover.h"

struct _NuvashaLauncherMainWindow
{
  AdwApplicationWindow parent_instance;

  NuvashaLauncherMainWindowModel *model;
  GSettings *window_settings;
  GHashTable *instance_dialogs;
  gboolean loading;
  gboolean hidden_for_game;

  /* Core window UI state. */
  struct {
    AdwViewStack *stack; /* loading, empty state, or instance grid */
    AdwHeaderBar *header;
    AdwToolbarView *sidebar_toolbar;
    GtkSeparator *sidebar_separator;
    AdwToastOverlay *toast_overlay;
    AdwBreakpoint *narrow_breakpoint;
    AdwBreakpoint *wide_breakpoint;
    AdwBreakpoint *ultrawide_breakpoint;
    GtkStack *grid_stack;
    GtkSearchEntry *search_entry;
    GtkGridView *instances;
    GtkSingleSelection *selection;
    GtkCustomFilter *filter;
    GPtrArray *filter_signals;
    char *search_needle;
    gboolean narrow_window;
    gboolean wide_grid;
    gboolean ultrawide_grid;
    NuvashaLauncherInstanceInspector *inspector;
  } ui;

  /* Active downloads shown next to the "+" menu. */
  struct {
    GtkMenuButton *button; /* around the spinner */
    GtkPopover *popover;
    AdwSpinner *spinner;
    GtkImage *icon;        /* icon beside the spinner */
    GtkBox *list;          /* the box inside the dropdown */
    GHashTable *rows;      /* NuvashaLauncherDownload* -> DownloadRow* */
  } downloads;
};


void refresh_downloads (NuvashaLauncherMainWindow *self);
void on_downloads_changed (NuvashaLauncherDownloads *downloads, gpointer user_data);
void on_downloads_popover_show (GtkWidget *popover, gpointer user_data);
void on_downloads_popover_closed (GtkWidget *popover, gpointer user_data);
void nuvashalauncher_main_window_build_ui (NuvashaLauncherMainWindow *self);
void sync_inspector_visibility (NuvashaLauncherMainWindow *self, gboolean show_inspector);
NuvashaLauncher *window_launcher (NuvashaLauncherMainWindow *self, const char *instance_id);
void update_visible_page (NuvashaLauncherMainWindow *self);
void sync_grid_columns (NuvashaLauncherMainWindow *self);
void sync_selected_instance_inspector (NuvashaLauncherMainWindow *self);
void nuvashalauncher_main_window_show_crash_logs (NuvashaLauncherMainWindow *self,
                                                  NuvashaLauncher *launcher);
GtkListItemFactory *create_instance_row_factory (NuvashaLauncherMainWindow *self);
void nuvashalauncher_instance_icon_cache_clear (void);
void nuvashalauncher_load_instance_icon (GtkImage                 *image,
                                    NuvashaLauncherInstance *instance,
                                    int                       size,
                                    gboolean                  force_reload,
                                    GCancellable            **pending);
void on_instance_list_activate (GtkGridView *grid, guint position,
                                gpointer user_data);
void on_instance_selection_changed (GObject *object, GParamSpec *pspec,
                                    gpointer user_data);
void on_instances_changed (GListModel *model, guint position, guint removed, guint added,
                           NuvashaLauncherMainWindow *self);
void open_instance_dialog (NuvashaLauncherMainWindow *self, NuvashaLauncherInstance *instance);
void open_instance_dialog_page (NuvashaLauncherMainWindow *self,
                                NuvashaLauncherInstance   *instance,
                                const char                *page_name);
GMenu *create_add_menu (void);
GMenu *create_app_menu (void);
AdwDialog *main_window_create_settings_dialog (NuvashaLauncherMainWindow *self);
extern const GActionEntry window_entries[];
extern const guint window_entries_count;

#endif /* NUVASHALAUNCHER_MAIN_WINDOW_PRIVATE_H */
