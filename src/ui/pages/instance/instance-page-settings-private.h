/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_INSTANCE_PAGE_SETTINGS_PRIVATE_H
#define NUVASHALAUNCHER_INSTANCE_PAGE_SETTINGS_PRIVATE_H

#include "instance-page-private.h"

G_BEGIN_DECLS

typedef struct {
  NuvashaLauncherInstancePage *page;
  AdwSpinRow *width_row;
  AdwSpinRow *height_row;
  AdwSwitchRow *fullscreen_row;
  gboolean syncing;
} WindowOverrideControls;

typedef struct {
  NuvashaLauncherInstancePage *page;
  AdwSwitchRow *gpu_row;
  AdwSwitchRow *gamemode_row;
  AdwSwitchRow *mangohud_row;
  gboolean has_gamemode;
  gboolean has_mangohud;
  gboolean syncing;
} PerformanceOverrideControls;

typedef struct {
  NuvashaLauncherInstancePage *page;
  guint generation;
} VersionWait;

/* instance-page-settings-handlers.c */
void instance_settings_on_name_apply (AdwEntryRow *row, gpointer user_data);
void instance_settings_on_jvm_args_apply (AdwEntryRow *row, gpointer user_data);
void instance_settings_on_memory_changed (GtkAdjustment *adjustment,
                                         gpointer user_data);
void instance_settings_on_min_memory_changed (GtkAdjustment *adjustment,
                                              gpointer user_data);
void instance_settings_on_permgen_changed (GtkAdjustment *adjustment,
                                           gpointer user_data);
void instance_settings_on_account_selected (GObject *object,
                                            GParamSpec *pspec,
                                            gpointer user_data);
void instance_settings_on_window_override_changed (GObject *object, GParamSpec *pspec, gpointer user_data);
void instance_settings_on_performance_override_changed (GObject *object, GParamSpec *pspec, gpointer user_data);
VersionWait *instance_settings_version_wait_new (NuvashaLauncherInstancePage *self, guint generation);
void instance_settings_on_manifest_loaded (GObject *source, GAsyncResult *result, gpointer user_data);
void instance_settings_on_version_selected (GObject *object, GParamSpec *pspec, gpointer user_data);
void instance_settings_on_loader_changed (NuvashaLauncherLoaderRow *row, gpointer user_data);
void instance_settings_java_status_refresh (NuvashaLauncherInstancePage *self);
void instance_settings_on_java_selected (GObject *object, GParamSpec *pspec, gpointer user_data);
void instance_settings_on_java_downloader_open_clicked (GtkButton *button, gpointer user_data);
GtkWidget *instance_settings_path_button (const char *path, GtkLabel **label);
void instance_settings_update_icon_row (NuvashaLauncherInstancePage *self);
void instance_settings_on_change_icon_clicked (GtkButton *button, gpointer user_data);
GtkWidget *instance_settings_button_row (AdwPreferencesGroup *group,
                                         const char *title,
                                         const char *subtitle,
                                         const char *icon_name,
                                         GCallback callback,
                                         gpointer user_data);

G_END_DECLS

#endif /* NUVASHALAUNCHER_INSTANCE_PAGE_SETTINGS_PRIVATE_H */
