/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Tests for the account a launch runs as: playing offline when there is
 * none, and what happens when the one there is cannot be signed in
 * again.
 *
 * Nothing here waits for a service and nothing needs a display: the
 * sign-in refusal happens before anything is asked for, because an
 * account with no refresh token has nothing to trade, and every launch
 * that gets past its gate is stopped again at once. The one request that
 * does go out is the manifest of such a launch. */

#include "launcher/launcher.h"
#include "launcher/launcher-private.h"
#include "accounts/auth-microsoft.h"
#include "util/fs.h"
#include "accounts/secret-store.h"
#include "test-common.h"

#include <glib.h>
#include <glib/gstdio.h>
#include <stdlib.h>
#include <string.h>

static char *root;

/* The refresh is asked for and answered through the main loop, which is
   where every answer of a launch comes from: this runs the loop until the
   state the test is waiting for arrives, and gives up rather than hanging
   if it never does. */
#include "test-launcher-watch.h"

static void
on_state (NuvashaLauncher *launcher G_GNUC_UNUSED, NuvashaLauncherLaunchState state,
          const char *detail G_GNUC_UNUSED, gpointer user_data)
{
  Watch *watch = user_data;

  if (state == watch->wanted || !nuvashalauncher_launch_state_is_busy (state))
    g_main_loop_quit (watch->loop);
}

static void
watch_until (Watch *watch, NuvashaLauncher *launcher, NuvashaLauncherLaunchState wanted)
{
  watch->wanted = wanted;

  /* The answer to "is this account good" is synchronous, so the state is
     sometimes already the one that is waited for before the loop runs. */
  if (nuvashalauncher_launcher_get_state (launcher) == wanted ||
      !nuvashalauncher_launch_state_is_busy (nuvashalauncher_launcher_get_state (launcher)))
    return;

  watch->loop = g_main_loop_new (NULL, FALSE);
  watch->watchdog = g_timeout_add_seconds (30, watchdog_fired, watch);
  g_signal_connect (launcher, "state", G_CALLBACK (on_state), watch);

  g_main_loop_run (watch->loop);

  if (!watch->timed_out)
    g_source_remove (watch->watchdog);

  g_assert_false (watch->timed_out);

  g_signal_handlers_disconnect_by_data (launcher, watch);
  g_main_loop_unref (watch->loop);
  watch->loop = NULL;
}

/* ---------------------------------------------------------- *
 * A place to work and something to work on
 * ---------------------------------------------------------- */

static NuvashaLauncherInstance *
new_instance (void)
{
  g_autofree char *directory = g_build_filename (root, "instance", NULL);
  g_autoptr (GError) error = NULL;
  NuvashaLauncherInstance *instance = NULL;

  if (g_mkdir_with_parents (directory, 0755) != 0)
    g_error ("the instance directory \"%s\" cannot be made", directory);

  instance = nuvashalauncher_instance_new (NULL, "one", directory, "1.20.1",
                               NUVASHALAUNCHER_LOADER_VANILLA, &error);

  if (instance == NULL)
    g_error ("the test instance cannot be made: %s", error->message);

  return instance;
}

static NuvashaLauncherAccounts *
new_store (const char *name G_GNUC_UNUSED)
{
  NuvashaLauncherAccounts *store = nuvashalauncher_accounts_new ();
  nuvashalauncher_accounts_load_sync (store, NULL);
  return store;
}

static void
assert_log_has (NuvashaLauncher *launcher, const char *needle)
{
  g_autofree char *log = nuvashalauncher_launcher_get_log_text (launcher);

  if (strstr (log, needle) == NULL)
    g_error ("the log has no \"%s\":\n%s", needle, log);
}

static void
assert_log_lacks (NuvashaLauncher *launcher, const char *needle)
{
  g_autofree char *log = nuvashalauncher_launcher_get_log_text (launcher);

  if (strstr (log, needle) != NULL)
    g_error ("the log has \"%s\" where it should not:\n%s", needle, log);
}

/* A Microsoft account as it is after a sign-in: a profile, a token that
 * is good for another hour and a refresh token to trade for the next
 * one. */
static NuvashaLauncherAccount *
microsoft_account (gboolean with_refresh_token)
{
  NuvashaLauncherAccount *account = g_new0 (NuvashaLauncherAccount, 1);

  account->type = NUVASHALAUNCHER_ACCOUNT_MICROSOFT;
  account->id = g_strdup ("069a79f444e94726a5befca90e38aaf5");
  account->name = g_strdup ("Notch");
  account->uuid = g_strdup ("069a79f4-44e9-4726-a5be-fca90e38aaf5");
  account->access_token = g_strdup ("a-token-that-is-good-for-an-hour");
  account->expires_at = g_get_real_time () / 1000000 + 3600;

  if (with_refresh_token)
    account->refresh_token = g_strdup ("the-refresh-token");

  return account;
}

/* ---------------------------------------------------------- *
 * No account at all
 * ---------------------------------------------------------- */

/* A launch with no Microsoft account is refused: offline play is never a
   way around owning the game. Offline-only stores are refused too. */
static void
test_no_account_is_refused (void)
{
  g_autoptr (NuvashaLauncherInstance) instance = new_instance ();
  g_autoptr (NuvashaLauncherAccounts) accounts = new_store ("no-accounts.json");
  g_autoptr (NuvashaLauncher) launcher =
    nuvashalauncher_launcher_new (instance, NULL, accounts);

  g_assert_cmpint (nuvashalauncher_launcher_get_state (launcher), ==, NUVASHALAUNCHER_LAUNCH_STOPPED);

  nuvashalauncher_launcher_start (launcher);

  g_assert_cmpint (nuvashalauncher_launcher_get_state (launcher), ==, NUVASHALAUNCHER_LAUNCH_NEEDS_SIGN_IN);
  assert_log_has (launcher, "Sign in with a Microsoft account to play.");
  assert_log_lacks (launcher, "Minecraft:");
  g_assert_false (nuvashalauncher_launch_state_is_busy (nuvashalauncher_launcher_get_state (launcher)));

  /* A launcher without any accounts at all is refused the same way. */
  {
    g_autoptr (NuvashaLauncher) bare = nuvashalauncher_launcher_new (instance, NULL, NULL);

    g_assert_null (nuvashalauncher_launcher_get_accounts (bare));

    nuvashalauncher_launcher_start (bare);
    g_assert_cmpint (nuvashalauncher_launcher_get_state (bare), ==, NUVASHALAUNCHER_LAUNCH_NEEDS_SIGN_IN);
    assert_log_lacks (bare, "Minecraft:");
  }

  /* An offline account on its own does not make a launch possible. */
  {
    g_autoptr (NuvashaLauncherAccounts) offline_only = new_store ("offline-only.json");
    g_autoptr (NuvashaLauncherAccount) offline = NULL;
    g_autoptr (GError) error = NULL;

    offline = nuvashalauncher_account_new_offline ("OfflineOnly", &error);
    g_assert_no_error (error);

    if (nuvashalauncher_accounts_add (offline_only, offline, &error))
      {
        g_autoptr (NuvashaLauncher) other =
          nuvashalauncher_launcher_new (instance, NULL, offline_only);

        nuvashalauncher_launcher_start (other);
        g_assert_cmpint (nuvashalauncher_launcher_get_state (other), ==, NUVASHALAUNCHER_LAUNCH_NEEDS_SIGN_IN);
        assert_log_lacks (other, "Minecraft:");
        nuvashalauncher_accounts_flush_sync (offline_only, NULL);
        test_secret_store_remove_account ("OfflineOnly");
        test_secret_store_clear_active ();
      }
  }

  g_print ("ok - a launch without a Microsoft account is refused\n");
}

/* ---------------------------------------------------------- *
 * An account that has to sign in again
 * ---------------------------------------------------------- */

/* An account whose token has run out and cannot be traded for a new one
   is a state of its own: nothing is running, nothing is broken, and what
   the user has to do is written down where a launch shows it. */
static void
test_a_dead_token_asks_for_a_sign_in (void)
{
  g_autoptr (NuvashaLauncherInstance) instance = new_instance ();
  g_autoptr (NuvashaLauncherAccounts) accounts = new_store ("dead-token.json");
  g_autoptr (NuvashaLauncher) launcher =
    nuvashalauncher_launcher_new (instance, NULL, accounts);
  g_autoptr (NuvashaLauncherAccount) account = NULL;
  g_autoptr (GError) error = NULL;
  NuvashaLauncherAccount *active = NULL;
  Watch watch = { 0 };

  /* An account of a family whose Microsoft sign-in has gone: the token
     is there and already past its hour, and there is no refresh token
     behind it, which is what happens when a sign-in is revoked. */
  account = microsoft_account (FALSE);
  account->expires_at = g_get_real_time () / 1000000 - 10;

  g_assert_true (nuvashalauncher_accounts_add (accounts, account, &error));
  g_assert_no_error (error);

  nuvashalauncher_launcher_start (launcher);

  watch_until (&watch, launcher, NUVASHALAUNCHER_LAUNCH_NEEDS_SIGN_IN);

  g_assert_cmpint (nuvashalauncher_launcher_get_state (launcher), ==,
                   NUVASHALAUNCHER_LAUNCH_NEEDS_SIGN_IN);
  assert_log_has (launcher, "Sign in again");
  assert_log_lacks (launcher, "Notch");

  /* What goes with the state is the sentence the user is shown. */
  {
    const char *detail = nuvashalauncher_launcher_get_state_detail (launcher);

    g_assert_nonnull (detail);
    g_assert_nonnull (strstr (detail, "Sign in again"));
    g_assert_nonnull (strstr (detail, "Notch"));
  }

  /* A launch that needs a sign-in is not busy: nothing is running, and
     the user can start it again as soon as they have signed in. */
  g_assert_false (nuvashalauncher_launch_state_is_busy (nuvashalauncher_launcher_get_state (launcher)));

  /* The token that could not be traded is dropped from the store, so that
     the account says everywhere it is shown that it needs a sign-in
     rather than pretending to be ready. */
  active = nuvashalauncher_accounts_get_active (accounts);
  g_assert_nonnull (active);
  g_assert_null (active->access_token);
  g_assert_null (active->refresh_token);
  g_assert_cmpint (active->expires_at, ==, 0);

  /* The name and the UUID of the account are what it is: a token that is
     gone does not make the account a different one. */
  g_assert_cmpstr (active->name, ==, "Notch");
  g_assert_cmpstr (active->uuid, ==, "069a79f4-44e9-4726-a5be-fca90e38aaf5");

  /* And the token is not in the log: it never was, and now it is gone
     from the account as well. */
  assert_log_lacks (launcher, "a-token-that-is-good-for-an-hour");

  g_print ("ok - an account that cannot be refreshed needs a sign-in\n");
}

/* An account that is ready goes past the gate: the log says what the
   launch is preparing and the state is Preparing rather than Failed.
   The manifest request that follows is stopped again at once: what is
   being tested here is the gate, not the manifest. */
static void
test_a_ready_account_gets_past_the_gate (void)
{
  g_autoptr (NuvashaLauncherInstance) instance = new_instance ();
  g_autoptr (NuvashaLauncherAccounts) accounts = new_store ("ready.json");
  g_autoptr (NuvashaLauncher) launcher =
    nuvashalauncher_launcher_new (instance, NULL, accounts);
  g_autoptr (NuvashaLauncherAccount) account = microsoft_account (TRUE);
  g_autoptr (GError) error = NULL;

  g_assert_true (nuvashalauncher_accounts_add (accounts, account, &error));
  g_assert_no_error (error);

  g_assert_true (nuvashalauncher_instance_set_loader (instance, NUVASHALAUNCHER_LOADER_FABRIC,
                                                       "0.16.0", &error));
  g_assert_no_error (error);
  nuvashalauncher_launcher_start (launcher);

  /* Preparing means the account was good: a launch that stops at the
     account never gets there. */
  g_assert_cmpint (nuvashalauncher_launcher_get_state (launcher), ==,
                   NUVASHALAUNCHER_LAUNCH_PREPARING);
  assert_log_lacks (launcher, "no account to play as");
  assert_log_has (launcher, "Minecraft: 1.20.1");
  assert_log_has (launcher, "Mode: online");
  assert_log_has (launcher, "Components:");
  assert_log_has (launcher, "net.fabricmc.fabric-loader: 0.16.0");
  assert_log_lacks (launcher, "playing as");

  NuvashaLauncherAccount *stored = nuvashalauncher_accounts_get_active (accounts);
  gint64 now = g_get_real_time () / G_USEC_PER_SEC;
  g_assert_false (nuvashalauncher_account_refresh_due (stored, now));
  nuvashalauncher_accounts_start_refresh_timer (accounts);
  g_assert_false (nuvashalauncher_accounts_is_refreshing (accounts, stored->id));
  nuvashalauncher_launcher_stop (launcher);
  g_assert_true (nuvashalauncher_account_refresh_due (stored, now));

  g_print ("ok - a ready account is what a launch goes out with\n");
}

static void
test_launch_can_use_another_account (void)
{
  g_autoptr (NuvashaLauncherInstance) instance = new_instance ();
  g_autoptr (NuvashaLauncherAccounts) accounts = new_store ("launch-account.json");
  g_autoptr (NuvashaLauncher) launcher =
    nuvashalauncher_launcher_new (instance, NULL, accounts);
  g_autoptr (NuvashaLauncherAccount) first = NULL;
  g_autoptr (NuvashaLauncherAccount) second = NULL;
  g_autoptr (GError) error = NULL;

  first = nuvashalauncher_account_new_offline ("Alex", &error);
  g_assert_no_error (error);
  second = nuvashalauncher_account_new_offline ("Steve", &error);
  g_assert_no_error (error);
  g_assert_true (nuvashalauncher_accounts_add (accounts, first, &error));
  g_assert_no_error (error);
  g_assert_true (nuvashalauncher_accounts_add (accounts, second, &error));
  g_assert_no_error (error);
  g_assert_cmpstr (nuvashalauncher_accounts_get_active (accounts)->name, ==, "Steve");

  g_assert_true (nuvashalauncher_launcher_set_account (launcher, first->uuid, &error));
  g_assert_no_error (error);
  g_assert_cmpstr (nuvashalauncher_accounts_get_active (accounts)->name, ==, "Steve");

  g_print ("ok - a launch can use an account without changing the active one\n");
}

/* The name of the state is what a view shows, so it is part of what the
   launcher promises. */
static void
test_network_failure_preserves_tokens (void)
{
  g_autoptr (NuvashaLauncherInstance) instance = new_instance ();
  g_autoptr (NuvashaLauncherAccounts) accounts = new_store ("temporary-outage.json");
  g_autoptr (NuvashaLauncher) launcher =
    nuvashalauncher_launcher_new (instance, NULL, accounts);
  g_autoptr (NuvashaLauncherAccount) account = microsoft_account (TRUE);
  g_autoptr (GError) error = NULL;

  g_assert_true (nuvashalauncher_accounts_add (accounts, account, &error));
  g_assert_no_error (error);
  error = g_error_new_literal (NUVASHALAUNCHER_AUTH_ERROR,
    NUVASHALAUNCHER_AUTH_ERROR_NETWORK, "temporary network outage");
  launcher_auth_failed_for (launcher, NULL, error);
  NuvashaLauncherAccount *stored = nuvashalauncher_accounts_get_active (accounts);
  g_assert_nonnull (stored);
  g_assert_cmpstr (stored->access_token, ==, account->access_token);
  g_assert_cmpstr (stored->refresh_token, ==, account->refresh_token);
  g_assert_cmpint (stored->expires_at, ==, account->expires_at);
  g_assert_cmpint (nuvashalauncher_launcher_get_state (launcher), ==, NUVASHALAUNCHER_LAUNCH_FAILED);
  g_assert_cmpstr (nuvashalauncher_launcher_get_state_detail (launcher), ==,
                   "The connection failed. Check your internet connection and try again.");
  g_clear_error (&error);
  gboolean slow = FALSE;
  nuvashalauncher_auth_polling_error ("{\"error\":\"server_error\"}", -1, &slow, &error);
  g_assert_error (error, NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_SERVICE);
  launcher_auth_failed_for (launcher, NULL, error);
  stored = nuvashalauncher_accounts_get_active (accounts);
  g_assert_cmpstr (stored->access_token, ==, account->access_token);
  g_assert_cmpstr (stored->refresh_token, ==, account->refresh_token);
  g_assert_cmpint (nuvashalauncher_launcher_get_state (launcher), ==, NUVASHALAUNCHER_LAUNCH_FAILED);
  g_print ("ok - temporary authentication outages preserve saved credentials\n");
}

static void
test_the_state_has_a_name (void)
{
  g_assert_cmpstr (nuvashalauncher_launch_state_to_string (NUVASHALAUNCHER_LAUNCH_NEEDS_SIGN_IN), ==,
                   "Needs sign-in");
  g_assert_cmpstr (nuvashalauncher_launch_state_to_string (NUVASHALAUNCHER_LAUNCH_PREPARING), ==,
                   "Preparing");
  g_assert_cmpstr (nuvashalauncher_launch_state_to_string (NUVASHALAUNCHER_LAUNCH_FAILED), ==,
                   "Failed");
  g_assert_false (nuvashalauncher_launch_state_is_busy (NUVASHALAUNCHER_LAUNCH_NEEDS_SIGN_IN));
  g_assert_true (nuvashalauncher_launch_state_is_busy (NUVASHALAUNCHER_LAUNCH_PREPARING));

  g_print ("ok - the sign-in state is a state with a name\n");
}

int
main (void)
{
  g_autofree char *directory = NULL;

  g_setenv ("NUVASHALAUNCHER_TEST_SECRET_STORE", "1", TRUE);
  g_print ("# Launcher account tests\n");

  directory = g_dir_make_tmp ("nuvashalauncher-launcher-account-XXXXXX", NULL);

  if (directory == NULL)
    g_error ("a temporary directory cannot be made");

  root = directory;

  g_assert_true (nuvashalauncher_offline_username_is_valid ("x"));
  g_assert_true (nuvashalauncher_offline_username_is_valid ("0123456789_abCDE"));
  g_assert_false (nuvashalauncher_offline_username_is_valid ("0123456789_abCDEF"));
  g_assert_false (nuvashalauncher_offline_username_is_valid ("bad name"));
  g_assert_false (nuvashalauncher_offline_username_is_valid ("josé"));
  g_assert_false (nuvashalauncher_offline_username_is_valid (""));
  g_assert_false (nuvashalauncher_offline_username_is_valid (NULL));
  test_no_account_is_refused ();
  test_a_dead_token_asks_for_a_sign_in ();
  test_a_ready_account_gets_past_the_gate ();
  test_launch_can_use_another_account ();
  test_network_failure_preserves_tokens ();
  test_the_state_has_a_name ();

  /* These tests exercise persistence with fixed identities. Do not leave
   * their Secret Service items in the developer's keyring or in later test
   * processes. */
  test_secret_store_remove_account ("069a79f444e94726a5befca90e38aaf5");
  test_secret_store_remove_account ("Alex");
  test_secret_store_remove_account ("Steve");
  test_secret_store_clear_active ();
  nuvashalauncher_fs_remove_tree (root);

  return EXIT_SUCCESS;
}
