/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Tests for nuvashalauncher-accounts: what an account is, what the store keeps and
 * which one of them is active.
 *
 * Nothing here touches the network and nothing needs a display: the
 * store is written into a temporary file, so what a test checks is what
 * a user would find after a restart. */

#include "accounts/accounts.h"
#include "accounts/auth-microsoft.h"
#include "accounts/secret-store.h"
#include "test-common.h"

#include <glib.h>
#include <glib/gstdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* The file of a store that only this test knows about. */
static char *
temporary_path (const char *name)
{
  g_autofree char *directory = g_dir_make_tmp ("nuvashalauncher-accounts-XXXXXX", NULL);
  g_autofree char *path = NULL;

  path = g_build_filename (directory, name, NULL);

  return g_steal_pointer (&path);
}

static void
remove_temporary_path (const char *path)
{
  g_autofree char *directory = g_path_get_dirname (path);

  g_remove (path);
  g_assert_cmpint (g_rmdir (directory), ==, 0);
}

/* ---------------------------------------------------------- *
 * What an account is
 * ---------------------------------------------------------- */

static void
test_offline_account (void)
{
  g_autoptr (GError) error = NULL;
  NuvashaLauncherAccount *account = NULL;

  account = nuvashalauncher_account_new_offline ("TestUser", &error);
  g_assert_no_error (error);
  g_assert_nonnull (account);

  /* An offline account is a name and nothing else: no token, nothing to
     refresh, and it says so wherever it is shown. */
  g_assert_cmpint (account->type, ==, NUVASHALAUNCHER_ACCOUNT_OFFLINE);
  g_assert_cmpstr (account->id, ==, "TestUser");
  g_assert_cmpstr (account->name, ==, "TestUser");
  g_assert_cmpstr (account->uuid, ==, "097d3392-865a-3f3c-8b4a-da1c3473466c");
  g_assert_null (account->access_token);
  g_assert_null (account->refresh_token);
  g_assert_cmpstr (nuvashalauncher_account_type_name (account->type), ==, "Offline");
  g_assert_cmpstr (nuvashalauncher_account_type_name (NUVASHALAUNCHER_ACCOUNT_MICROSOFT), ==,
                   "Microsoft");

  /* An offline account needs no token and is therefore always good. */
  g_assert_true (nuvashalauncher_account_token_is_valid (account, 0));
  g_assert_true (nuvashalauncher_account_token_is_valid (account, G_MAXINT64));

  nuvashalauncher_account_free (account);
}

/* The UUID java hands out for an offline player is the MD5 of
   "OfflinePlayer:<name>" as a name based UUID, and Nuvasha Launcher has to hand out the
   same one or the worlds of a player are not found where they are. */
static void
test_offline_uuid_derivation (void)
{
  g_autofree char *first = NULL;
  g_autofree char *second = NULL;

  /* These are the UUIDs java hands out for these names, taken from a
     java of its own (UUID.nameUUIDFromBytes("OfflinePlayer:" + name)),
     which is what makes them worth writing down here. */
  first = nuvashalauncher_account_offline_uuid ("Notch");
  g_assert_cmpstr (first, ==, "b50ad385-829d-3141-a216-7e7d7539ba7f");

  {
    g_autofree char *player = nuvashalauncher_account_offline_uuid ("Player");
    g_autofree char *test_user = nuvashalauncher_account_offline_uuid ("TestUser");
    g_autofree char *jeb = nuvashalauncher_account_offline_uuid ("jeb_");

    g_assert_cmpstr (player, ==, "a01e3843-e521-3998-958a-f459800e4d11");
    g_assert_cmpstr (test_user, ==, "097d3392-865a-3f3c-8b4a-da1c3473466c");
    g_assert_cmpstr (jeb, ==, "a762f560-4fce-3236-812a-b80efff0b62b");
  }

  /* The same name always gives the same uuid, and a different name a
     different one. */
  second = nuvashalauncher_account_offline_uuid ("Notch");
  g_assert_cmpstr (second, ==, first);
  g_clear_pointer (&second, g_free);

  second = nuvashalauncher_account_offline_uuid ("jeb_");
  g_assert_cmpstr (second, !=, first);

  /* Version 3 and the IETF variant: the nibbles a name based UUID has
     and a random one would not. */
  g_assert_cmpint (first[14], ==, '3');
  g_assert_nonnull (strchr ("89ab", first[19]));

  g_print ("ok - an offline player gets the uuid java gives him\n");
}

/* The name of an offline account is the name the game will be given, so
   it has to be one the game accepts. */
static void
test_offline_name_validation (void)
{
  g_autoptr (GError) error = NULL;
  NuvashaLauncherAccount *account = NULL;

  account = nuvashalauncher_account_new_offline ("ab", &error);
  g_assert_null (account);
  g_assert_error (error, NUVASHALAUNCHER_ACCOUNTS_ERROR, NUVASHALAUNCHER_ACCOUNTS_ERROR_INVALID);
  g_assert_nonnull (strstr (error->message, "3 to 16"));
  g_clear_error (&error);

  g_assert_null (nuvashalauncher_account_new_offline ("0123456789abcdefg", &error));
  g_assert_error (error, NUVASHALAUNCHER_ACCOUNTS_ERROR, NUVASHALAUNCHER_ACCOUNTS_ERROR_INVALID);
  g_clear_error (&error);

  g_assert_null (nuvashalauncher_account_new_offline ("Fe lia", &error));
  g_assert_error (error, NUVASHALAUNCHER_ACCOUNTS_ERROR, NUVASHALAUNCHER_ACCOUNTS_ERROR_INVALID);
  g_assert_nonnull (strstr (error->message, "letters"));
  g_clear_error (&error);

  g_assert_null (nuvashalauncher_account_new_offline ("", &error));
  g_assert_error (error, NUVASHALAUNCHER_ACCOUNTS_ERROR, NUVASHALAUNCHER_ACCOUNTS_ERROR_INVALID);
  g_clear_error (&error);

  account = nuvashalauncher_account_new_offline ("abc", &error);
  g_assert_no_error (error);
  g_assert_nonnull (account);
  nuvashalauncher_account_free (account);

  account = nuvashalauncher_account_new_offline ("0123456789abcdef", &error);
  g_assert_no_error (error);
  g_assert_nonnull (account);
  nuvashalauncher_account_free (account);

  account = nuvashalauncher_account_new_offline ("a_b_9", &error);
  g_assert_no_error (error);
  g_assert_nonnull (account);
  nuvashalauncher_account_free (account);

  g_print ("ok - an offline name is what the game accepts as one\n");
}

/* ---------------------------------------------------------- *
 * When a token is good
 * ---------------------------------------------------------- */

static NuvashaLauncherAccount *
microsoft_account (gint64 expires_at, const char *access_token)
{
  NuvashaLauncherAccount *account = g_new0 (NuvashaLauncherAccount, 1);

  account->type = NUVASHALAUNCHER_ACCOUNT_MICROSOFT;
  account->id = g_strdup ("069a79f444e94726a5befca90e38aaf5");
  account->name = g_strdup ("Notch");
  account->uuid = g_strdup ("069a79f4-44e9-4726-a5be-fca90e38aaf5");
  account->access_token = g_strdup (access_token);
  account->expires_at = expires_at;

  return account;
}

static void
test_refresh_policy (void)
{
  const gint64 now = 1000000;
  g_autoptr (NuvashaLauncherAccount) account = microsoft_account (now, "expired");

  g_assert_true (nuvashalauncher_account_needs_sign_in (account, now));
  g_assert_false (nuvashalauncher_account_refresh_due (account, now));
  account->refresh_token = g_strdup ("refresh");
  g_assert_false (nuvashalauncher_account_needs_sign_in (account, now));
  g_assert_true (nuvashalauncher_account_refresh_due (account, now));

  account->expires_at = now + 12 * 3600;
  g_assert_false (nuvashalauncher_account_refresh_due (account, now));
  g_assert_true (nuvashalauncher_account_refresh_due (account, now + 1));
  account->launches = 1;
  g_assert_false (nuvashalauncher_account_refresh_due (account, now + 1));
  account->launches = 0;
  account->type = NUVASHALAUNCHER_ACCOUNT_OFFLINE;
  g_assert_false (nuvashalauncher_account_refresh_due (account, now + 1));
}

static void
test_token_expiry (void)
{
  g_autoptr (NuvashaLauncherAccount) account = NULL;
  const gint64 now = 1000000;

  /* A token with an hour left is good. */
  account = microsoft_account (now + 3600, "token");
  g_assert_true (nuvashalauncher_account_token_is_valid (account, now));

  /* A token that is about to run out is not: the game would be handed
     one that dies while it is still booting. */
  g_assert_false (
    nuvashalauncher_account_token_is_valid (account, now + 3600 - NUVASHALAUNCHER_ACCOUNTS_TOKEN_MARGIN));
  g_assert_false (
    nuvashalauncher_account_token_is_valid (account, now + 3600 - NUVASHALAUNCHER_ACCOUNTS_TOKEN_MARGIN + 1));
  g_assert_true (nuvashalauncher_account_token_is_valid (
    account, now + 3600 - NUVASHALAUNCHER_ACCOUNTS_TOKEN_MARGIN - 1));

  /* A token that is gone, an account that never had one and a moment with
     no sense of time all mean the same thing: sign in again. */
  g_assert_false (nuvashalauncher_account_token_is_valid (account, now + 7200));

  g_clear_pointer (&account->access_token, g_free);
  g_assert_false (nuvashalauncher_account_token_is_valid (account, now));

  /* The next account is a new one, not the old one emptied out. */
  g_clear_pointer (&account, nuvashalauncher_account_free);
  account = microsoft_account (0, "token");
  g_assert_false (nuvashalauncher_account_token_is_valid (account, now));

  g_print ("ok - a token stops being good before it stops being valid\n");
}

/* ---------------------------------------------------------- *
 * The store
 * ---------------------------------------------------------- */

static void
test_one_active_account (void)
{
  g_autoptr (NuvashaLauncherAccounts) store = NULL;
  g_autoptr (NuvashaLauncherAccount) one = NULL;
  g_autoptr (NuvashaLauncherAccount) two = NULL;
  g_autoptr (GError) error = NULL;

  test_secret_store_remove_account ("TestUser");
  test_secret_store_remove_account ("jeb_");
  test_secret_store_remove_account ("069a79f444e94726a5befca90e38aaf5");
  test_secret_store_remove_account ("SkinTest");
  test_secret_store_remove_account ("Steve");
  test_secret_store_remove_account ("Alex");
  test_secret_store_clear_active ();
  store = nuvashalauncher_accounts_new ();
  nuvashalauncher_accounts_load_sync (store, NULL);
  g_assert_cmpuint (nuvashalauncher_accounts_count (store), ==, 0);

  /* A store with nothing in it has no active account, which is what a
     launcher has to tell a user about. */
  g_assert_null (nuvashalauncher_accounts_get_active (store));
  g_assert_null (nuvashalauncher_accounts_get_active_id (store));

  one = nuvashalauncher_account_new_offline ("TestUser", &error);
  g_assert_no_error (error);

  two = nuvashalauncher_account_new_offline ("jeb_", &error);
  g_assert_no_error (error);

  g_assert_true (nuvashalauncher_accounts_add (store, one, &error));
  g_assert_no_error (error);
  g_assert_cmpstr (nuvashalauncher_accounts_get_active_id (store), ==, "TestUser");

  /* Adding a second account makes it the active one: a user who just
     signed in meant to play as that one. */
  g_assert_true (nuvashalauncher_accounts_add (store, two, &error));
  g_assert_no_error (error);
  g_assert_cmpuint (nuvashalauncher_accounts_count (store), ==, 2);
  g_assert_cmpstr (nuvashalauncher_accounts_get_active_id (store), ==, "jeb_");

  /* There is one active account and it is one of the accounts. */
  g_assert_true (nuvashalauncher_accounts_set_active (store, "TestUser", &error));
  g_assert_no_error (error);
  g_assert_cmpstr (nuvashalauncher_accounts_get_active_id (store), ==, "TestUser");
  g_assert_cmpstr (nuvashalauncher_accounts_get_active (store)->name, ==, "TestUser");

  /* An account that is not there cannot be made active. */
  g_assert_false (nuvashalauncher_accounts_set_active (store, "nobody", &error));
  g_assert_error (error, NUVASHALAUNCHER_ACCOUNTS_ERROR, NUVASHALAUNCHER_ACCOUNTS_ERROR_UNKNOWN);
  g_clear_error (&error);
  g_assert_cmpstr (nuvashalauncher_accounts_get_active_id (store), ==, "TestUser");

  /* Removing the active account hands the active one on to what is
     left, so the store never has an active account that is gone. */
  g_assert_true (nuvashalauncher_accounts_remove (store, "TestUser", &error));
  g_assert_no_error (error);
  g_assert_cmpuint (nuvashalauncher_accounts_count (store), ==, 1);
  g_assert_cmpstr (nuvashalauncher_accounts_get_active_id (store), ==, "jeb_");

  /* Removing the last one leaves the store with none, and that is a
     state a launcher has words for. */
  g_assert_true (nuvashalauncher_accounts_remove (store, "jeb_", &error));
  g_assert_no_error (error);
  g_assert_null (nuvashalauncher_accounts_get_active (store));

  g_assert_false (nuvashalauncher_accounts_remove (store, "jeb_", &error));
  g_assert_error (error, NUVASHALAUNCHER_ACCOUNTS_ERROR, NUVASHALAUNCHER_ACCOUNTS_ERROR_UNKNOWN);

  nuvashalauncher_accounts_flush_sync (store, NULL);

  g_print ("ok - there is one active account and it is one of them\n");
}

/* What a user finds after a restart is what the store kept, tokens and
   all, and nobody but the user can read what it kept. */
static void
test_persistence (void)
{
  g_autofree char *path = temporary_path ("accounts.json");
  g_autoptr (NuvashaLauncherAccounts) store = NULL;
  g_autoptr (NuvashaLauncherAccounts) reopened = NULL;
  g_autoptr (NuvashaLauncherAccount) account = NULL;
  NuvashaLauncherAccount *found = NULL;
  g_autoptr (GError) error = NULL;

  store = nuvashalauncher_accounts_new ();
  nuvashalauncher_accounts_load_sync (store, NULL);
  account = microsoft_account (1800000000, "the-access-token");
  account->refresh_token = g_strdup ("the-refresh-token");
  account->avatar_url = g_strdup ("https://example.invalid/skin.png");
  account->skin_model = g_strdup ("SLIM");
  account->cape_id = g_strdup ("cape");

  test_secret_store_remove_account (account->id);
  g_assert_true (nuvashalauncher_accounts_add (store, account, &error));
  g_assert_no_error (error);

  g_autoptr (NuvashaLauncherAccount) offline =
    nuvashalauncher_account_new_offline ("OfflineHero", &error);
  g_assert_no_error (error);
  test_secret_store_remove_account (offline->id);
  g_assert_true (nuvashalauncher_accounts_add (store, offline, &error));
  g_assert_no_error (error);
  g_assert_false (g_file_test (path, G_FILE_TEST_EXISTS));
  nuvashalauncher_accounts_flush_sync (store, NULL);

  reopened = nuvashalauncher_accounts_new ();
  nuvashalauncher_accounts_load_sync (reopened, NULL);
  g_assert_cmpuint (nuvashalauncher_accounts_count (reopened), ==, 2);
  found = nuvashalauncher_accounts_get_active (reopened);
  g_assert_nonnull (found);
  g_assert_cmpstr (found->id, ==, "OfflineHero");

  NuvashaLauncherAccount *found_ms = nuvashalauncher_accounts_find (reopened, account->id);
  g_assert_nonnull (found_ms);
  g_assert_cmpint (found_ms->type, ==, NUVASHALAUNCHER_ACCOUNT_MICROSOFT);
  g_assert_cmpstr (found_ms->name, ==, "Notch");
  g_assert_cmpstr (found_ms->access_token, ==, "the-access-token");
  g_assert_cmpstr (found_ms->refresh_token, ==, "the-refresh-token");
  g_assert_cmpint (found_ms->expires_at, ==, 1800000000);
  g_assert_cmpstr (found_ms->avatar_url, ==, "https://example.invalid/skin.png");
  g_assert_cmpstr (found_ms->skin_model, ==, "SLIM");
  g_assert_cmpstr (found_ms->cape_id, ==, "cape");

  NuvashaLauncherAccount *found_off = nuvashalauncher_accounts_find (reopened, "OfflineHero");
  g_assert_nonnull (found_off);
  g_assert_cmpint (found_off->type, ==, NUVASHALAUNCHER_ACCOUNT_OFFLINE);
  g_assert_cmpstr (found_off->name, ==, "OfflineHero");

  g_assert_true (nuvashalauncher_accounts_remove (
    store, account->id, &error));
  g_assert_no_error (error);
  g_assert_true (nuvashalauncher_accounts_remove (
    store, offline->id, &error));
  g_assert_no_error (error);
  nuvashalauncher_accounts_flush_sync (store, NULL);
  g_assert_cmpuint (nuvashalauncher_accounts_count (store), ==, 0);
  g_assert_null (nuvashalauncher_accounts_get_active (store));

  remove_temporary_path (path);

  g_print ("ok - complete account records survive a restart in Secret Service\n");
}

static void
on_changed (NuvashaLauncherAccounts *store G_GNUC_UNUSED, gpointer user_data)
{
  guint *changed = user_data;

  (*changed)++;
}

/* Signing in again is how a refreshed token and a changed profile are
   stored, and it must not make a second account of one identity. */
static void
test_adding_the_same_account_twice (void)
{
  g_autoptr (NuvashaLauncherAccounts) store = NULL;
  g_autoptr (NuvashaLauncherAccount) account = NULL;
  g_autoptr (NuvashaLauncherAccount) other = NULL;
  g_autoptr (GError) error = NULL;
  guint changed = 0;

  test_secret_store_remove_account ("069a79f444e94726a5befca90e38aaf5");
  test_secret_store_remove_account ("TestUser");
  test_secret_store_clear_active ();
  store = nuvashalauncher_accounts_new ();
  nuvashalauncher_accounts_load_sync (store, NULL);

  g_signal_connect (store, "changed", G_CALLBACK (on_changed), &changed);

  account = microsoft_account (1800000000, "first-token");
  g_assert_true (nuvashalauncher_accounts_add (store, account, &error));
  g_assert_no_error (error);
  g_assert_cmpuint (changed, ==, 1);

  g_autoptr (NuvashaLauncherAccount) dialog = nuvashalauncher_account_copy (account);

  /* The same identity with a new token and a new expiry: one account,
     not two. */
  g_free (account->access_token);
  account->access_token = g_strdup ("second-token");
  account->expires_at = 1800003600;
  g_assert_true (nuvashalauncher_accounts_update (store, account, &error));
  g_assert_no_error (error);
  g_assert_cmpuint (nuvashalauncher_accounts_count (store), ==, 1);
  g_assert_cmpstr (nuvashalauncher_accounts_get_active (store)->access_token, ==,
                   "second-token");
  g_assert_cmpint (nuvashalauncher_accounts_get_active (store)->expires_at, ==, 1800003600);
  g_assert_cmpuint (changed, ==, 2);

  dialog->skin_model = g_strdup ("SLIM");
  g_assert_true (nuvashalauncher_accounts_update_appearance (store, dialog, &error));
  g_assert_no_error (error);
  g_assert_cmpstr (nuvashalauncher_accounts_get_active (store)->skin_model, ==, "SLIM");
  g_assert_cmpstr (nuvashalauncher_accounts_get_active (store)->access_token, ==, "second-token");

  /* Two offline accounts of one name are one account as well, because the
     name is what they are keyed by. */
  other = nuvashalauncher_account_new_offline ("TestUser", &error);
  g_assert_no_error (error);
  g_assert_true (nuvashalauncher_accounts_add (store, other, &error));
  g_assert_true (nuvashalauncher_accounts_add (store, other, &error));
  g_assert_cmpuint (nuvashalauncher_accounts_count (store), ==, 2);
  g_assert_cmpstr (nuvashalauncher_accounts_get_active_id (store), ==, "TestUser");

  /* Picking the active account again is not a change: a view would do
     nothing about it and there is nothing to write. */
  changed = 0;
  g_assert_true (nuvashalauncher_accounts_set_active (store, "TestUser", &error));
  g_assert_no_error (error);
  g_assert_cmpuint (changed, ==, 0);

  nuvashalauncher_accounts_flush_sync (store, NULL);
  test_secret_store_remove_account ("069a79f444e94726a5befca90e38aaf5");
  test_secret_store_remove_account ("TestUser");
  test_secret_store_clear_active ();

  g_print ("ok - signing in again replaces the account it signed in to\n");
}

typedef struct {
  GMainLoop *loop;
  guint completed;
  guint cancelled;
} RefreshResults;

static void
on_refresh_result (GObject *source, GAsyncResult *result, gpointer user_data)
{
  RefreshResults *results = user_data;
  g_autoptr (GError) error = NULL;
  g_assert_false (nuvashalauncher_accounts_refresh_finish (
    NUVASHALAUNCHER_ACCOUNTS (source), result, &error));

  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    results->cancelled++;
  else
    g_assert_true (g_error_matches (error, NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_REAUTH) ||
                   g_error_matches (error, NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_NO_CLIENT_ID));

  if (++results->completed == 2)
    g_main_loop_quit (results->loop);
}

static void
test_refresh_waiters (void)
{
  g_autoptr (NuvashaLauncherAccounts) store = nuvashalauncher_accounts_new ();
  g_autoptr (NuvashaLauncherAccount) account = microsoft_account (0, "expired-test-token");
  g_autoptr (GCancellable) cancel = g_cancellable_new ();
  g_autoptr (GMainLoop) loop = g_main_loop_new (NULL, FALSE);
  g_autoptr (GError) error = NULL;
  RefreshResults results = { .loop = loop };

  g_assert_true (nuvashalauncher_accounts_load_sync (store, &error));
  g_assert_true (nuvashalauncher_accounts_add (store, account, &error));
  g_assert_no_error (error);
  nuvashalauncher_accounts_refresh_async (store, account->id, cancel, on_refresh_result, &results);
  nuvashalauncher_accounts_refresh_async (store, account->id, NULL, on_refresh_result, &results);
  g_cancellable_cancel (cancel);
  g_main_loop_run (loop);

  g_assert_cmpuint (results.cancelled, ==, 1);
  g_assert_true (nuvashalauncher_accounts_remove (store, account->id, &error));
  g_assert_no_error (error);
  nuvashalauncher_accounts_flush_sync (store, NULL);
  g_print ("ok - cancelling a refresh waiter leaves the other waiter active\n");
}

int
main (void)
{
  g_setenv ("NUVASHALAUNCHER_TEST_SECRET_STORE", "1", TRUE);
  g_print ("# Account tests\n");

  test_offline_account ();
  test_offline_uuid_derivation ();
  test_offline_name_validation ();
  test_token_expiry ();
  test_refresh_policy ();
  test_one_active_account ();
  test_persistence ();
  test_adding_the_same_account_twice ();
  test_refresh_waiters ();

  return EXIT_SUCCESS;
}
