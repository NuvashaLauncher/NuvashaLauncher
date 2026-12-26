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

const char *
nuvashalauncher_error_message (const GError *error)
{
  const char *network = _("The connection failed. Check your internet connection and try again.");
  const char *response = _("The service returned an invalid response. Try again later.");
  const char *http = _("The service rejected the request. Try again later.");
  const char *rate = _("Too many requests. Wait a moment and try again.");
  const char *io = _("Could not read or write files. Check the location, permissions, and free disk space.");
  const char *hash = _("The downloaded file failed verification. It was not installed. Try downloading it again.");
  const char *archive = _("The archive is invalid or unsafe. Download it again from a trusted source.");

  if (error == NULL)
    return _("The operation failed. Check the logs for more information.");
  if (nuvashalauncher_error_is_cancelled (error))
    return _("The operation was cancelled.");
  if (error->domain == G_TLS_ERROR)
    return _("Secure connection failed. Check your system clock and network connection.");
  if (error->domain == G_RESOLVER_ERROR)
    return network;
  if (error->domain == JSON_PARSER_ERROR)
    return response;
  if (error->domain == G_SPAWN_ERROR)
    return _("The Java executable could not be used. Select a working Java runtime.");
  if (error->domain == G_IO_ERROR)
    {
      switch (error->code)
        {
        case G_IO_ERROR_HOST_NOT_FOUND:
        case G_IO_ERROR_HOST_UNREACHABLE:
        case G_IO_ERROR_NETWORK_UNREACHABLE:
        case G_IO_ERROR_CONNECTION_REFUSED:
        case G_IO_ERROR_CONNECTION_CLOSED:
        case G_IO_ERROR_TIMED_OUT:
        case G_IO_ERROR_NOT_CONNECTED:
          return network;
        case G_IO_ERROR_PERMISSION_DENIED:
          return _("Access was denied. Check the folder permissions.");
        case G_IO_ERROR_NO_SPACE:
          return _("There is not enough free disk space.");
        case G_IO_ERROR_NOT_FOUND:
          return _("The file or folder was not found. Check its location.");
        case G_IO_ERROR_EXISTS:
          return _("The destination already exists. Choose another location.");
        case G_IO_ERROR_FAILED:
        case G_IO_ERROR_INVALID_DATA:
          return _("The operation failed. Check the logs for more information.");
        default: return io;
        }
    }
  if (error->domain == G_FILE_ERROR)
    {
      if (error->code == G_FILE_ERROR_ACCES || error->code == G_FILE_ERROR_PERM)
        return _("Access was denied. Check the folder permissions.");
      if (error->code == G_FILE_ERROR_NOSPC)
        return _("There is not enough free disk space.");
      if (error->code == G_FILE_ERROR_NOENT)
        return _("The file or folder was not found. Check its location.");
      if (error->code == G_FILE_ERROR_EXIST)
        return _("The destination already exists. Choose another location.");
      return io;
    }
  if (error->domain == NUVASHALAUNCHER_AUTH_ERROR)
    {
      switch (error->code)
        {
        case NUVASHALAUNCHER_AUTH_ERROR_NETWORK: return network;
        case NUVASHALAUNCHER_AUTH_ERROR_PARSE: return response;
        case NUVASHALAUNCHER_AUTH_ERROR_EXPIRED:
          return _("The sign-in request expired. Start again to get a new code.");
        case NUVASHALAUNCHER_AUTH_ERROR_REAUTH:
          return _("Your saved sign-in is no longer valid. Sign in again.");
        case NUVASHALAUNCHER_AUTH_ERROR_DECLINED:
          return _("Sign-in was declined. Start again if you want to sign in.");
        case NUVASHALAUNCHER_AUTH_ERROR_NO_GAME:
          return _("This account does not own Minecraft: Java Edition.");
        case NUVASHALAUNCHER_AUTH_ERROR_NO_PROFILE:
          return _("Set up a Minecraft: Java Edition profile on minecraft.net, then try again.");
        case NUVASHALAUNCHER_AUTH_ERROR_NO_CLIENT_ID:
          return _("Microsoft sign-in is not configured in this build. Update the launcher.");
        case NUVASHALAUNCHER_AUTH_ERROR_XBOX_PROFILE:
          return _("This Microsoft account has no Xbox profile yet. Sign in to xbox.com once with it, then sign in here again.");
        case NUVASHALAUNCHER_AUTH_ERROR_XBOX_FAMILY:
          return _("This is a child account. It must be added to a Microsoft family by an adult before it can play.");
        case NUVASHALAUNCHER_AUTH_ERROR_XBOX_COUNTRY:
          return _("Xbox Live is not available for the country this account is registered in.");
        case NUVASHALAUNCHER_AUTH_ERROR_XBOX_AGE:
          return _("This account needs an adult to verify it before it can play.");
        default: return _("Microsoft sign-in failed. Try again.");
        }
    }
  if (error->domain == NUVASHALAUNCHER_DOWNLOAD_ERROR)
    {
      switch (error->code)
        {
        case NUVASHALAUNCHER_DOWNLOAD_ERROR_NETWORK: return network;
        case NUVASHALAUNCHER_DOWNLOAD_ERROR_HTTP: return http;
        case NUVASHALAUNCHER_DOWNLOAD_ERROR_RATE_LIMITED: return rate;
        case NUVASHALAUNCHER_DOWNLOAD_ERROR_CHECKSUM: return hash;
        case NUVASHALAUNCHER_DOWNLOAD_ERROR_INVALID: return response;
        case NUVASHALAUNCHER_DOWNLOAD_ERROR_SIZE_LIMIT: return _("The download is too large.");
        default: return io;
        }
    }
  if (error->domain == NUVASHALAUNCHER_CURSEFORGE_ERROR)
    {
      switch (error->code)
        {
        case NUVASHALAUNCHER_CURSEFORGE_ERROR_NETWORK: return network;
        case NUVASHALAUNCHER_CURSEFORGE_ERROR_HTTP: return http;
        case NUVASHALAUNCHER_CURSEFORGE_ERROR_RATE_LIMIT: return rate;
        case NUVASHALAUNCHER_CURSEFORGE_ERROR_NOT_FOUND:
          return _("The requested file, project, or compatible version was not found.");
        case NUVASHALAUNCHER_CURSEFORGE_ERROR_NO_API_KEY:
          return _("No CurseForge API key is configured. Set one in Preferences or build with CURSEFORGE_API_KEY.");
        default: return response;
        }
    }
  if (error->domain == NUVASHALAUNCHER_MODRINTH_ERROR)
    {
      switch (error->code)
        {
        case NUVASHALAUNCHER_MODRINTH_ERROR_NETWORK: return network;
        case NUVASHALAUNCHER_MODRINTH_ERROR_HTTP: return http;
        case NUVASHALAUNCHER_MODRINTH_ERROR_RATE_LIMIT: return rate;
        case NUVASHALAUNCHER_MODRINTH_ERROR_NOT_FOUND:
          return _("The requested file, project, or compatible version was not found.");
        default: return response;
        }
    }
  if (error->domain == NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR)
    {
      switch (error->code)
        {
        case NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR_NETWORK: return network;
        case NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR_RATE_LIMITED: return rate;
        case NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR_HTTP: return http;
        default: return response;
        }
    }
  if (error->domain == NUVASHALAUNCHER_MODPACK_ERROR)
    {
      switch (error->code)
        {
        case NUVASHALAUNCHER_MODPACK_ERROR_HASH: return hash;
        case NUVASHALAUNCHER_MODPACK_ERROR_IO: return io;
        case NUVASHALAUNCHER_MODPACK_ERROR_DOWNLOAD: return _("Pack could not be fetched");
        case NUVASHALAUNCHER_MODPACK_ERROR_SIZE_LIMIT:
          return _("Modpack download limit reached. You can raise it in Preferences.");
        case NUVASHALAUNCHER_MODPACK_ERROR_LOADER:
          return _("Could not install this mod loader. Choose another version or check the logs.");
        default: return archive;
        }
    }
  if (error->domain == NUVASHALAUNCHER_LOADERS_ERROR)
    return _("Could not install this mod loader. Choose another version or check the logs.");
  if (error->domain == NUVASHALAUNCHER_JAVA_ERROR)
    return _("The Java executable could not be used. Select a working Java runtime.");
  if (error->domain == NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR)
    {
      switch (error->code)
        {
        case NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_UNSUPPORTED_ARCH:
          return _("This system architecture is not supported by the selected Java provider.");
        case NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_FORMAT:
          return response;
        case NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_ARCHIVE:
          return archive;
        case NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_IO:
          return io;
        default:
          return _("The operation failed. Check the logs for more information.");
        }
    }
  if (error->domain == NUVASHALAUNCHER_MC_ERROR)
    return _("The game metadata is invalid or unavailable. Refresh the version list and try again.");
  if (error->domain == NUVASHALAUNCHER_RESOLVE_ERROR)
    {
      if (error->code == NUVASHALAUNCHER_RESOLVE_ERROR_IO)
        return io;
      if (error->code == NUVASHALAUNCHER_RESOLVE_ERROR_UNSAFE_PATH)
        return archive;
      return _("The game metadata is invalid or unavailable. Refresh the version list and try again.");
    }
  if (error->domain == NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR)
    {
      if (error->code == NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_DIRECTORY_IN_USE)
        return _("The destination already exists. Choose another location.");
      if (error->code == NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_IO)
        return io;
      if (error->code == NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_NOT_FOUND)
        return _("This instance is no longer available. Refresh the instance list.");
      return _("Choose another instance name or directory.");
    }
  if (error->domain == NUVASHALAUNCHER_LAUNCH_ERROR)
    return _("Your instance settings are invalid. Check the selected version and JVM arguments.");
  if (error->domain == NUVASHALAUNCHER_INSTANCE_ERROR)
    return _("Choose another instance name or directory.");
  if (error->domain == NUVASHALAUNCHER_JSON_ERROR)
    return response;
  if (error->domain == NUVASHALAUNCHER_CONTENT_INDEX_ERROR)
    return io;
  if (error->domain == NUVASHALAUNCHER_SETTINGS_ERROR)
    {
      if (error->code == NUVASHALAUNCHER_SETTINGS_ERROR_INVALID)
        return _("One or more settings are invalid. Check your preferences and try again.");
      return io;
    }
  if (g_error_matches (error, NUVASHALAUNCHER_ACCOUNTS_ERROR, NUVASHALAUNCHER_ACCOUNTS_ERROR_IN_USE))
    return _("Close the game before refreshing this account.");
  if (g_error_matches (error, NUVASHALAUNCHER_ACCOUNTS_ERROR, NUVASHALAUNCHER_ACCOUNTS_ERROR_IO))
    return _("Could not access the account store. Check your system keyring and file permissions.");
  if (g_error_matches (error, NUVASHALAUNCHER_ACCOUNTS_ERROR, NUVASHALAUNCHER_ACCOUNTS_ERROR_UNKNOWN))
    return _("The selected account was not found.");
  if (g_error_matches (error, NUVASHALAUNCHER_ACCOUNTS_ERROR,
                       NUVASHALAUNCHER_ACCOUNTS_ERROR_INVALID))
    return (error->message != NULL && *error->message != '\0')
      ? error->message
      : _("The account details are invalid.");
  return _("The operation failed. Check the logs for more information.");
}
