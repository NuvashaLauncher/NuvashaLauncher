/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* nuvashalauncher prepares and runs one instance, then owns its process state.
 * The preparation pipeline is asynchronous; the pure command-line helpers
 * remain usable without a JVM or network and are covered independently by
 * tests.
 *
 * The game must not inherit nuvashalauncher's GDK_BACKEND setting. Other environment
 * variables are left unchanged. */

#include "launcher.h"

#include <glib/gstdio.h>
#include "util/i18n.h"

#include "accounts/auth-microsoft.h"
#include "instance/instance-components.h"
#include "java/java.h"
#include "util/line-reader.h"
#include "loaders/loaders.h"
#include "minecraft/minecraft-resolve.h"
#include "minecraft/minecraft-versions.h"

#include <signal.h>
#include <string.h>

GQuark
nuvashalauncher_launch_error_quark (void)
{
  return g_quark_from_static_string ("nuvashalauncher-launch-error");
}

/* ---------------------------------------------------------- *
 * The object
 * ---------------------------------------------------------- */

#include "launcher-private.h"
#include "accounts/accounts.h"
#include "app/errors.h"

G_DEFINE_FINAL_TYPE (NuvashaLauncher, nuvashalauncher_launcher, G_TYPE_OBJECT)

guint nuvashalauncher_launcher_signals[NUVASHALAUNCHER_LAUNCHER_N_SIGNALS];


/* The account a launch plays as, or NULL when there is none. A launcher
 * made without a store is a launcher with no account, which is what a
 * test that drives one step at a time is. */
 NuvashaLauncherAccount *
active_account (NuvashaLauncher *self)
{
  if (self->active_offline_username != NULL)
    return NULL;

  if (self->accounts == NULL)
    return NULL;

  if (self->playing_account_id != NULL)
    return nuvashalauncher_accounts_find (self->accounts, self->playing_account_id);

  if (self->account_id_override != NULL)
    return nuvashalauncher_accounts_find (self->accounts, self->account_id_override);

  if (self->instance != NULL)
    {
      g_autofree char *instance_account_id = NULL;
      g_object_get (self->instance, "account-id", &instance_account_id, NULL);
      if (instance_account_id != NULL && instance_account_id[0] != '\0')
        {
          NuvashaLauncherAccount *bound =
            nuvashalauncher_accounts_find (self->accounts, instance_account_id);
          if (bound != NULL)
            return bound;
        }
    }

  return nuvashalauncher_accounts_get_active (self->accounts);
}

/* ---------------------------------------------------------- *
 * The state
 * ---------------------------------------------------------- */

static void
release_playing_account (NuvashaLauncher *self)
{
  if (self->playing_account_id == NULL)
    return;

  NuvashaLauncherAccount *account = active_account (self);
  if (account != NULL && account->launches > 0)
    account->launches--;
  g_clear_pointer (&self->playing_account_id, g_free);
}

/* The state and the detail it goes with go out together, and only when
 * one of them actually changed: a resolve reports progress many times a
 * second and a view has no use for the same line twice. */
void
set_state (NuvashaLauncher *self,
           NuvashaLauncherLaunchState state,
           const char    *detail)
{
  gboolean changed;

  changed = self->state != state || g_strcmp0 (self->detail, detail) != 0;

  g_free (self->detail);
  self->detail = g_strdup (detail);
  self->state = state;

  if (self->preparation.download != NULL &&
      state != NUVASHALAUNCHER_LAUNCH_PREPARING &&
      state != NUVASHALAUNCHER_LAUNCH_DOWNLOADING)
    {
      nuvashalauncher_download_finish (self->preparation.download);
      g_clear_object (&self->preparation.download);
    }

  if (!nuvashalauncher_launch_state_is_busy (state))
    {
      g_clear_pointer (&self->account_id_override, g_free);
      g_clear_fd (&self->instance_lock_fd, NULL);
      release_playing_account (self);
      g_clear_pointer (&self->active_quick_play_world, g_free);
      g_clear_pointer (&self->active_quick_play_server, g_free);
      g_clear_pointer (&self->active_offline_username, g_free);
      flush_log_batch (self);
    }

  if (changed)
    g_signal_emit (self, nuvashalauncher_launcher_signals[NUVASHALAUNCHER_LAUNCHER_SIGNAL_STATE], 0,
                   state, detail);
}

void
launcher_failed (NuvashaLauncher *self, const char *reason)
{
  log_line (self, TAG_STATE, "[ERROR] %s", reason);
  set_state (self, NUVASHALAUNCHER_LAUNCH_FAILED, reason);
}

/* A launch that could not finish because the caller cancelled it, which
 * is what a stop does before the game starts, is not a failure. */
void
launch_finished_with_error (NuvashaLauncher *self, GError *error)
{
  g_autoptr (GError) owned_error = error;
  if (nuvashalauncher_error_is_cancelled (error))
    {
      if (nuvashalauncher_launch_state_is_busy (self->state))
        {
          log_line (self, TAG_STATE,
                    "Launch cancelled.");
          set_state (self, NUVASHALAUNCHER_LAUNCH_STOPPED, NULL);
        }
      return;
    }

  g_clear_error (&self->launch_error);
  self->launch_error = g_steal_pointer (&owned_error);
  launcher_failed (self, nuvashalauncher_error_message (error));
}

/* ---------------------------------------------------------- *
 * The object itself
 * ---------------------------------------------------------- */

NuvashaLauncherInstance *
nuvashalauncher_launcher_get_instance (NuvashaLauncher *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_LAUNCHER (self), NULL);

  return self->instance;
}

NuvashaLauncherLaunchState
nuvashalauncher_launcher_get_state (NuvashaLauncher *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_LAUNCHER (self), NUVASHALAUNCHER_LAUNCH_STOPPED);

  return self->state;
}

const char *
nuvashalauncher_launcher_get_state_detail (NuvashaLauncher *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_LAUNCHER (self), NULL);

  return self->detail;
}

double
nuvashalauncher_launcher_get_download_progress (NuvashaLauncher *self, const char **stage)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_LAUNCHER (self), -1.0);
  gboolean downloading = self->state == NUVASHALAUNCHER_LAUNCH_DOWNLOADING;
  if (stage)
    *stage = downloading ? self->process.last_stage : NULL;
  return downloading && self->process.last_percent <= 100
           ? self->process.last_percent / 100.0 : -1.0;
}

const GError *
nuvashalauncher_launcher_get_error (NuvashaLauncher *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_LAUNCHER (self), NULL);

  return self->launch_error;
}

const char *
nuvashalauncher_launcher_get_game_directory (NuvashaLauncher *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_LAUNCHER (self), NULL);

  return self->game_directory;
}

char *
nuvashalauncher_launcher_get_log_directory (NuvashaLauncher *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_LAUNCHER (self), NULL);

  return g_build_filename (self->game_directory, "logs", NULL);
}

char *
nuvashalauncher_launcher_get_crash_report_directory (NuvashaLauncher *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_LAUNCHER (self), NULL);

  return g_build_filename (self->game_directory, "crash-reports", NULL);
}

NuvashaLauncher *
nuvashalauncher_launcher_new (NuvashaLauncherInstance *instance,
                  NuvashaLauncherSettings *settings,
                  NuvashaLauncherAccounts *accounts)
{
  NuvashaLauncher *self;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE (instance), NULL);
  g_return_val_if_fail (settings == NULL || NUVASHALAUNCHER_IS_SETTINGS (settings), NULL);
  g_return_val_if_fail (accounts == NULL || NUVASHALAUNCHER_IS_ACCOUNTS (accounts), NULL);

  self = g_object_new (NUVASHALAUNCHER_TYPE_LAUNCHER, NULL);
  self->instance = g_object_ref (instance);

  if (settings != NULL)
    self->settings = g_object_ref (settings);

  if (accounts != NULL)
    self->accounts = g_object_ref (accounts);

  g_object_get (instance, "directory", &self->game_directory, NULL);

  return self;
}

NuvashaLauncherAccounts *
nuvashalauncher_launcher_get_accounts (NuvashaLauncher *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_LAUNCHER (self), NULL);

  return self->accounts;
}

gboolean
nuvashalauncher_launcher_set_account (NuvashaLauncher *self, const char *account_id,
                               GError **error)
{
  NuvashaLauncherAccount *account;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_LAUNCHER (self), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  if (nuvashalauncher_launch_state_is_busy (self->state) ||
      nuvashalauncher_instance_is_updating_modpack (self->instance))
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_BUSY, _("The instance is busy."));
      return FALSE;
    }
  g_clear_pointer (&self->account_id_override, g_free);
  account = NULL;
  if (self->accounts != NULL)
    {
      account = nuvashalauncher_accounts_find (self->accounts, account_id);
      GPtrArray *list = nuvashalauncher_accounts_list (self->accounts);
      for (guint i = 0; account == NULL && list != NULL && i < list->len; i++)
        {
          NuvashaLauncherAccount *candidate = g_ptr_array_index (list, i);
          if (g_strcmp0 (candidate->uuid, account_id) == 0 ||
              g_strcmp0 (candidate->name, account_id) == 0)
            account = candidate;
        }
    }
  if (account == NULL)
    {
      g_set_error (error, NUVASHALAUNCHER_ACCOUNTS_ERROR, NUVASHALAUNCHER_ACCOUNTS_ERROR_UNKNOWN,
                   "there is no account \"%s\"", account_id != NULL ? account_id : "");
      return FALSE;
    }

  if (!nuvashalauncher_accounts_has_microsoft (self->accounts))
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED,
                           _("Sign in with a Microsoft account to play."));
      return FALSE;
    }
  self->account_id_override = g_strdup (account->id);
  return TRUE;
}

void
nuvashalauncher_launcher_disable_min_heap (NuvashaLauncher *self)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_LAUNCHER (self));
  self->disable_min_heap = TRUE;
}

gboolean
nuvashalauncher_offline_username_is_valid (const char *name)
{
  if (name == NULL || !*name)
    return FALSE;

  for (gsize i = 0; name[i]; i++)
    if (i >= 16 || (!g_ascii_isalnum (name[i]) && name[i] != '_'))
      return FALSE;
  return TRUE;
}

void
nuvashalauncher_launcher_set_offline_username (NuvashaLauncher *self,
                                               const char *username)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_LAUNCHER (self));
  g_clear_pointer (&self->pending_offline_username, g_free);
  if (username != NULL)
    {
      g_autofree char *trimmed = g_strdup (username);
      g_strstrip (trimmed);
      if (trimmed[0] != '\0')
        self->pending_offline_username = g_steal_pointer (&trimmed);
    }
}

static void
nuvashalauncher_launcher_dispose (GObject *object)
{
  NuvashaLauncher *self = NUVASHALAUNCHER_LAUNCHER (object);

  g_clear_handle_id (&self->batch_flush_source, g_source_remove);
  if (self->pending_batch != NULL)
    g_ptr_array_set_size (self->pending_batch, 0);

  /* Downloads in flight stop when the owner lets go of the launcher.
     The game itself is not killed: the readers and the wait hold a
     reference for as long as it runs. */
  g_cancellable_cancel (self->preparation.cancellable);
  nuvashalauncher_task_scope_cancel (self->scope);

  G_OBJECT_CLASS (nuvashalauncher_launcher_parent_class)->dispose (object);
}

static void
nuvashalauncher_launcher_finalize (GObject *object)
{
  NuvashaLauncher *self = NUVASHALAUNCHER_LAUNCHER (object);

  g_clear_object (&self->preparation.cancellable);
  if (self->preparation.download != NULL)
    {
      nuvashalauncher_download_finish (self->preparation.download);
      g_clear_object (&self->preparation.download);
    }
  nuvashalauncher_task_scope_unref (self->scope);
  self->scope = NULL;
  g_clear_object (&self->process.reader_cancellable);
  g_clear_object (&self->process.process);
  g_clear_pointer (&self->preparation.resolved, nuvashalauncher_resolved_version_free);
  g_clear_fd (&self->instance_lock_fd, NULL);
  g_clear_object (&self->instance);
  g_clear_object (&self->settings);
  release_playing_account (self);
  g_clear_object (&self->accounts);
  g_clear_pointer (&self->account_id_override, g_free);
  g_clear_pointer (&self->pending_batch, g_ptr_array_unref);
  if (self->lines != NULL)
    {
      g_queue_free_full (self->lines, (GDestroyNotify) g_ref_string_release);
      self->lines = NULL;
    }
  g_clear_error (&self->launch_error);
  g_free (self->pending_quick_play_world);
  g_free (self->pending_quick_play_server);
  g_free (self->active_quick_play_world);
  g_free (self->active_quick_play_server);
  g_free (self->pending_offline_username);
  g_free (self->active_offline_username);
  g_free (self->detail);
  nuvashalauncher_secure_clear_string (&self->log_access_token);
  nuvashalauncher_secure_clear_string (&self->log_session);
  g_free (self->log_player);
  g_free (self->process.xml_prefix[0]);
  g_free (self->process.xml_prefix[1]);
  g_free (self->log_uuid);
  g_free (self->log_dashed_uuid);
  g_free (self->preparation.java_description);
  g_free (self->version);
  g_free (self->game_directory);
  g_free (self->preparation.java_executable);
  g_free (self->preparation.java_arch);
  g_free (self->process.last_stage);

  G_OBJECT_CLASS (nuvashalauncher_launcher_parent_class)->finalize (object);
}

static void
nuvashalauncher_launcher_class_init (NuvashaLauncherClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);

  object_class->dispose = nuvashalauncher_launcher_dispose;
  object_class->finalize = nuvashalauncher_launcher_finalize;

  /* g_cclosure_marshal_generic marshals these: the state is an enum and
     the other arguments are strings, all of which it can copy. */
  g_signal_new ("process-exited", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0,
                NULL, NULL, NULL, G_TYPE_NONE, 0);
  nuvashalauncher_launcher_signals[NUVASHALAUNCHER_LAUNCHER_SIGNAL_STATE] =
    g_signal_new ("state", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0,
                  NULL, NULL, NULL, G_TYPE_NONE, 2, NUVASHALAUNCHER_TYPE_LAUNCH_STATE,
                  G_TYPE_STRING);

  nuvashalauncher_launcher_signals[NUVASHALAUNCHER_LAUNCHER_SIGNAL_OUTPUT] =
    g_signal_new ("output", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0,
                  NULL, NULL, NULL, G_TYPE_NONE, 2, G_TYPE_STRING,
                  G_TYPE_BOOLEAN);

  nuvashalauncher_launcher_signals[NUVASHALAUNCHER_LAUNCHER_SIGNAL_OUTPUT_BATCH] =
    g_signal_new ("output-batch", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0,
                  NULL, NULL, NULL, G_TYPE_NONE, 1, G_TYPE_PTR_ARRAY);
}

static void
nuvashalauncher_launcher_init (NuvashaLauncher *self)
{
  self->lines = g_queue_new ();
  self->pending_batch = g_ptr_array_new_with_free_func ((GDestroyNotify) g_ref_string_release);
  self->scope = nuvashalauncher_task_scope_new (NULL, NULL, NULL, NULL);
  self->state = NUVASHALAUNCHER_LAUNCH_STOPPED;
  self->instance_lock_fd = -1;
}

gboolean
nuvashalauncher_launcher_can_stop (NuvashaLauncher *self)
{
  return nuvashalauncher_launch_state_is_busy (self->state) &&
         !self->process.exited && !self->process.stop_requested;
}
