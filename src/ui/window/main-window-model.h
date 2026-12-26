/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_MAIN_WINDOW_MODEL_H
#define NUVASHALAUNCHER_MAIN_WINDOW_MODEL_H

#include "accounts/accounts.h"
#include "download/download.h"
#include "instance/instance-manager.h"
#include "launcher/launcher.h"
#include "app/context.h"
#include "util/settings.h"

G_BEGIN_DECLS

#define NUVASHALAUNCHER_TYPE_MAIN_WINDOW_MODEL (nuvashalauncher_main_window_model_get_type ())
G_DECLARE_FINAL_TYPE (NuvashaLauncherMainWindowModel, nuvashalauncher_main_window_model,
                      NUVASHALAUNCHER, MAIN_WINDOW_MODEL, GObject)

typedef void (*NuvashaLauncherMainWindowModelLauncherStateFunc) (
  NuvashaLauncher            *launcher,
  NuvashaLauncherLaunchState  state,
  const char                 *detail,
  gpointer                    user_data);

NuvashaLauncherMainWindowModel *nuvashalauncher_main_window_model_new (void);
NuvashaLauncherMainWindowModel *nuvashalauncher_main_window_model_ref (
  NuvashaLauncherMainWindowModel *model);
void nuvashalauncher_main_window_model_unref (NuvashaLauncherMainWindowModel *model);
void nuvashalauncher_main_window_model_set_manager (
  NuvashaLauncherMainWindowModel *model,
  NuvashaLauncherInstanceManager *manager);
void nuvashalauncher_main_window_model_free (NuvashaLauncherMainWindowModel *model);
gboolean nuvashalauncher_main_window_model_has_active_launch (NuvashaLauncherMainWindowModel *model);
gboolean nuvashalauncher_main_window_model_has_background_work (NuvashaLauncherMainWindowModel *model);
void nuvashalauncher_main_window_model_set_launcher_state_callback (
  NuvashaLauncherMainWindowModel                  *model,
  NuvashaLauncherMainWindowModelLauncherStateFunc  callback,
  gpointer                                         user_data);
NuvashaLauncher *nuvashalauncher_main_window_model_get_or_create_launcher (
  NuvashaLauncherMainWindowModel *model,
  const char                     *instance_id,
  gboolean                       *created);
void nuvashalauncher_main_window_model_drop_removed_launchers (
  NuvashaLauncherMainWindowModel *model);
gboolean nuvashalauncher_main_window_model_launch_instance_with_options (
  NuvashaLauncherMainWindowModel *model,
  const char                     *instance_id,
  const char                     *account_id,
  const char                     *world_name,
  const char                     *server_address,
  GError                        **error);
gboolean nuvashalauncher_main_window_model_launch_instance_full (
  NuvashaLauncherMainWindowModel *model,
  const char                     *instance_id,
  const char                     *account_id,
  gboolean                        offline,
  const char                     *offline_username,
  const char                     *world_name,
  const char                     *server_address,
  GError                        **error);

struct _NuvashaLauncherMainWindowModel
{
  GObject parent_instance;
  NuvashaLauncherContext *context;
  NuvashaLauncherInstanceManager *manager;
  NuvashaLauncherDownloadService *download_service;
  NuvashaLauncherSettings *settings;
  NuvashaLauncherAccounts *accounts;
  GHashTable *launchers;
  NuvashaLauncherMainWindowModelLauncherStateFunc launcher_state_callback;
  gpointer launcher_state_user_data;
  gboolean cache_pruned;
  gboolean accounts_loaded;
};

G_END_DECLS

#endif /* NUVASHALAUNCHER_MAIN_WINDOW_MODEL_H */
