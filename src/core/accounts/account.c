/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#define _GNU_SOURCE

#include "accounts.h"
#include "accounts-private.h"
#include "auth-microsoft.h"
#include "util/i18n.h"
#include "secret-store.h"
#include "util/task.h"

#include <string.h>

GQuark
nuvashalauncher_accounts_error_quark (void)
{
  return g_quark_from_static_string ("nuvashalauncher-accounts-error");
}

/* ---------------------------------------------------------- *
 * One account
 * ---------------------------------------------------------- */

void
nuvashalauncher_secure_clear_string (char **str_ptr)
{
  if (str_ptr != NULL && *str_ptr != NULL)
    {
      explicit_bzero (*str_ptr, strlen (*str_ptr));
      g_free (*str_ptr);
      *str_ptr = NULL;
    }
}

void
nuvashalauncher_account_free (NuvashaLauncherAccount *account)
{
  if (account == NULL)
    return;

  g_free (account->id);
  g_free (account->name);
  g_free (account->uuid);
  nuvashalauncher_secure_clear_string (&account->access_token);
  nuvashalauncher_secure_clear_string (&account->refresh_token);
  g_free (account->avatar_url);
  g_free (account->skin_model);
  g_free (account->cape_id);
  g_free (account->cape_alias);
  g_free (account->cape_url);
  g_free (account);
}

NuvashaLauncherAccount *
nuvashalauncher_account_copy (const NuvashaLauncherAccount *account)
{
  NuvashaLauncherAccount *copy = NULL;

  g_return_val_if_fail (account != NULL, NULL);

  copy = g_new0 (NuvashaLauncherAccount, 1);
  *copy = *account;
  copy->id = g_strdup (account->id);
  copy->name = g_strdup (account->name);
  copy->uuid = g_strdup (account->uuid);
  copy->access_token = g_strdup (account->access_token);
  copy->refresh_token = g_strdup (account->refresh_token);
  copy->avatar_url = g_strdup (account->avatar_url);
  copy->skin_model = g_strdup (account->skin_model);
  copy->cape_id = g_strdup (account->cape_id);
  copy->cape_alias = g_strdup (account->cape_alias);
  copy->cape_url = g_strdup (account->cape_url);

  return copy;
}

const char *
nuvashalauncher_account_type_name (NuvashaLauncherAccountType type)
{
  return type == NUVASHALAUNCHER_ACCOUNT_MICROSOFT ? _("Microsoft") : _("Offline");
}

char *
nuvashalauncher_account_offline_uuid (const char *name)
{
  g_autofree char *seed = NULL;
  g_autoptr (GChecksum) checksum = NULL;
  guint8 digest[16];
  gsize length = sizeof digest;

  g_return_val_if_fail (name != NULL, NULL);

  seed = g_strconcat ("OfflinePlayer:", name, NULL);
  checksum = g_checksum_new (G_CHECKSUM_MD5);
  g_checksum_update (checksum, (const guchar *) seed, (gssize) strlen (seed));
  g_checksum_get_digest (checksum, digest, &length);

  digest[6] = (digest[6] & 0x0f) | 0x30; /* version 3 */
  digest[8] = (digest[8] & 0x3f) | 0x80; /* IETF variant */

  return g_strdup_printf (
    "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
    digest[0], digest[1], digest[2], digest[3], digest[4], digest[5],
    digest[6], digest[7], digest[8], digest[9], digest[10], digest[11],
    digest[12], digest[13], digest[14], digest[15]);
}

/* Validate a player name using the game's allowed format. */
static gboolean
name_is_a_player_name (const char *name, const char **why)
{
  gsize length = 0;

  if (name == NULL || *name == '\0')
    {
      *why = _("A name cannot be empty.");
      return FALSE;
    }

  length = strlen (name);

  if (length < 3 || length > 16)
    {
      *why = _("A name has to be 3 to 16 characters long.");
      return FALSE;
    }

  for (gsize i = 0; i < length; i++)
    {
      if (g_ascii_isalnum (name[i]) || name[i] == '_')
        continue;

      *why = _("A name can only hold letters, digits and underscores.");
      return FALSE;
    }

  return TRUE;
}

GType
nuvashalauncher_account_get_type (void)
{
  static gsize type_id = 0;

  if (g_once_init_enter (&type_id))
    {
      GType type = g_boxed_type_register_static ("NuvashaLauncherAccount",
                                                (GBoxedCopyFunc) nuvashalauncher_account_copy,
                                                (GBoxedFreeFunc) nuvashalauncher_account_free);

      g_once_init_leave (&type_id, type);
    }

  return type_id;
}

NuvashaLauncherAccount *
nuvashalauncher_account_new_offline (const char *name, GError **error)
{
  const char *why = NULL;
  NuvashaLauncherAccount *account = NULL;

  g_return_val_if_fail (error == NULL || *error == NULL, NULL);

  if (!name_is_a_player_name (name, &why))
    {
      g_set_error (error, NUVASHALAUNCHER_ACCOUNTS_ERROR, NUVASHALAUNCHER_ACCOUNTS_ERROR_INVALID,
                   "%s", why);
      return NULL;
    }

  account = g_new0 (NuvashaLauncherAccount, 1);
  account->type = NUVASHALAUNCHER_ACCOUNT_OFFLINE;
  account->id = g_strdup (name);
  account->name = g_strdup (name);
  account->uuid = nuvashalauncher_account_offline_uuid (name);

  return account;
}

gboolean
nuvashalauncher_account_token_is_valid (const NuvashaLauncherAccount *account, gint64 now)
{
  g_return_val_if_fail (account != NULL, FALSE);

  /* An offline account has no token and needs none. */
  if (account->type == NUVASHALAUNCHER_ACCOUNT_OFFLINE)
    return TRUE;

  if (account->access_token == NULL || *account->access_token == '\0')
    return FALSE;

  if (account->expires_at <= NUVASHALAUNCHER_ACCOUNTS_TOKEN_MARGIN)
    return FALSE;

  return now < account->expires_at - NUVASHALAUNCHER_ACCOUNTS_TOKEN_MARGIN;
}

