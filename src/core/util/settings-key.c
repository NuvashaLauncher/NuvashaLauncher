/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "config.h"
#include "settings-key.h"

#ifdef NUVASHALAUNCHER_TEST_BUILD
/* Tests cannot read or overwrite desktop credentials. */
static char *test_key;
static GMutex test_key_lock;

char *
nuvashalauncher_load_curseforge_api_key_secret (GError **error)
{
  g_autoptr (GMutexLocker) lock = g_mutex_locker_new (&test_key_lock);
  if (g_getenv ("NUVASHALAUNCHER_TEST_LOCKED_KEYRING"))
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED, "Keyring locked");
      return NULL;
    }
  return g_strdup (test_key);
}

gboolean
nuvashalauncher_save_curseforge_api_key_secret (const char *value, GError **error)
{
  g_autoptr (GMutexLocker) lock = g_mutex_locker_new (&test_key_lock);
  if (g_getenv ("NUVASHALAUNCHER_TEST_LOCKED_KEYRING"))
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED, "Keyring locked");
      return FALSE;
    }
  g_set_str (&test_key, *value ? value : NULL);
  return TRUE;
}
#else
#include <libsecret/secret.h>

static const SecretSchema curseforge_api_key_schema = {
  .name = NUVASHALAUNCHER_APP_ID ".CurseForgeApiKey",
  .flags = SECRET_SCHEMA_NONE,
  .attributes = {
    { "kind", SECRET_SCHEMA_ATTRIBUTE_STRING },
    { NULL, 0 }
  }
};

char *
nuvashalauncher_load_curseforge_api_key_secret (GError **error)
{
  char *secret = secret_password_lookup_sync (&curseforge_api_key_schema, NULL, error,
                                             "kind", "curseforge-api-key", NULL);
  if (secret == NULL)
    return NULL;
  char *copy = g_strdup (secret);
  secret_password_free (secret);
  return copy;
}

gboolean
nuvashalauncher_save_curseforge_api_key_secret (const char *value, GError **error)
{
  g_autoptr (GError) failure = NULL;
  if (!*value)
    secret_password_clear_sync (&curseforge_api_key_schema, NULL, &failure,
                                "kind", "curseforge-api-key", NULL);
  else
    secret_password_store_sync (&curseforge_api_key_schema, SECRET_COLLECTION_DEFAULT,
                                "Nuvasha Launcher CurseForge API Key", value, NULL, &failure,
                                "kind", "curseforge-api-key", NULL);
  if (failure != NULL)
    {
      g_propagate_error (error, g_steal_pointer (&failure));
      return FALSE;
    }
  g_autofree char *saved = nuvashalauncher_load_curseforge_api_key_secret (&failure);
  if (failure != NULL || g_strcmp0 (saved, *value ? value : NULL) != 0)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED, "Could not verify secure storage");
      return FALSE;
    }
  return TRUE;
}
#endif
