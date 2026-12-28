/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */
#include "app/errors.h"
#include "accounts/auth-microsoft.h"
#include "download/download.h"
#include "modrinth/modrinth.h"
#include "modpack/modpack.h"
#include "accounts/minecraft-services.h"
#include "minecraft/minecraft-versions.h"
#include "minecraft/minecraft-resolve.h"
#include "instance/instance-manager.h"
#include "loaders/loaders.h"
#include "java/java.h"
#include "java/java-download.h"
#include "launcher/launcher.h"
#include "util/settings.h"
#include "instance/instance.h"
#include "accounts/accounts.h"
#include <json-glib/json-glib.h>

static void
test_auth_errors_are_typed (void)
{
  g_autoptr (GError) error = NULL;
  gboolean slow = FALSE;
  nuvashalauncher_auth_polling_error (
    "{\"error\":\"invalid_grant\",\"error_description\":\"Network expired\"}", -1, &slow, &error);
  g_assert_error (error, NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_REAUTH);
  g_assert_cmpstr (nuvashalauncher_error_message (error), ==,
                   "Your saved sign-in is no longer valid. Sign in again.");
  g_clear_error (&error);
  error = g_error_new_literal (G_RESOLVER_ERROR, G_RESOLVER_ERROR_NOT_FOUND, "untranslated DNS diagnostic");
  g_assert_cmpstr (nuvashalauncher_error_message (error), ==,
                   "The connection failed. Check your internet connection and try again.");
  g_assert_cmpstr (error->message, ==, "untranslated DNS diagnostic");
}

static void
test_error_categories (void)
{
  g_autoptr (GError) disk = g_error_new_literal (G_IO_ERROR, G_IO_ERROR_NO_SPACE, "raw disk failure");
  g_autoptr (GError) hash = g_error_new_literal (NUVASHALAUNCHER_DOWNLOAD_ERROR,
    NUVASHALAUNCHER_DOWNLOAD_ERROR_CHECKSUM, "raw checksum mismatch");
  g_autoptr (GError) network = g_error_new_literal (NUVASHALAUNCHER_MODRINTH_ERROR,
    NUVASHALAUNCHER_MODRINTH_ERROR_NETWORK, "raw connection failure");
  g_autoptr (GError) cancel = g_error_new_literal (NUVASHALAUNCHER_DOWNLOAD_ERROR,
    NUVASHALAUNCHER_DOWNLOAD_ERROR_CANCELLED, "cancelled");
  g_assert_cmpstr (nuvashalauncher_error_message (disk), ==, "There is not enough free disk space.");
  g_assert_nonnull (strstr (nuvashalauncher_error_message (hash), "failed verification"));
  g_assert_null (strstr (nuvashalauncher_error_message (network), "compatible"));
  g_assert_true (nuvashalauncher_error_is_cancelled (cancel));
}

static void
test_error_domains_exhaustive (void)
{
  /* NULL error */
  g_assert_cmpstr (nuvashalauncher_error_message (NULL), ==,
                   "The operation failed. Check the logs for more information.");

  const struct {
    GQuark domain;
    int code;
    const char *diagnostic;
    const char *expected;
  } cases[] = {
    { G_TLS_ERROR, G_TLS_ERROR_BAD_CERTIFICATE, "cert failed",
      "Secure connection failed. Check your system clock and network connection." },
    { JSON_PARSER_ERROR, JSON_PARSER_ERROR_PARSE, "parse error",
      "The service returned an invalid response. Try again later." },
    { G_SPAWN_ERROR, G_SPAWN_ERROR_NOENT, "spawn failed",
      "The Java executable could not be used. Select a working Java runtime." },
    { G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED, "denied",
      "Access was denied. Check the folder permissions." },
    { G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "not found",
      "The file or folder was not found. Check its location." },
    { G_IO_ERROR, G_IO_ERROR_EXISTS, "exists",
      "The destination already exists. Choose another location." },
    { G_IO_ERROR, G_IO_ERROR_FAILED, "failed",
      "The operation failed. Check the logs for more information." },
    { G_IO_ERROR, G_IO_ERROR_CONNECTION_CLOSED, "closed",
      "The connection failed. Check your internet connection and try again." },
    { G_FILE_ERROR, G_FILE_ERROR_ACCES, "no access",
      "Access was denied. Check the folder permissions." },
    { G_FILE_ERROR, G_FILE_ERROR_NOSPC, "no space",
      "There is not enough free disk space." },
    { G_FILE_ERROR, G_FILE_ERROR_IO, "generic io",
      "Could not read or write files. Check the location, permissions, and free disk space." },
    { NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_EXPIRED, "exp",
      "The sign-in request expired. Start again to get a new code." },
    { NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_DECLINED, "dec",
      "Sign-in was declined. Start again if you want to sign in." },
    { NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_NO_GAME, "nogame",
      "This account does not own Minecraft: Java Edition." },
    { NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_NO_PROFILE, "noprof",
      "Set up a Minecraft: Java Edition profile on minecraft.net, then try again." },
    { NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_NO_CLIENT_ID, "nocli",
      "Microsoft sign-in is not configured in this build. Update the launcher." },
    { NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_XBOX_PROFILE, "xprof",
      "This Microsoft account has no Xbox profile yet. Sign in to xbox.com once with it, then sign in here again." },
    { NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_XBOX_FAMILY, "xfam",
      "This is a child account. It must be added to a Microsoft family by an adult before it can play." },
    { NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_XBOX_COUNTRY, "xctry",
      "Xbox Live is not available for the country this account is registered in." },
    { NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_XBOX_AGE, "xage",
      "This account needs an adult to verify it before it can play." },
    { NUVASHALAUNCHER_DOWNLOAD_ERROR, NUVASHALAUNCHER_DOWNLOAD_ERROR_HTTP, "http",
      "The service rejected the request. Try again later." },
    { NUVASHALAUNCHER_DOWNLOAD_ERROR, NUVASHALAUNCHER_DOWNLOAD_ERROR_RATE_LIMITED, "rate",
      "Too many requests. Wait a moment and try again." },
    { NUVASHALAUNCHER_MODRINTH_ERROR, NUVASHALAUNCHER_MODRINTH_ERROR_NOT_FOUND, "nf",
      "The requested file, project, or compatible version was not found." },
    { NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR, NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR_RATE_LIMITED, "rate",
      "Too many requests. Wait a moment and try again." },
    { NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_DOWNLOAD, "dl",
      "Pack could not be fetched" },
    { NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_LOADER, "ldr",
      "Could not install this mod loader. Choose another version or check the logs." },
    { NUVASHALAUNCHER_LOADERS_ERROR, 1, "ldr",
      "Could not install this mod loader. Choose another version or check the logs." },
    { NUVASHALAUNCHER_JAVA_ERROR, 1, "java",
      "The Java executable could not be used. Select a working Java runtime." },
    { NUVASHALAUNCHER_MC_ERROR, 1, "mc",
      "The game metadata is invalid or unavailable. Refresh the version list and try again." },
    { NUVASHALAUNCHER_RESOLVE_ERROR, NUVASHALAUNCHER_RESOLVE_ERROR_IO, "io",
      "Could not read or write files. Check the location, permissions, and free disk space." },
    { NUVASHALAUNCHER_RESOLVE_ERROR, NUVASHALAUNCHER_RESOLVE_ERROR_UNSAFE_PATH, "path",
      "The archive is invalid or unsafe. Download it again from a trusted source." },
    { NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_DIRECTORY_IN_USE, "the directory is already used",
      "The destination already exists. Choose another location." },
    { NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_NOT_FOUND, "nf",
      "This instance is no longer available. Refresh the instance list." },
    { NUVASHALAUNCHER_LAUNCH_ERROR, 1, "launch",
      "Your instance settings are invalid. Check the selected version and JVM arguments." },
    { NUVASHALAUNCHER_INSTANCE_ERROR, 1, "inst",
      "Choose another instance name or directory." },
    { NUVASHALAUNCHER_SETTINGS_ERROR, NUVASHALAUNCHER_SETTINGS_ERROR_IO, "sett",
      "Could not read or write files. Check the location, permissions, and free disk space." },
    { NUVASHALAUNCHER_SETTINGS_ERROR, NUVASHALAUNCHER_SETTINGS_ERROR_INVALID, "sett",
      "One or more settings are invalid. Check your preferences and try again." },
    { NUVASHALAUNCHER_ACCOUNTS_ERROR, NUVASHALAUNCHER_ACCOUNTS_ERROR_IO, "accio",
      "Could not access the account store. Check your system keyring and file permissions." },
    { NUVASHALAUNCHER_ACCOUNTS_ERROR, NUVASHALAUNCHER_ACCOUNTS_ERROR_INVALID, "custom invalid msg",
      "custom invalid msg" },
  };

  for (gsize i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      g_autoptr (GError) error =
        g_error_new_literal (cases[i].domain, cases[i].code, cases[i].diagnostic);
      g_assert_cmpstr (nuvashalauncher_error_message (error), ==, cases[i].expected);
    }
}

static void
test_error_is_cancelled_all_domains (void)
{
  g_assert_false (nuvashalauncher_error_is_cancelled (NULL));

  const struct {
    GQuark domain;
    gint code;
    gboolean expected;
  } cases[] = {
    { G_IO_ERROR, G_IO_ERROR_CANCELLED, TRUE },
    { G_IO_ERROR, G_IO_ERROR_FAILED, FALSE },
    { NUVASHALAUNCHER_DOWNLOAD_ERROR, NUVASHALAUNCHER_DOWNLOAD_ERROR_CANCELLED, TRUE },
    { NUVASHALAUNCHER_DOWNLOAD_ERROR, NUVASHALAUNCHER_DOWNLOAD_ERROR_HTTP, FALSE },
    { NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_CANCELLED, TRUE },
    { NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_DOWNLOAD, FALSE },
    { NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR, NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_CANCELLED, TRUE },
    { NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR, NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_IO, FALSE },
  };

  for (gsize i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      g_autoptr (GError) err = g_error_new_literal (cases[i].domain, cases[i].code, "test");
      g_assert_cmpint (nuvashalauncher_error_is_cancelled (err), ==, cases[i].expected);
      if (cases[i].expected)
        g_assert_cmpstr (nuvashalauncher_error_message (err), ==, "The operation was cancelled.");
    }
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/errors/auth-types", test_auth_errors_are_typed);
  g_test_add_func ("/errors/categories", test_error_categories);
  g_test_add_func ("/errors/exhaustive", test_error_domains_exhaustive);
  g_test_add_func ("/errors/is-cancelled-all-domains", test_error_is_cancelled_all_domains);
  return g_test_run ();
}
