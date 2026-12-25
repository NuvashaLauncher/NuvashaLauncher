/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_MAIN_WINDOW_PRIVATE_H
#define NUVASHALAUNCHER_MAIN_WINDOW_PRIVATE_H

#include "main-window.h"
#include "main-window-model.h"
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
    AdwViewStack *stack; /* loading, empty state, or instance list */
    AdwToolbarView *toolbar;
    AdwHeaderBar *header;
    AdwToastOverlay *toast_overlay;
    GtkListView *instances;
  } ui;

  /* Active downloads shown next to the "+" menu. */
  struct {
    GtkMenuButton *button; /* around the spinner */
    GtkPopover *popover;
    AdwSpinner *spinner;
    GtkImage *icon;        /* icon beside the spinner */
    GtkBox *list;          /* the box inside the dropdown */
    GHashTable *rows;    /* NuvashaLauncherDownload* -> DownloadRow* */
  } downloads;
};


void refresh_downloads (NuvashaLauncherMainWindow *self);
void on_downloads_changed (NuvashaLauncherDownloads *downloads, gpointer user_data);
void on_downloads_popover_show (GtkWidget *popover, gpointer user_data);
void on_downloads_popover_closed (GtkWidget *popover, gpointer user_data);
void nuvashalauncher_main_window_build_ui (NuvashaLauncherMainWindow *self);
void download_row_free (gpointer data);
NuvashaLauncher *window_launcher (NuvashaLauncherMainWindow *self, const char *instance_id);
void update_visible_page (NuvashaLauncherMainWindow *self);
void nuvashalauncher_main_window_show_crash_logs (NuvashaLauncherMainWindow *self,
                                          NuvashaLauncher *launcher);
GtkListItemFactory *create_instance_row_factory (NuvashaLauncherMainWindow *self);
void nuvashalauncher_instance_icon_cache_clear (void);
void on_instance_list_activate (GtkListView *list, guint position,
                                gpointer user_data);
void on_instances_changed (GListModel *model, guint position, guint removed, guint added,
                           NuvashaLauncherMainWindow *self);
void open_instance_dialog (NuvashaLauncherMainWindow *self, NuvashaLauncherInstance *instance);
GMenu *create_add_menu (void);
GMenu *create_app_menu (void);
AdwDialog *main_window_create_settings_dialog (NuvashaLauncherMainWindow *self);
void set_menu_item_tooltip (GtkWidget *root, const char *label_text,
                            const char *tooltip);
extern const GActionEntry window_entries[];
extern const guint window_entries_count;

#endif /* NUVASHALAUNCHER_MAIN_WINDOW_PRIVATE_H */
