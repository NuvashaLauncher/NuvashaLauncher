/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "main-window-model.h"

#include "download/download.h"
#include "download/downloads.h"
#include "launcher/launcher.h"

NuvashaLauncherMainWindowModel *
nuvashalauncher_main_window_model_new (void)
{
  NuvashaLauncherMainWindowModel *model = g_new0 (NuvashaLauncherMainWindowModel, 1);

  model->context = nuvashalauncher_context_new ();
  nuvashalauncher_context_set_instances (model->context, NULL);
  model->settings = nuvashalauncher_context_get_settings (model->context);
  model->download_service = nuvashalauncher_context_get_download_service (model->context);
  model->accounts = nuvashalauncher_context_get_accounts (model->context);
  model->manager = NULL;
  nuvashalauncher_accounts_load_async (model->accounts, NULL, NULL, NULL);
  model->launchers = g_hash_table_new_full (g_str_hash, g_str_equal, g_free,
                                            g_object_unref);
  model->instance_dialogs = g_hash_table_new_full (
    g_str_hash, g_str_equal, g_free, NULL);

  return model;
}

void
nuvashalauncher_main_window_model_set_manager (NuvashaLauncherMainWindowModel *model,
                                               NuvashaLauncherInstanceManager *manager)
{
  g_return_if_fail (model != NULL);

  nuvashalauncher_context_set_instances (model->context, manager);
  model->manager = nuvashalauncher_context_get_instances (model->context);
}

void
nuvashalauncher_main_window_model_free (NuvashaLauncherMainWindowModel *model)
{
  if (model == NULL)
    return;

  g_clear_pointer (&model->launchers, g_hash_table_unref);
  g_clear_pointer (&model->instance_dialogs, g_hash_table_unref);
  nuvashalauncher_download_service_cancel_queued (model->download_service);
  model->download_service = NULL;
  model->manager = NULL;
  model->settings = NULL;
  model->accounts = NULL;
  g_clear_object (&model->context);
  g_free (model);
}

gboolean
nuvashalauncher_main_window_model_has_active_launch (NuvashaLauncherMainWindowModel *model)
{
  GHashTableIter iter;
  gpointer value = NULL;

  if (model == NULL || model->launchers == NULL)
    return FALSE;

  g_hash_table_iter_init (&iter, model->launchers);
  while (g_hash_table_iter_next (&iter, NULL, &value))
    if (nuvashalauncher_launch_state_is_busy (
          nuvashalauncher_launcher_get_state (NUVASHALAUNCHER_LAUNCHER (value))))
      return TRUE;

  return FALSE;
}

NuvashaLauncher *
nuvashalauncher_main_window_model_get_or_create_launcher (NuvashaLauncherMainWindowModel *model,
                                                          const char                     *instance_id,
                                                          gboolean                       *created)
{
  NuvashaLauncher *launcher = NULL;
  NuvashaLauncherInstance *instance = NULL;

  if (created != NULL)
    *created = FALSE;

  if (model == NULL || instance_id == NULL)
    return NULL;

  launcher = g_hash_table_lookup (model->launchers, instance_id);
  if (launcher != NULL)
    return launcher;

  if (model->manager == NULL)
    return NULL;

  instance = nuvashalauncher_instance_manager_get_by_id (model->manager, instance_id);
  if (instance == NULL)
    return NULL;

  launcher = nuvashalauncher_launcher_new (instance, model->settings, model->accounts);
  g_hash_table_insert (model->launchers, g_strdup (instance_id), launcher);

  if (created != NULL)
    *created = TRUE;

  return launcher;
}
