/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* NuvashaLauncherAccounts: the accounts a user can play as, and which one is active.
 *
 * There are two kinds of account and neither of them is a password:
 *
 *   Offline     a name and nothing else. The game is told that name and
 *               the UUID java hands out for it ("OfflinePlayer:<name>" as
 *               a name based UUID), which is what the game does when it is
 *               run without an account. Anyone can make one, and it is
 *               labelled as offline everywhere it is shown.
 *
 *   Microsoft   a real Microsoft account, signed in through the device
 *               code flow and traded for a Minecraft profile by
 *               nuvashalauncher-auth-microsoft.h. Stored data includes the profile (name
 *               and UUID), the access token with the moment it stops
 *               being good and the refresh token that trades for a new
 *               one. No password is ever asked for or kept.
 *
 * Exactly one account is active, and it is the one the launcher runs the
 * game as. Tokens are never logged or printed in an error. Account records,
 * including offline accounts and cosmetic selections, are stored in the
 * desktop Secret Service. */

#ifndef NUVASHALAUNCHER_ACCOUNTS_H
#define NUVASHALAUNCHER_ACCOUNTS_H

#include <gio/gio.h>
#include <json-glib/json-glib.h>

G_BEGIN_DECLS

#define NUVASHALAUNCHER_ACCOUNTS_ERROR (nuvashalauncher_accounts_error_quark ())

typedef enum {
  NUVASHALAUNCHER_ACCOUNTS_ERROR_IO,      /* the file cannot be read or written */
  NUVASHALAUNCHER_ACCOUNTS_ERROR_INVALID, /* invalid account data */
  NUVASHALAUNCHER_ACCOUNTS_ERROR_UNKNOWN,  /* there is no such account */
  NUVASHALAUNCHER_ACCOUNTS_ERROR_IN_USE
} NuvashaLauncherAccountsError;

GQuark nuvashalauncher_accounts_error_quark (void);

/* How far ahead of its expiry a token stops being good: the game would
 * be handed a token that dies while it is still booting. */
#define NUVASHALAUNCHER_ACCOUNTS_TOKEN_MARGIN 60

typedef enum {
  NUVASHALAUNCHER_ACCOUNT_OFFLINE,   /* a name and nothing else */
  NUVASHALAUNCHER_ACCOUNT_MICROSOFT  /* signed in with a Microsoft account */
} NuvashaLauncherAccountType;

/* One account. @id is the store key: the UUID of the
 * Minecraft profile for a Microsoft account, the name for an offline one,
 * which is what makes two offline accounts of one name one account.
 *
 * A token is not something to read: @expires_at is 0 when there is none
 * and @access_token is NULL when it is gone, which is the state a
 * Microsoft account is put in when its refresh failed and the user has to
 * sign in again. */
typedef struct {
  NuvashaLauncherAccountType type;

  char *id;
  char *name;         /* player name passed to the game */
  char *uuid;         /* dashed and lowercase, as the game is given it */

  char *access_token; /* a Microsoft account only */
  gint64 expires_at;  /* unix seconds; 0 when there is no token */
  char *refresh_token;
  guint launches;     /* runtime only, includes games preparing to start */

  char *avatar_url;   /* when the profile published one */
  char *skin_model;   /* CLASSIC or SLIM */
  char *cape_id;      /* currently selected cape, or NULL */
  char *cape_alias;   /* display name of currently selected cape, or NULL */
  char *cape_url;     /* texture URL of currently selected cape, or NULL */
} NuvashaLauncherAccount;

void nuvashalauncher_account_free (NuvashaLauncherAccount *account);
void nuvashalauncher_secure_clear_string (char **str_ptr);

G_DEFINE_AUTOPTR_CLEANUP_FUNC (NuvashaLauncherAccount, nuvashalauncher_account_free)

/* (transfer full). The name has to be one java accepts as a player name:
 * 3 to 16 characters of letters, digits and underscores, or this fails
 * with NUVASHALAUNCHER_ACCOUNTS_ERROR_INVALID saying which of the two it is. */
NuvashaLauncherAccount *nuvashalauncher_account_new_offline (const char *name, GError **error);

/* (transfer full) */
NuvashaLauncherAccount *nuvashalauncher_account_copy (const NuvashaLauncherAccount *account);

/* Boxed account type used by signals. */
#define NUVASHALAUNCHER_TYPE_ACCOUNT (nuvashalauncher_account_get_type ())
GType nuvashalauncher_account_get_type (void);

/* Human-readable account type: "Microsoft" or "Offline". */
const char *nuvashalauncher_account_type_name (NuvashaLauncherAccountType type);

/* TRUE when the account can be played as at @now: an offline account
   always can, and a Microsoft account can while its access token has not
   come within NUVASHALAUNCHER_ACCOUNTS_TOKEN_MARGIN seconds of its expiry. */
gboolean nuvashalauncher_account_token_is_valid (const NuvashaLauncherAccount *account, gint64 now);

/* The UUID java hands out for an offline player: the MD5 of
 * "OfflinePlayer:<name>" as a name based UUID, which means the version
 * nibble is 3 and the variant bits are the IETF ones. (transfer full) */
char *nuvashalauncher_account_offline_uuid (const char *name);

typedef struct _NuvashaLauncherAccounts NuvashaLauncherAccounts;

#define NUVASHALAUNCHER_TYPE_ACCOUNTS (nuvashalauncher_accounts_get_type ())

G_DECLARE_FINAL_TYPE (NuvashaLauncherAccounts, nuvashalauncher_accounts, NUVASHALAUNCHER, ACCOUNTS, GObject)

/* Emitted when the list, active account, or account tokens change, or when
 * queued Secret Service writes become idle. */
enum {
  NUVASHALAUNCHER_ACCOUNTS_SIGNAL_CHANGED,
  NUVASHALAUNCHER_ACCOUNTS_SIGNAL_WRITES_IDLE,
  NUVASHALAUNCHER_ACCOUNTS_N_SIGNALS
};

/* Returns immediately with an empty store; call
 * nuvashalauncher_accounts_load_async() (or _load_sync() in CLI/tests) to
 * populate it from the Secret Service. (transfer full) */
NuvashaLauncherAccounts *nuvashalauncher_accounts_new (void);

void     nuvashalauncher_accounts_load_async (NuvashaLauncherAccounts *self,
                                              GCancellable            *cancellable,
                                              GAsyncReadyCallback      callback,
                                              gpointer                 user_data);
gboolean nuvashalauncher_accounts_load_finish (NuvashaLauncherAccounts  *self,
                                               GAsyncResult             *result,
                                               GError                  **error);

/* TRUE while any async Secret Service write is queued or in flight. */
gboolean nuvashalauncher_accounts_has_pending_writes (NuvashaLauncherAccounts *self);

void     nuvashalauncher_accounts_flush_async (NuvashaLauncherAccounts *self,
                                               GCancellable            *cancellable,
                                               GAsyncReadyCallback      callback,
                                               gpointer                 user_data);
gboolean nuvashalauncher_accounts_flush_finish (NuvashaLauncherAccounts  *self,
                                                GAsyncResult             *result,
                                                GError                  **error);

/* Convenience GMainLoop wrappers around the async APIs for CLI commands and tests. */
gboolean nuvashalauncher_accounts_load_sync  (NuvashaLauncherAccounts  *self,
                                              GError                  **error);
gboolean nuvashalauncher_accounts_flush_sync (NuvashaLauncherAccounts  *self,
                                              GError                  **error);

/* (transfer none) The accounts in the order they were added, as
   NuvashaLauncherAccount* this store keeps. */
GPtrArray *nuvashalauncher_accounts_list (NuvashaLauncherAccounts *self);

guint nuvashalauncher_accounts_count (NuvashaLauncherAccounts *self);

/* TRUE when at least one Microsoft account is stored. */
gboolean nuvashalauncher_accounts_has_microsoft (NuvashaLauncherAccounts *self);

/* Return the active account, or NULL when none is selected. */
NuvashaLauncherAccount *nuvashalauncher_accounts_get_active (NuvashaLauncherAccounts *self);

const char *nuvashalauncher_accounts_get_active_id (NuvashaLauncherAccounts *self);

/* Makes @id the active account, which is the only one that can be.
   NUVASHALAUNCHER_ACCOUNTS_ERROR_UNKNOWN when there is no such account. */
gboolean nuvashalauncher_accounts_set_active (NuvashaLauncherAccounts *self, const char *id,
                                  GError **error);

/* The account @id, or NULL. */
NuvashaLauncherAccount *nuvashalauncher_accounts_find (NuvashaLauncherAccounts *self, const char *id);

/* Adds an account and makes it the active one, since a user who just
   signed in meant to play as it. Adding the identity of an account that
   is already there replaces it, which is how a refreshed token or a
   changed profile is stored. */
gboolean nuvashalauncher_accounts_add (NuvashaLauncherAccounts *self, const NuvashaLauncherAccount *account,
                           GError **error);

gboolean nuvashalauncher_accounts_update_appearance (NuvashaLauncherAccounts *self,
                                                     const NuvashaLauncherAccount *appearance,
                                                     GError **error);

/* Replace an existing account without switching the active account. */
gboolean nuvashalauncher_accounts_update (NuvashaLauncherAccounts *self, const NuvashaLauncherAccount *account,
                              GError **error);

gboolean nuvashalauncher_account_needs_sign_in (const NuvashaLauncherAccount *account, gint64 now);
gboolean nuvashalauncher_account_refresh_due (const NuvashaLauncherAccount *account, gint64 now);
void nuvashalauncher_accounts_start_refresh_timer (NuvashaLauncherAccounts *self);
gboolean nuvashalauncher_accounts_is_refreshing (NuvashaLauncherAccounts *self, const char *id);

/* A pending Microsoft refresh is shared among callers for the same account.
 * Cancellation affects the caller's result, not the other callers or the refresh. */
void nuvashalauncher_accounts_refresh_async (NuvashaLauncherAccounts *self,
                                            const char *id,
                                            GCancellable *cancellable,
                                            GAsyncReadyCallback callback,
                                            gpointer user_data);
gboolean nuvashalauncher_accounts_refresh_finish (NuvashaLauncherAccounts *self,
                                                 GAsyncResult *result,
                                                 GError **error);

gboolean nuvashalauncher_accounts_remove (NuvashaLauncherAccounts *self, const char *id,
                              GError **error);

G_END_DECLS

#endif /* NUVASHALAUNCHER_ACCOUNTS_H */
