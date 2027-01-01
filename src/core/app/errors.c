/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */
#include "errors.h"
#include "util/i18n.h"
#include "accounts/auth-microsoft.h"
#include "download/download.h"
#include "curseforge/curseforge.h"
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
#include "content/content-index.h"
#include "util/json.h"
#include <json-glib/json-glib.h>

gboolean
nuvashalauncher_error_is_cancelled (const GError *error)
{
  return g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED) ||
    g_error_matches (error, NUVASHALAUNCHER_DOWNLOAD_ERROR, NUVASHALAUNCHER_DOWNLOAD_ERROR_CANCELLED) ||
    g_error_matches (error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_CANCELLED) ||
    g_error_matches (error, NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR, NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_CANCELLED);
}

/* Keep message IDs untranslated until a domain and code have matched. */
#define MSG_NETWORK N_("The connection failed. Check your internet connection and try again.")
#define MSG_RESPONSE N_("The service returned an invalid response. Try again later.")
#define MSG_HTTP N_("The service rejected the request. Try again later.")
#define MSG_RATE N_("Too many requests. Wait a moment and try again.")
#define MSG_IO N_("Could not read or write files. Check the location, permissions, and free disk space.")
#define MSG_HASH N_("The downloaded file failed verification. It was not installed. Try downloading it again.")
#define MSG_ARCHIVE N_("The archive is invalid or unsafe. Download it again from a trusted source.")
#define MSG_FAILED N_("The operation failed. Check the logs for more information.")
#define MSG_DENIED N_("Access was denied. Check the folder permissions.")
#define MSG_NO_SPACE N_("There is not enough free disk space.")
#define MSG_MISSING N_("The file or folder was not found. Check its location.")
#define MSG_EXISTS N_("The destination already exists. Choose another location.")
#define MSG_JAVA_RUNTIME N_("The Java executable could not be used. Select a working Java runtime.")
#define MSG_PROJECT_MISSING N_("The requested file, project, or compatible version was not found.")
#define MSG_LOADER N_("Could not install this mod loader. Choose another version or check the logs.")
#define MSG_METADATA N_("The game metadata is invalid or unavailable. Refresh the version list and try again.")
#define MSG_INSTANCE N_("Choose another instance name or directory.")

static const char *const g_io_messages[] = {
  [G_IO_ERROR_HOST_NOT_FOUND] = MSG_NETWORK,
  [G_IO_ERROR_HOST_UNREACHABLE] = MSG_NETWORK,
  [G_IO_ERROR_NETWORK_UNREACHABLE] = MSG_NETWORK,
  [G_IO_ERROR_CONNECTION_REFUSED] = MSG_NETWORK,
  [G_IO_ERROR_CONNECTION_CLOSED] = MSG_NETWORK,
  [G_IO_ERROR_TIMED_OUT] = MSG_NETWORK,
  [G_IO_ERROR_NOT_CONNECTED] = MSG_NETWORK,
  [G_IO_ERROR_PERMISSION_DENIED] = MSG_DENIED,
  [G_IO_ERROR_NO_SPACE] = MSG_NO_SPACE,
  [G_IO_ERROR_NOT_FOUND] = MSG_MISSING,
  [G_IO_ERROR_EXISTS] = MSG_EXISTS,
  [G_IO_ERROR_FAILED] = MSG_FAILED,
  [G_IO_ERROR_INVALID_DATA] = MSG_FAILED,
};

static const char *const g_file_messages[] = {
  [G_FILE_ERROR_ACCES] = MSG_DENIED,
  [G_FILE_ERROR_PERM] = MSG_DENIED,
  [G_FILE_ERROR_NOSPC] = MSG_NO_SPACE,
  [G_FILE_ERROR_NOENT] = MSG_MISSING,
  [G_FILE_ERROR_EXIST] = MSG_EXISTS,
};

static const char *const auth_messages[] = {
  [NUVASHALAUNCHER_AUTH_ERROR_NETWORK] = MSG_NETWORK,
  [NUVASHALAUNCHER_AUTH_ERROR_PARSE] = MSG_RESPONSE,
  [NUVASHALAUNCHER_AUTH_ERROR_EXPIRED] = N_("The sign-in request expired. Start again to get a new code."),
  [NUVASHALAUNCHER_AUTH_ERROR_REAUTH] = N_("Your saved sign-in is no longer valid. Sign in again."),
  [NUVASHALAUNCHER_AUTH_ERROR_DECLINED] = N_("Sign-in was declined. Start again if you want to sign in."),
  [NUVASHALAUNCHER_AUTH_ERROR_NO_GAME] = N_("This account does not own Minecraft: Java Edition."),
  [NUVASHALAUNCHER_AUTH_ERROR_NO_PROFILE] = N_("Set up a Minecraft: Java Edition profile on minecraft.net, then try again."),
  [NUVASHALAUNCHER_AUTH_ERROR_NO_CLIENT_ID] = N_("Microsoft sign-in is not configured in this build. Update the launcher."),
  [NUVASHALAUNCHER_AUTH_ERROR_XBOX_PROFILE] = N_("This Microsoft account has no Xbox profile yet. Sign in to xbox.com once with it, then sign in here again."),
  [NUVASHALAUNCHER_AUTH_ERROR_XBOX_FAMILY] = N_("This is a child account. It must be added to a Microsoft family by an adult before it can play."),
  [NUVASHALAUNCHER_AUTH_ERROR_XBOX_COUNTRY] = N_("Xbox Live is not available for the country this account is registered in."),
  [NUVASHALAUNCHER_AUTH_ERROR_XBOX_AGE] = N_("This account needs an adult to verify it before it can play."),
};

static const char *const download_messages[] = {
  [NUVASHALAUNCHER_DOWNLOAD_ERROR_NETWORK] = MSG_NETWORK,
  [NUVASHALAUNCHER_DOWNLOAD_ERROR_HTTP] = MSG_HTTP,
  [NUVASHALAUNCHER_DOWNLOAD_ERROR_RATE_LIMITED] = MSG_RATE,
  [NUVASHALAUNCHER_DOWNLOAD_ERROR_CHECKSUM] = MSG_HASH,
  [NUVASHALAUNCHER_DOWNLOAD_ERROR_INVALID] = MSG_RESPONSE,
  [NUVASHALAUNCHER_DOWNLOAD_ERROR_SIZE_LIMIT] = N_("The download is too large."),
};

static const char *const curseforge_messages[] = {
  [NUVASHALAUNCHER_CURSEFORGE_ERROR_NETWORK] = MSG_NETWORK,
  [NUVASHALAUNCHER_CURSEFORGE_ERROR_HTTP] = MSG_HTTP,
  [NUVASHALAUNCHER_CURSEFORGE_ERROR_RATE_LIMIT] = MSG_RATE,
  [NUVASHALAUNCHER_CURSEFORGE_ERROR_NOT_FOUND] = MSG_PROJECT_MISSING,
  [NUVASHALAUNCHER_CURSEFORGE_ERROR_NO_API_KEY] = N_("No CurseForge API key is configured. Set one in Preferences or build with CURSEFORGE_API_KEY."),
};

static const char *const modrinth_messages[] = {
  [NUVASHALAUNCHER_MODRINTH_ERROR_NETWORK] = MSG_NETWORK,
  [NUVASHALAUNCHER_MODRINTH_ERROR_HTTP] = MSG_HTTP,
  [NUVASHALAUNCHER_MODRINTH_ERROR_RATE_LIMIT] = MSG_RATE,
  [NUVASHALAUNCHER_MODRINTH_ERROR_NOT_FOUND] = MSG_PROJECT_MISSING,
};

static const char *const minecraft_services_messages[] = {
  [NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR_NETWORK] = MSG_NETWORK,
  [NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR_RATE_LIMITED] = MSG_RATE,
  [NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR_HTTP] = MSG_HTTP,
};

static const char *const modpack_messages[] = {
  [NUVASHALAUNCHER_MODPACK_ERROR_BOMB] = N_("This pack contains too many files or exceeds the extraction limit. Check the limit in Preferences."),
  [NUVASHALAUNCHER_MODPACK_ERROR_HASH] = MSG_HASH,
  [NUVASHALAUNCHER_MODPACK_ERROR_IO] = MSG_IO,
  [NUVASHALAUNCHER_MODPACK_ERROR_DOWNLOAD] = N_("Pack could not be fetched"),
  [NUVASHALAUNCHER_MODPACK_ERROR_SIZE_LIMIT] = N_("Modpack download limit reached. You can raise it in Preferences."),
  [NUVASHALAUNCHER_MODPACK_ERROR_LOADER] = MSG_LOADER,
};

static const char *const java_download_messages[] = {
  [NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_UNSUPPORTED_ARCH] = N_("This system architecture is not supported by the selected Java provider."),
  [NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_FORMAT] = MSG_RESPONSE,
  [NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_ARCHIVE] = MSG_ARCHIVE,
  [NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_IO] = MSG_IO,
};

static const char *const resolve_messages[] = {
  [NUVASHALAUNCHER_RESOLVE_ERROR_IO] = MSG_IO,
  [NUVASHALAUNCHER_RESOLVE_ERROR_UNSAFE_PATH] = MSG_ARCHIVE,
};

static const char *const instance_manager_messages[] = {
  [NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_DIRECTORY_IN_USE] = MSG_EXISTS,
  [NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_IO] = MSG_IO,
  [NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_NOT_FOUND] = N_("This instance is no longer available. Refresh the instance list."),
};

static const char *const settings_messages[] = {
  [NUVASHALAUNCHER_SETTINGS_ERROR_INVALID] = N_("One or more settings are invalid. Check your preferences and try again."),
};

static const char *const accounts_messages[] = {
  [NUVASHALAUNCHER_ACCOUNTS_ERROR_IN_USE] = N_("Close the game before refreshing this account."),
  [NUVASHALAUNCHER_ACCOUNTS_ERROR_IO] = N_("Could not access the account store. Check your system keyring and file permissions."),
  [NUVASHALAUNCHER_ACCOUNTS_ERROR_UNKNOWN] = N_("The selected account was not found."),
  [NUVASHALAUNCHER_ACCOUNTS_ERROR_INVALID] = N_("The account details are invalid."),
};

static const struct {
  GQuark (*domain) (void);
  const char *const *messages;
  gsize count;
  const char *fallback;
} error_domains[] = {
  { g_tls_error_quark, NULL, 0, N_("Secure connection failed. Check your system clock and network connection.") },
  { g_resolver_error_quark, NULL, 0, MSG_NETWORK },
  { json_parser_error_quark, NULL, 0, MSG_RESPONSE },
  { g_spawn_error_quark, NULL, 0, MSG_JAVA_RUNTIME },
  { g_io_error_quark, g_io_messages, G_N_ELEMENTS (g_io_messages), MSG_IO },
  { g_file_error_quark, g_file_messages, G_N_ELEMENTS (g_file_messages), MSG_IO },
  { nuvashalauncher_auth_error_quark, auth_messages, G_N_ELEMENTS (auth_messages), N_("Microsoft sign-in failed. Try again.") },
  { nuvashalauncher_download_error_quark, download_messages, G_N_ELEMENTS (download_messages), MSG_IO },
  { nuvashalauncher_curseforge_error_quark, curseforge_messages, G_N_ELEMENTS (curseforge_messages), MSG_RESPONSE },
  { nuvashalauncher_modrinth_error_quark, modrinth_messages, G_N_ELEMENTS (modrinth_messages), MSG_RESPONSE },
  { nuvashalauncher_minecraft_services_error_quark, minecraft_services_messages, G_N_ELEMENTS (minecraft_services_messages), MSG_RESPONSE },
  { nuvashalauncher_modpack_error_quark, modpack_messages, G_N_ELEMENTS (modpack_messages), MSG_ARCHIVE },
  { nuvashalauncher_loaders_error_quark, NULL, 0, MSG_LOADER },
  { nuvashalauncher_java_error_quark, NULL, 0, MSG_JAVA_RUNTIME },
  { nuvashalauncher_java_download_error_quark, java_download_messages, G_N_ELEMENTS (java_download_messages), MSG_FAILED },
  { nuvashalauncher_mc_error_quark, NULL, 0, MSG_METADATA },
  { nuvashalauncher_resolve_error_quark, resolve_messages, G_N_ELEMENTS (resolve_messages), MSG_METADATA },
  { nuvashalauncher_instance_manager_error_quark, instance_manager_messages, G_N_ELEMENTS (instance_manager_messages), MSG_INSTANCE },
  { nuvashalauncher_launch_error_quark, NULL, 0, N_("Your instance settings are invalid. Check the selected version and JVM arguments.") },
  { nuvashalauncher_instance_error_quark, NULL, 0, MSG_INSTANCE },
  { nuvashalauncher_json_error_quark, NULL, 0, MSG_RESPONSE },
  { nuvashalauncher_content_index_error_quark, NULL, 0, MSG_IO },
  { nuvashalauncher_settings_error_quark, settings_messages, G_N_ELEMENTS (settings_messages), MSG_IO },
  { nuvashalauncher_accounts_error_quark, accounts_messages, G_N_ELEMENTS (accounts_messages), MSG_FAILED },
};

const char *
nuvashalauncher_error_message (const GError *error)
{
  if (error == NULL)
    return _(MSG_FAILED);
  if (nuvashalauncher_error_is_cancelled (error))
    return _("The operation was cancelled.");

  /* Account validation supplies a user-facing explanation when available. */
  if (g_error_matches (error, NUVASHALAUNCHER_ACCOUNTS_ERROR, NUVASHALAUNCHER_ACCOUNTS_ERROR_INVALID) &&
      error->message != NULL && *error->message != '\0')
    return error->message;

  for (guint i = 0; i < G_N_ELEMENTS (error_domains); i++)
    {
      if (error->domain != error_domains[i].domain ())
        continue;

      const char *message = NULL;
      if (error->code >= 0 && (gsize) error->code < error_domains[i].count)
        message = error_domains[i].messages[error->code];
      return _(message != NULL ? message : error_domains[i].fallback);
    }
  return _(MSG_FAILED);
}
