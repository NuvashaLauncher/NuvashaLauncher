/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* NuvashaLauncherMainWindow: the one window of the launcher. It shows the instances
 * of its NuvashaLauncherInstanceManager and holds the header bar actions. */

#ifndef NUVASHALAUNCHER_MAIN_WINDOW_H
#define NUVASHALAUNCHER_MAIN_WINDOW_H

#include <adwaita.h>

#include "instance/instance-manager.h"
#include "window/main-window-model.h"

G_BEGIN_DECLS

#define NUVASHALAUNCHER_TYPE_MAIN_WINDOW (nuvashalauncher_main_window_get_type ())

G_DECLARE_FINAL_TYPE (NuvashaLauncherMainWindow, nuvashalauncher_main_window, NUVASHALAUNCHER, MAIN_WINDOW,
                      AdwApplicationWindow)

/* Shows the instances of @manager and follows the manager's store. The
 * window takes its own reference on @manager until it is destroyed. */
NuvashaLauncherMainWindow *nuvashalauncher_main_window_new (AdwApplication      *application,
                                    NuvashaLauncherInstanceManager *manager);

/* Creates a main window bound to an existing session @model so closing the
 * window can destroy the widget tree while background launches and transfers
 * continue in @model. */
NuvashaLauncherMainWindow *nuvashalauncher_main_window_new_with_model (
  AdwApplication                 *application,
  NuvashaLauncherMainWindowModel *model);

/* Presents crash logs and/or error toasts on @self for a launcher state change. */
void nuvashalauncher_main_window_handle_launcher_state (
  NuvashaLauncherMainWindow  *self,
  NuvashaLauncher            *launcher,
  NuvashaLauncherLaunchState  state,
  const char                 *detail);

/* Starts an instance by its stable ID without presenting the window. */
gboolean nuvashalauncher_main_window_launch_instance_with_options (NuvashaLauncherMainWindow *self,
                                                          const char *instance_id,
                                                          const char *account_id,
                                                          const char *world_name,
                                                          const char *server_address,
                                                          GError **error);

/* Starts the normal import flow for a local .mrpack file. */
void nuvashalauncher_main_window_import_file (NuvashaLauncherMainWindow *self,
                                      const char *path);

void nuvashalauncher_main_window_set_loading (NuvashaLauncherMainWindow *self,
                                              gboolean                   loading);

gboolean nuvashalauncher_main_window_has_active_launch (NuvashaLauncherMainWindow *self);

G_END_DECLS

#endif /* NUVASHALAUNCHER_MAIN_WINDOW_H */
