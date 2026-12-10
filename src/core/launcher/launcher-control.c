/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "launcher-private.h"
#include "accounts/auth-microsoft.h"
#include "instance/instance-components.h"
#include "util/i18n.h"
#include "util/errors.h"

/* Internal launch start/stop control workflow. */

/* ---------------------------------------------------------- *
 * Starting and stopping
 * ---------------------------------------------------------- */

/* The first request of a launch: the version manifest, and from there
 * everything a launch needs before the game can start. It is a function
 * of its own because an account that had to be signed in again carries
 * on from here with the token it just got. */
static void
start_preparing (NuvashaLauncher *self)
{
  log_line (self, TAG_STATE, "preparing Minecraft %s",
            self->version != NULL ? self->version : "this instance");

  {
    NuvashaLauncherTaskScope *fetching =
      nuvashalauncher_version_manifest_fetch_async (NUVASHALAUNCHER_VERSION_MANIFEST_URL,
                                        on_manifest_ready,
                                        launcher_gen_call_new (self));

    /* One read of a launch: it stops with the launch, and releases itself
       when the launch has what it needs. */
    nuvashalauncher_task_scope_follow_cancellable (fetching, self->preparation.cancellable);
    nuvashalauncher_task_scope_unref_when_done (fetching);
  }
}

/* A sign-in that has to happen again, said as a state of its own: nothing
 * is running, nothing is broken, and the account is what the user has to
 * take care of. A token that cannot be traded for a new one is dropped
 * from the store, so that the account says it needs a sign-in wherever it
 * is shown instead of pretending to be ready. */
static void
launcher_needs_sign_in_for (NuvashaLauncher *self, const char *account_id, const char *reason)
{
  NuvashaLauncherAccount *account =
    (account_id != NULL && self->accounts != NULL)
      ? nuvashalauncher_accounts_find (self->accounts, account_id)
      : active_account (self);
  g_autofree char *detail = NULL;

  if (account != NULL)
    {
      NuvashaLauncherAccount *without = nuvashalauncher_account_copy (account);
      g_clear_pointer (&without->access_token, g_free);
      g_clear_pointer (&without->refresh_token, g_free);
      without->expires_at = 0;

      /* A store that cannot be written is not a launch that is broken:
         the state still says what the user has to do. */
      nuvashalauncher_accounts_update (self->accounts, without, NULL);
      nuvashalauncher_account_free (without);
    }

  detail = g_strdup_printf ("%s (%s)",
    _("Your saved sign-in is no longer valid. Sign in again."),
    account != NULL && account->name != NULL ? account->name : "");
  log_line (self, TAG_STATE, "%s", reason);

  log_line (self, TAG_STATE, "%s", detail);
  set_state (self, NUVASHALAUNCHER_LAUNCH_NEEDS_SIGN_IN, detail);
}

void
launcher_needs_sign_in (NuvashaLauncher *self, const char *reason)
{
  launcher_needs_sign_in_for (self, NULL, reason);
}

/* A new token for an account whose old one has run out. */
static void
launcher_auth_failed_for (NuvashaLauncher *self, const char *account_id, const GError *error)
{
  /* A connection or service failure does not invalidate saved credentials. */
  if (g_error_matches (error, NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_REAUTH) ||
      g_error_matches (error, NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_DECLINED))
    {
      g_clear_error (&self->launch_error);
      self->launch_error = g_error_copy (error);
      launcher_needs_sign_in_for (self, account_id, nuvashalauncher_error_message (error));
    }
  else
    launch_finished_with_error (self, error != NULL ? g_error_copy (error) : NULL);
}

void
launcher_auth_failed (NuvashaLauncher *self, const GError *error)
{
  launcher_auth_failed_for (self, NULL, error);
}

static void
on_account_refreshed (GObject      *source G_GNUC_UNUSED,
                      GAsyncResult *result,
                      gpointer      user_data)
{
  LauncherGenCall *call = user_data;
  NuvashaLauncher *self = call->launcher;
  guint64 generation = call->generation;
  g_autofree char *account_id = g_steal_pointer (&call->account_id);
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherAccount) account = NULL;

  account = nuvashalauncher_auth_refresh_finish (result, &error);

  if (generation != self->launch_generation || self->process.stop_requested)
    {
      launcher_gen_call_free (call);
      return;
    }

  launcher_gen_call_free (call);

  if (account == NULL)
    {
      if (error != NULL &&
          g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        {
          log_line (self, TAG_STATE,
                    "the launch was cancelled before the game started");
          set_state (self, NUVASHALAUNCHER_LAUNCH_STOPPED, NULL);
          return;
        }

      launcher_auth_failed_for (self, account_id, error);
      return;
    }

  /* The refreshed token is what the rest of the launch runs with, and it
     is stored so that the next launch does not have to ask again. */
  if (!nuvashalauncher_accounts_update (self->accounts, account, &error))
    log_line (self, TAG_STATE,
              "the refreshed token could not be stored: %s", error->message);

  start_preparing (self);
}

/* The account a launch runs as. Minecraft is only launched when at least
 * one Microsoft account is stored: offline accounts are a convenience for
 * people who own the game, never a way around owning it. An account whose
 * token has run out is signed in again before anything is downloaded,
 * because a game that is going to need a token later can fail now in words
 * instead. */
static gboolean
account_for_launch (NuvashaLauncher *self)
{
  NuvashaLauncherAccount *account = active_account (self);

  if (self->accounts == NULL ||
      !nuvashalauncher_accounts_has_microsoft (self->accounts))
    {
      const char *detail = _("Sign in with a Microsoft account to play.");

      log_line (self, TAG_STATE, "%s", detail);
      set_state (self, NUVASHALAUNCHER_LAUNCH_NEEDS_SIGN_IN, detail);
      return FALSE;
    }

  if (account == NULL)
    {
      if (self->account_id_override != NULL)
        {
          launcher_failed (self, _("The selected account was not found."));
          return FALSE;
        }
      return TRUE;
    }

  if (account->type == NUVASHALAUNCHER_ACCOUNT_OFFLINE)
    return TRUE;

  if (nuvashalauncher_account_token_is_valid (account, g_get_real_time () / 1000000))
    return TRUE;

  log_line (self, TAG_STATE, "signing \"%s\" in again before launching",
            account->name != NULL ? account->name : "the account");

  {
    LauncherGenCall *call = launcher_gen_call_new (self);
    call->account_id = g_strdup (account->id);
    nuvashalauncher_task_scope_release_when_done (
      nuvashalauncher_auth_refresh_async (account, on_account_refreshed, call),
      self->preparation.cancellable);
  }

  return FALSE;
}

void
nuvashalauncher_launcher_set_quick_play (NuvashaLauncher *self,
                                         const char *world,
                                         const char *server)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_LAUNCHER (self));

  g_free (self->pending_quick_play_world);
  g_free (self->pending_quick_play_server);
  self->pending_quick_play_world = g_strdup (world);
  self->pending_quick_play_server = g_strdup (server);
}

const char *
nuvashalauncher_launcher_get_quick_play_world (NuvashaLauncher *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_LAUNCHER (self), NULL);

  if (!nuvashalauncher_launch_state_is_busy (self->state))
    return NULL;

  return self->active_quick_play_world;
}

const char *
nuvashalauncher_launcher_get_quick_play_server (NuvashaLauncher *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_LAUNCHER (self), NULL);

  if (!nuvashalauncher_launch_state_is_busy (self->state))
    return NULL;

  return self->active_quick_play_server;
}

void
nuvashalauncher_launcher_start (NuvashaLauncher *self)
{
  /* Not g_autofree: the instance hands the string over and it becomes the
     version of this launch, which outlives this function. */
  char *version = NULL;

  g_return_if_fail (NUVASHALAUNCHER_IS_LAUNCHER (self));

  /* The state is the whole answer to "is this instance already being
     launched": a second launch is refused instead of racing the first. */
  if (nuvashalauncher_launch_state_is_busy (self->state))
    {
      log_line (self, TAG_STATE,
                "Minecraft %s is already %s, nothing was started",
                self->version != NULL ? self->version : "",
                nuvashalauncher_launch_state_to_string (self->state));
      return;
    }

  self->launch_generation++;
  g_free (self->active_quick_play_world);
  g_free (self->active_quick_play_server);
  self->active_quick_play_world = g_steal_pointer (&self->pending_quick_play_world);
  self->active_quick_play_server = g_steal_pointer (&self->pending_quick_play_server);

  version = nuvashalauncher_instance_component_get_version (
    self->instance, NUVASHALAUNCHER_COMPONENT_MINECRAFT);
  g_clear_error (&self->launch_error);

  g_free (self->version);
  self->version = version;

  g_clear_object (&self->preparation.cancellable);
  self->preparation.cancellable = g_cancellable_new ();
  self->process.exited = FALSE;
  self->process.stop_requested = FALSE;
  self->process.last_percent = G_MAXUINT;
  g_clear_pointer (&self->process.last_stage, g_free);

  /* The Java of the launch before this one says nothing about this one:
     a loader that has to be installed first chooses its own. */
  g_clear_pointer (&self->preparation.java_executable, g_free);
  self->preparation.java_major_version = 0;
  self->preparation.ignore_custom_java = FALSE;

  set_state (self, NUVASHALAUNCHER_LAUNCH_PREPARING, self->version);

  /* Without a Microsoft account there is nobody entitled to play, and
     nothing to download for. An account that has to be signed in again is
     signed in again first, and carries on from here when it has one. */
  if (!account_for_launch (self))
    return;

  start_preparing (self);
}

void
nuvashalauncher_launcher_stop (NuvashaLauncher *self)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_LAUNCHER (self));

  if (!nuvashalauncher_launch_state_is_busy (self->state))
    return;

  /* Do not flip stop_requested after the process has already exited (e.g.
   * during post-exit natives cleanup), or crashes get misreported as clean stops. */
  if (self->process.process == NULL && self->process.exited)
    return;

  self->process.stop_requested = TRUE;

  /* Nothing is running yet: what has to stop is the resolve and the
     Java search behind it. */
  if (self->process.process == NULL)
    {
      self->launch_generation++;
      g_clear_pointer (&self->active_quick_play_world, g_free);
      g_clear_pointer (&self->active_quick_play_server, g_free);
      log_line (self, TAG_STATE, "stopping before the game starts");
      g_cancellable_cancel (self->preparation.cancellable);
      set_state (self, NUVASHALAUNCHER_LAUNCH_STOPPED, NULL);
      return;
    }

  set_state (self, NUVASHALAUNCHER_LAUNCH_STOPPING, "asking the game to stop");
  log_line (self, TAG_STATE, "asking the game to stop");

  /* Minecraft has its own way of ending; SIGTERM is what every launcher
     sends first, and a game that hangs is stopped for good after the
     timeout. */
  nuvashalauncher_launcher_signal_process_group (self, SIGTERM);

  if (self->process.stop_timeout == 0)
    {
      if (g_getenv ("NUVASHALAUNCHER_TEST_FAST_TIMERS") != NULL)
        self->process.stop_timeout = g_timeout_add (100, on_stop_timeout, self);
      else
        self->process.stop_timeout = g_timeout_add_seconds (
          NUVASHALAUNCHER_LAUNCH_STOP_TIMEOUT, on_stop_timeout, self);
      g_source_set_name_by_id (self->process.stop_timeout,
                               "nuvashalauncher-launch-stop-timeout");
      nuvashalauncher_task_scope_track_source (self->scope, self->process.stop_timeout);
    }
}
