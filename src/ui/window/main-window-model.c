/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "main-window-model.h"

#include "accounts/skin-service.h"
#include "download/download.h"
#include "download/downloads.h"
#include "launcher/launcher.h"

G_DEFINE_FINAL_TYPE (NuvashaLauncherMainWindowModel, nuvashalauncher_main_window_model, G_TYPE_OBJECT)

enum {
  SIGNAL_ACCOUNTS_LOADED,
  N_SIGNALS
};

static guint model_signals[N_SIGNALS];

static void
nuvashalauncher_main_window_model_dispose (GObject *object)
{
  NuvashaLauncherMainWindowModel *model = NUVASHALAUNCHER_MAIN_WINDOW_MODEL (object);

  model->launcher_state_callback = NULL;
  model->launcher_state_user_data = NULL;
  g_clear_pointer (&model->launchers, g_hash_table_unref);

  if (model->download_service != NULL)
    {
      nuvashalauncher_download_service_cancel_queued (model->download_service);
      model->download_service = NULL;
    }
  model->manager = NULL;
  model->settings = NULL;
  model->accounts = NULL;
  g_clear_object (&model->context);

  G_OBJECT_CLASS (nuvashalauncher_main_window_model_parent_class)->dispose (object);
}

static void
nuvashalauncher_main_window_model_class_init (NuvashaLauncherMainWindowModelClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);

  object_class->dispose = nuvashalauncher_main_window_model_dispose;

  model_signals[SIGNAL_ACCOUNTS_LOADED] = g_signal_new (
    "accounts-loaded",
    G_TYPE_FROM_CLASS (klass),
    G_SIGNAL_RUN_LAST,
    0, NULL, NULL, NULL,
    G_TYPE_NONE, 0);
}

static void
nuvashalauncher_main_window_model_init (NuvashaLauncherMainWindowModel *self G_GNUC_UNUSED)
{
}

/* Tracks launch count, play time, last session, and crashes on @instance. */
static void
track_play_time (NuvashaLauncherMainWindowModel *model,
                 NuvashaLauncher                *launcher,
                 NuvashaLauncherLaunchState      state)
{
  NuvashaLauncherInstance *instance = nuvashalauncher_launcher_get_instance (launcher);

  if (model->manager == NULL)
    return;

  if (state == NUVASHALAUNCHER_LAUNCH_RUNNING)
    {
      if (g_object_get_data (G_OBJECT (launcher), "nuvashalauncher-play-start") == NULL)
        {
          g_object_set_data_full (G_OBJECT (launcher), "nuvashalauncher-play-start",
                                  g_memdup2 (&(gint64) { g_get_monotonic_time () },
                                             sizeof (gint64)), g_free);
          if (instance != NULL)
            nuvashalauncher_instance_manager_record_launch (
              model->manager, instance, NULL);
        }
    }
  else if (!nuvashalauncher_launch_state_is_busy (state))
    {
      g_autofree gint64 *start = g_object_steal_data (
        G_OBJECT (launcher), "nuvashalauncher-play-start");
      gboolean crashed = (state == NUVASHALAUNCHER_LAUNCH_CRASHED);

      if (instance != NULL && (start != NULL || crashed))
        {
          guint64 elapsed = start != NULL
            ? (guint64) ((g_get_monotonic_time () - *start) / G_USEC_PER_SEC)
            : 0;
          nuvashalauncher_instance_manager_finish_session (
            model->manager, instance, elapsed, crashed, NULL);
        }
    }
}

static void
on_model_launcher_state (NuvashaLauncher            *launcher,
                         NuvashaLauncherLaunchState  state,
                         const char                 *detail,
                         gpointer                    user_data)
{
  NuvashaLauncherMainWindowModel *model = user_data;

  track_play_time (model, launcher, state);

  if (model->launcher_state_callback != NULL)
    model->launcher_state_callback (launcher, state, detail,
                                    model->launcher_state_user_data);
}

static void
on_model_accounts_loaded (GObject      *source,
                          GAsyncResult *result,
                          gpointer      user_data)
{
  NuvashaLauncherMainWindowModel *model = user_data;

  if (nuvashalauncher_accounts_load_finish (NUVASHALAUNCHER_ACCOUNTS (source), result, NULL))
    nuvashalauncher_accounts_start_refresh_timer (model->accounts);
  model->accounts_loaded = TRUE;
  g_signal_emit (model, model_signals[SIGNAL_ACCOUNTS_LOADED], 0);
  nuvashalauncher_main_window_model_unref (model);
}

NuvashaLauncherMainWindowModel *
nuvashalauncher_main_window_model_new (void)
{
  NuvashaLauncherMainWindowModel *model =
    g_object_new (NUVASHALAUNCHER_TYPE_MAIN_WINDOW_MODEL, NULL);

  model->context = nuvashalauncher_context_new ();
  nuvashalauncher_context_set_instances (model->context, NULL);
  model->settings = nuvashalauncher_context_get_settings (model->context);
  model->download_service = nuvashalauncher_context_get_download_service (model->context);
  model->accounts = nuvashalauncher_context_get_accounts (model->context);
  model->manager = NULL;
  nuvashalauncher_accounts_load_async (
    model->accounts, NULL, on_model_accounts_loaded,
    g_object_ref (model));
  model->launchers = g_hash_table_new_full (g_str_hash, g_str_equal, g_free,
                                            g_object_unref);

  return model;
}

NuvashaLauncherMainWindowModel *
nuvashalauncher_main_window_model_ref (NuvashaLauncherMainWindowModel *model)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_MAIN_WINDOW_MODEL (model), NULL);

  return g_object_ref (model);
}

void
nuvashalauncher_main_window_model_unref (NuvashaLauncherMainWindowModel *model)
{
  if (model == NULL)
    return;

  g_object_unref (model);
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
  nuvashalauncher_main_window_model_unref (model);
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

gboolean
nuvashalauncher_main_window_model_has_background_work (NuvashaLauncherMainWindowModel *model)
{
  if (nuvashalauncher_downloads_count () > 0)
    return TRUE;

  if (nuvashalauncher_skin_service_background_work_active ())
    return TRUE;

  if (model != NULL && model->accounts != NULL &&
      nuvashalauncher_accounts_has_pending_writes (model->accounts))
    return TRUE;

  if (model != NULL && model->manager != NULL &&
      nuvashalauncher_instance_manager_has_pending_saves (model->manager))
    return TRUE;

  return nuvashalauncher_main_window_model_has_active_launch (model);
}

void
nuvashalauncher_main_window_model_set_launcher_state_callback (
  NuvashaLauncherMainWindowModel                  *model,
  NuvashaLauncherMainWindowModelLauncherStateFunc  callback,
  gpointer                                         user_data)
{
  g_return_if_fail (model != NULL);

  model->launcher_state_callback = callback;
  model->launcher_state_user_data = user_data;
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
  g_signal_connect_object (launcher, "state",
                           G_CALLBACK (on_model_launcher_state), model, 0);
  g_hash_table_insert (model->launchers, g_strdup (instance_id), launcher);

  if (created != NULL)
    *created = TRUE;

  return launcher;
}

void
nuvashalauncher_main_window_model_drop_removed_launchers (NuvashaLauncherMainWindowModel *model)
{
  GHashTableIter iter;
  gpointer key = NULL;
  gpointer value = NULL;

  if (model == NULL || model->launchers == NULL || model->manager == NULL)
    return;

  g_hash_table_iter_init (&iter, model->launchers);
  while (g_hash_table_iter_next (&iter, &key, &value))
    {
      NuvashaLauncher *launcher = NUVASHALAUNCHER_LAUNCHER (value);

      if (nuvashalauncher_instance_manager_get_by_id (model->manager, (const char *) key)
            != NULL)
        continue;

      g_signal_handlers_disconnect_by_data (launcher, model);
      nuvashalauncher_launcher_stop (launcher);
      g_hash_table_iter_remove (&iter);
    }
}

gboolean
nuvashalauncher_main_window_model_launch_instance_full (
  NuvashaLauncherMainWindowModel *model,
  const char                     *instance_id,
  const char                     *account_id,
  gboolean                        offline,
  const char                     *offline_username,
  const char                     *world_name,
  const char                     *server_address,
  GError                        **error)
{
  NuvashaLauncherInstance *instance;
  NuvashaLauncher *launcher;

  g_return_val_if_fail (model != NULL, FALSE);
  g_return_val_if_fail (model->manager != NULL, FALSE);
  g_return_val_if_fail (instance_id != NULL && *instance_id != '\0', FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  instance = nuvashalauncher_instance_manager_find (model->manager,
                                                    instance_id, error);
  if (instance == NULL)
    return FALSE;

  if (nuvashalauncher_instance_is_updating_modpack (instance))
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_BUSY,
                           "the instance is updating its modpack");
      return FALSE;
    }

  launcher = nuvashalauncher_main_window_model_get_or_create_launcher (
    model, nuvashalauncher_instance_get_id (instance), NULL);
  if (launcher == NULL)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                           "the instance launcher could not be created");
      return FALSE;
    }

  if (offline || offline_username != NULL)
    {
      g_autofree char *trimmed = offline_username != NULL ? g_strdup (offline_username) : NULL;
      if (trimmed != NULL)
        g_strstrip (trimmed);
      const char *uname = (trimmed != NULL && trimmed[0] != '\0')
        ? trimmed : NUVASHALAUNCHER_LAUNCH_OFFLINE_NAME;
      nuvashalauncher_launcher_set_offline_username (launcher, uname);
    }
  else if (account_id != NULL &&
           !nuvashalauncher_launcher_set_account (launcher, account_id, error))
    return FALSE;

  if (nuvashalauncher_launch_state_is_busy (nuvashalauncher_launcher_get_state (launcher)))
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_BUSY,
                   "instance \"%s\" is already running", instance_id);
      return FALSE;
    }

  if (world_name != NULL || server_address != NULL)
    nuvashalauncher_launcher_set_quick_play (launcher, world_name, server_address);

  nuvashalauncher_launcher_start (launcher);
  return TRUE;
}

gboolean
nuvashalauncher_main_window_model_launch_instance_with_options (
  NuvashaLauncherMainWindowModel *model,
  const char                     *instance_id,
  const char                     *account_id,
  const char                     *world_name,
  const char                     *server_address,
  GError                        **error)
{
  return nuvashalauncher_main_window_model_launch_instance_full (
    model, instance_id, account_id, FALSE, NULL, world_name, server_address, error);
}
