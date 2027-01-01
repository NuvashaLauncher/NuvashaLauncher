/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "config.h"
#include "launcher-private.h"
#include "app/errors.h"
#include "accounts/auth-microsoft.h"
#include "instance/instance-components.h"
#include "util/i18n.h"

/* Internal launch start/stop control workflow. */

/* ---------------------------------------------------------- *
 * Starting and stopping
 * ---------------------------------------------------------- */

void
log_launch_header (NuvashaLauncher *self, const char *version, gboolean online)
{
  GHashTable *components = nuvashalauncher_instance_get_components (self->instance);
  g_autoptr (GList) ids = g_list_sort (g_hash_table_get_keys (components), (GCompareFunc) g_strcmp0);
  NuvashaLauncherLoader loader;
  g_object_get (self->instance, "loader", &loader, NULL);

  log_line (self, TAG_STATE, "Nuvasha Launcher %s", NUVASHALAUNCHER_LAUNCHER_VERSION);
  log_line (self, TAG_STATE, "Mode: %s",
            online ? "online" : "offline");
  log_section (self, "Minecraft folder");
  log_line (self, TAG_STATE, "  %s", self->game_directory);

  log_section (self, "Components");
  log_line (self, TAG_STATE, "  Minecraft: %s", version ? version : "unknown");
  const char *loader_id = nuvashalauncher_instance_component_id_for_loader (loader);
  if (!loader_id || !g_hash_table_contains (components, loader_id))
    log_line (self, TAG_STATE, "  Loader: %s", nuvashalauncher_loader_to_string (loader));
  for (GList *it = ids; it; it = it->next)
    {
      const char *id = it->data;
      if (!g_str_equal (id, NUVASHALAUNCHER_COMPONENT_MINECRAFT))
        log_line (self, TAG_STATE, "  %s: %s", id, (char *) g_hash_table_lookup (components, id));
    }
  log_section (self, "Preparation");
}

/* The first request of a launch: the version manifest, and from there
 * everything a launch needs before the game can start. It is a function
 * of its own because an account that had to be signed in again carries
 * on from here with the token it just got. */
static void
start_preparing (NuvashaLauncher *self)
{
  if (self->instance_lock_fd < 0)
    {
      g_autoptr (GError) error = NULL;
      self->instance_lock_fd = nuvashalauncher_instance_lock_directory (self->instance, &error);
      if (self->instance_lock_fd < 0)
        {
          launch_finished_with_error (self, g_steal_pointer (&error));
          return;
        }
    }
  NuvashaLauncherAccount *account = active_account (self);
  g_free (self->log_player);
  self->log_player = self->active_offline_username != NULL
    ? g_strdup (self->active_offline_username)
    : (account ? g_strdup (account->name) : NULL);
  log_launch_header (self, self->version, self->active_offline_username == NULL &&
                     account && account->type == NUVASHALAUNCHER_ACCOUNT_MICROSOFT);
  {
    NuvashaLauncherTaskScope *fetching =
      nuvashalauncher_version_manifest_fetch_async (NUVASHALAUNCHER_VERSION_MANIFEST_URL,
                                        on_manifest_ready,
                                        launcher_gen_call_new (self));

    /* One read of a launch: it stops with the launch, and releases itself
       when the launch has what it needs. */
    nuvashalauncher_task_scope_release_when_done (fetching, self->preparation.cancellable);
  }
}

static void
launcher_needs_sign_in_for (NuvashaLauncher *self, const char *account_id)
{
  NuvashaLauncherAccount *account =
    (account_id != NULL && self->accounts != NULL)
      ? nuvashalauncher_accounts_find (self->accounts, account_id)
      : active_account (self);
  g_autofree char *detail = NULL;

  detail = g_strdup_printf ("%s (%s)",
    _("Your saved sign-in is no longer valid. Sign in again."),
    account != NULL && account->name != NULL ? account->name : "");

  log_line (self, TAG_STATE, "[ERROR] %s", _("Your saved sign-in is no longer valid. Sign in again."));
  set_state (self, NUVASHALAUNCHER_LAUNCH_NEEDS_SIGN_IN, detail);
}

void
launcher_auth_failed_for (NuvashaLauncher *self, const char *account_id, const GError *error)
{
  /* A connection or service failure does not invalidate saved credentials. */
  if (g_error_matches (error, NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_REAUTH) ||
      g_error_matches (error, NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_DECLINED))
    {
      g_clear_error (&self->launch_error);
      self->launch_error = g_error_copy (error);
      launcher_needs_sign_in_for (self, account_id);
    }
  else
    launch_finished_with_error (self, error != NULL ? g_error_copy (error) : NULL);
}

static void
on_account_refreshed (GObject      *source G_GNUC_UNUSED,
                      GAsyncResult *result,
                      gpointer      user_data)
{
  g_autoptr (LauncherGenCall) call = user_data;
  NuvashaLauncher *self = call->launcher;
  g_autofree char *account_id = g_steal_pointer (&call->account_id);
  g_autoptr (GError) error = NULL;
  gboolean refreshed = nuvashalauncher_accounts_refresh_finish (self->accounts, result, &error);

  if (call->generation != self->launch_generation || self->process.stop_requested)
    return;

  if (!refreshed)
    {
      if (error != NULL &&
          nuvashalauncher_error_is_cancelled (error))
        {
          log_line (self, TAG_STATE,
                    "Launch cancelled.");
          set_state (self, NUVASHALAUNCHER_LAUNCH_STOPPED, NULL);
          return;
        }

      launcher_auth_failed_for (self, account_id, error);
      return;
    }

  NuvashaLauncherAccount *account = nuvashalauncher_accounts_find (self->accounts, account_id);
  if (account == NULL)
    {
      launcher_failed (self, _("The selected account was not found."));
      return;
    }
  self->playing_account_id = g_steal_pointer (&account_id);
  account->launches++;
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

      log_line (self, TAG_STATE, "[ERROR] %s", detail);
      set_state (self, NUVASHALAUNCHER_LAUNCH_NEEDS_SIGN_IN, detail);
      return FALSE;
    }

  if (self->active_offline_username != NULL)
    return TRUE;

  if (self->account_id_override == NULL && self->instance != NULL)
    {
      g_autofree char *bound_id = NULL;
      g_object_get (self->instance, "account-id", &bound_id, NULL);
      if (bound_id != NULL && bound_id[0] != '\0' &&
          nuvashalauncher_accounts_find (self->accounts, bound_id) == NULL)
        log_line (self, TAG_STATE,
                  "[WARN] Instance-bound account \"%s\" no longer exists; using active account.",
                  bound_id);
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

  if (nuvashalauncher_account_token_is_valid (account, g_get_real_time () / G_USEC_PER_SEC) &&
      !nuvashalauncher_accounts_is_refreshing (self->accounts, account->id))
    {
      self->playing_account_id = g_strdup (account->id);
      account->launches++;
      return TRUE;
    }

  {
    LauncherGenCall *call = launcher_gen_call_new (self);
    call->account_id = g_strdup (account->id);
    nuvashalauncher_accounts_refresh_async (self->accounts, account->id,
                                           self->preparation.cancellable,
                                           on_account_refreshed, call);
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

static void
start_launch (NuvashaLauncher *self, gboolean automatic_once)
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
                "[WARN] Minecraft %s is already %s.",
                self->version != NULL ? self->version : "",
                nuvashalauncher_launch_state_to_string (self->state));
      return;
    }

  if (nuvashalauncher_instance_is_updating_modpack (self->instance))
    {
      log_line (self, TAG_STATE, "[WARN] The instance is updating its modpack.");
      return;
    }

  self->launch_generation++;
  g_free (self->active_quick_play_world);
  g_free (self->active_quick_play_server);
  g_free (self->active_offline_username);
  self->active_quick_play_world = g_steal_pointer (&self->pending_quick_play_world);
  self->active_quick_play_server = g_steal_pointer (&self->pending_quick_play_server);
  self->active_offline_username = g_steal_pointer (&self->pending_offline_username);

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
  g_clear_pointer (&self->preparation.java_arch, g_free);
  g_clear_pointer (&self->preparation.java_description, g_free);
  self->preparation.java_major_version = 0;
  self->preparation.ignore_custom_java = automatic_once;

  guint64 generation = self->launch_generation;
  set_state (self, NUVASHALAUNCHER_LAUNCH_PREPARING, self->version);
  if (self->launch_generation != generation || self->process.stop_requested)
    return;

  /* Without a Microsoft account there is nobody entitled to play, and
     nothing to download for. An account that has to be signed in again is
     signed in again first, and carries on from here when it has one. */
  if (!account_for_launch (self))
    return;

  start_preparing (self);
}

void
nuvashalauncher_launcher_start (NuvashaLauncher *self)
{
  start_launch (self, FALSE);
}

void
nuvashalauncher_launcher_start_automatic_once (NuvashaLauncher *self)
{
  start_launch (self, TRUE);
}

void
nuvashalauncher_launcher_stop (NuvashaLauncher *self)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_LAUNCHER (self));

  if (!nuvashalauncher_launch_state_is_busy (self->state))
    return;

  /* Do not flip stop_requested after the process has already exited (e.g.
   * during post-exit natives cleanup), or crashes get misreported as clean stops. */
  if (self->process.exited)
    return;

  self->process.stop_requested = TRUE;

  /* Nothing is running yet: what has to stop is the resolve and the
     Java search behind it. */
  if (self->process.process == NULL)
    {
      self->launch_generation++;
      g_clear_pointer (&self->active_quick_play_world, g_free);
      g_clear_pointer (&self->active_quick_play_server, g_free);
      log_line (self, TAG_STATE, "Launch cancelled.");
      g_cancellable_cancel (self->preparation.cancellable);
      set_state (self, NUVASHALAUNCHER_LAUNCH_STOPPED, NULL);
      return;
    }

  set_state (self, NUVASHALAUNCHER_LAUNCH_STOPPING, "asking the game to stop");
  log_line (self, TAG_STATE, "Stopping Minecraft...");

  /* Minecraft has its own way of ending; SIGTERM is what every launcher
     sends first, and a game that hangs is stopped for good after the
     timeout. */
  nuvashalauncher_launcher_signal_process_group (self, SIGTERM);

  if (self->process.stop_timeout == 0)
    {
      if (nuvashalauncher_task_use_fast_timers ())
        self->process.stop_timeout = g_timeout_add (100, on_stop_timeout, self);
      else
        self->process.stop_timeout = g_timeout_add_seconds (
          NUVASHALAUNCHER_LAUNCH_STOP_TIMEOUT, on_stop_timeout, self);
      g_source_set_name_by_id (self->process.stop_timeout,
                               "nuvashalauncher-launch-stop-timeout");
      nuvashalauncher_task_scope_track_source (self->scope, self->process.stop_timeout);
    }
}
