/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* API/file cache keys and JSON envelope parsing for the download engine. */

#include "download-private.h"
#include "cache.h"
#include "util/fs.h"

#include <errno.h>
#include <json-glib/json-glib.h>

NuvashaLauncherSettings *
nuvashalauncher_download_get_cache_settings (DownloadRequest *request)
{
  NuvashaLauncherDownloadService *service = request->service;
  if (service->cache_settings == NULL)
    service->cache_settings = nuvashalauncher_settings_new ();

  return service->cache_settings;
}

NuvashaLauncherCacheProvider
nuvashalauncher_download_cache_provider_for_url (const char *url)
{
  if (url == NULL || *url == '\0')
    return NUVASHALAUNCHER_CACHE_PROVIDER_DEFAULT;

  g_autoptr (GUri) uri = g_uri_parse (url, G_URI_FLAGS_NONE, NULL);
  const char *host = uri != NULL ? g_uri_get_host (uri) : NULL;
  if (host == NULL || *host == '\0')
    return NUVASHALAUNCHER_CACHE_PROVIDER_DEFAULT;

  g_autofree char *lower = g_ascii_strdown (host, -1);
  if (g_str_equal (lower, "modrinth.com") || g_str_has_suffix (lower, ".modrinth.com"))
    return NUVASHALAUNCHER_CACHE_PROVIDER_MODRINTH;
  if (g_str_equal (lower, "curseforge.com") || g_str_has_suffix (lower, ".curseforge.com") ||
      g_str_equal (lower, "forgecdn.net") || g_str_has_suffix (lower, ".forgecdn.net"))
    return NUVASHALAUNCHER_CACHE_PROVIDER_CURSEFORGE;
  return NUVASHALAUNCHER_CACHE_PROVIDER_DEFAULT;
}

static NuvashaLauncherCacheProvider
resolve_request_cache_provider (const DownloadRequest *request)
{
  if (request->cache_provider != NUVASHALAUNCHER_CACHE_PROVIDER_DEFAULT)
    return request->cache_provider;
  return nuvashalauncher_download_cache_provider_for_url (request->url);
}

char *
nuvashalauncher_download_api_cache_path (DownloadRequest *request)
{
  NuvashaLauncherCacheProvider provider = resolve_request_cache_provider (request);
  g_autofree char *directory = nuvashalauncher_cache_get_provider_api_directory (provider);
  const char *method = request->body != NULL ? "POST" : "GET";
  const char *body = request->body != NULL ? request->body : "";
  g_autofree char *key = NULL;

  if (request->auth_header_name != NULL && request->auth_header_name[0] != '\0' &&
      request->auth_header_value != NULL && request->auth_header_value[0] != '\0')
    {
      g_autofree char *cred_material = g_strdup_printf ("%s\n%s",
                                                        request->auth_header_name,
                                                        request->auth_header_value);
      g_autofree char *cred_digest =
        g_compute_checksum_for_string (G_CHECKSUM_SHA256, cred_material, -1);
      key = g_strdup_printf ("%s\n%s\n%s\nauth:%s", method, request->url, body, cred_digest);
    }
  else
    {
      key = g_strdup_printf ("%s\n%s\n%s", method, request->url, body);
    }

  g_autofree char *digest =
    g_compute_checksum_for_string (G_CHECKSUM_SHA256, key, -1);

  return g_build_filename (directory, digest, NULL);
}

static const char *
global_cache_hash_prefix (GChecksumType hash_type)
{
  switch (hash_type)
    {
    case G_CHECKSUM_MD5:
      return "md5-";
    case G_CHECKSUM_SHA1:
      return "sha1-";
    case G_CHECKSUM_SHA256:
      return "sha256-";
    case G_CHECKSUM_SHA512:
      return "sha512-";
    default:
      return "hash-";
    }
}

char *
nuvashalauncher_download_global_cache_path_for_provider (NuvashaLauncherCacheProvider provider,
                                                         GChecksumType                hash_type,
                                                         const char                  *hash)
{
  g_autofree char *directory = nuvashalauncher_cache_get_provider_files_directory (provider);
  g_autofree char *lower = hash != NULL ? g_ascii_strdown (hash, -1) : g_strdup ("");
  g_autofree char *name = g_strconcat (global_cache_hash_prefix (hash_type), lower, NULL);

  return g_build_filename (directory, name, NULL);
}

char *
nuvashalauncher_download_global_cache_path (GChecksumType hash_type,
                                            const char   *hash)
{
  return nuvashalauncher_download_global_cache_path_for_provider (
    NUVASHALAUNCHER_CACHE_PROVIDER_DEFAULT, hash_type, hash);
}

/* Minecraft assets, libraries, versions, and Java downloads live under
 * dedicated global locations (and cache files live under user cache dir),
 * so duplicating them into ~/.cache/nuvashalauncher/files/ wastes space
 * and I/O. */
gboolean
nuvashalauncher_download_should_global_cache (const char *dest_path)
{
  if (dest_path == NULL || *dest_path == '\0')
    return FALSE;

  g_autofree char *cache_root = nuvashalauncher_cache_get_root_directory ();
  g_autofree char *cache_prefix = g_strdup_printf ("%s/", cache_root);
  if (g_str_has_prefix (dest_path, cache_prefix))
    return FALSE;

  g_autofree char *data_root = nuvashalauncher_data_get_root_directory ();
  static const char *const shared_subdirs[] = { "minecraft", "java" };

  for (gsize i = 0; i < G_N_ELEMENTS (shared_subdirs); i++)
    {
      g_autofree char *prefix = g_strdup_printf ("%s/%s/", data_root, shared_subdirs[i]);
      if (g_str_has_prefix (dest_path, prefix))
        return FALSE;
    }

  return TRUE;
}

#define NLC_HEADER_PREFIX "NLC1 "
#define NLC_HEADER_PREFIX_LEN 5

JsonParser *
nuvashalauncher_download_cache_parser (const char *contents,
                                       gsize length,
                                       gint64 file_mtime_seconds,
                                       gint64 max_age_seconds,
                                       gboolean *out_fresh,
                                       char **response,
                                       char **etag)
{
  if (out_fresh != NULL)
    *out_fresh = FALSE;

  if (contents == NULL || length < NLC_HEADER_PREFIX_LEN ||
      memcmp (contents, NLC_HEADER_PREFIX, NLC_HEADER_PREFIX_LEN) != 0)
    return NULL;

  const char *newline = memchr (contents, '\n', length);
  if (newline == NULL)
    return NULL;

  gsize header_len = (gsize) (newline - contents);
  g_autofree char *header = g_strndup (contents + NLC_HEADER_PREFIX_LEN,
                                       header_len - NLC_HEADER_PREFIX_LEN);
  char *endptr = NULL;
  errno = 0;
  gint64 created = g_ascii_strtoll (header, &endptr, 10);
  if (errno == ERANGE || endptr == header || (*endptr != '\0' && *endptr != ' ') || created < 0)
    return NULL;

  const char *parsed_etag = NULL;
  if (*endptr == ' ' && endptr[1] != '\0')
    parsed_etag = endptr + 1;

  gsize body_offset = header_len + 1;
  const char *body = contents + body_offset;
  gsize body_len = length - body_offset;
  gint64 timestamp = (file_mtime_seconds > 0) ? file_mtime_seconds : created;
  gint64 now = g_get_real_time () / G_USEC_PER_SEC;
  gboolean fresh = (now <= timestamp) || ((now - timestamp) <= max_age_seconds);
  g_autoptr (JsonParser) parser = NULL;

  if (fresh)
    {
      parser = json_parser_new ();
      if (!json_parser_load_from_data (parser, body, (gssize) body_len, NULL) ||
          json_parser_get_root (parser) == NULL)
        return NULL;
    }

  if (response != NULL)
    *response = g_strndup (body, body_len);

  if (etag != NULL && parsed_etag != NULL)
    *etag = g_strdup (parsed_etag);

  if (out_fresh != NULL)
    *out_fresh = fresh;

  return g_steal_pointer (&parser);
}

void
nuvashalauncher_download_discard_cached_json_for_provider (
  NuvashaLauncherCacheProvider provider,
  const char                  *url,
  const char                  *body,
  const char                  *auth_header_name,
  const char                  *auth_header_value)
{
  g_return_if_fail (url != NULL);
  DownloadRequest request = {
    .url = (char *) url,
    .body = (char *) body,
    .auth_header_name = (char *) auth_header_name,
    .auth_header_value = (char *) auth_header_value,
    .cache_provider = provider
  };
  g_autofree char *path = nuvashalauncher_download_api_cache_path (&request);
  nuvashalauncher_fs_unlink (path, NULL);
}

void
nuvashalauncher_download_discard_cached_json (const char *url)
{
  g_return_if_fail (url != NULL);
  nuvashalauncher_download_discard_cached_json_for_provider (
    NUVASHALAUNCHER_CACHE_PROVIDER_DEFAULT, url, NULL, NULL, NULL);
}

JsonParser *
nuvashalauncher_download_read_cached_json (const char *url)
{
  g_return_val_if_fail (url != NULL, NULL);

  DownloadRequest request = { .url = (char *) url };
  g_autofree char *path = nuvashalauncher_download_api_cache_path (&request);
  g_autofree char *contents = NULL;
  gsize length = 0;

  if (!nuvashalauncher_fs_get_contents_within (path, MAX_JSON_RESPONSE_SIZE,
                                               &contents, &length, NULL))
    return NULL;

  return nuvashalauncher_download_cache_parser (contents, length,
                                                0, G_MAXINT64, NULL, NULL, NULL);
}

static void nuvashalauncher_download_cache_write_done (GObject *source,
                                                       GAsyncResult *result,
                                                       gpointer user_data);

static void
cache_mkdir_worker (GTask        *task,
                    gpointer      source_object G_GNUC_UNUSED,
                    gpointer      task_data,
                    GCancellable *cancellable G_GNUC_UNUSED)
{
  const char *dir = task_data;

  if (g_task_return_error_if_cancelled (task))
    return;

  if (g_mkdir_with_parents (dir, 0700) != 0)
    {
      int saved_errno = errno;
      g_task_return_new_error (task, G_IO_ERROR,
                               g_io_error_from_errno (saved_errno),
                               "%s", g_strerror (saved_errno));
      return;
    }

  g_task_return_boolean (task, TRUE);
}

static void
cache_mkdir_ready (GObject *source G_GNUC_UNUSED,
                   GAsyncResult *result,
                   gpointer user_data)
{
  DownloadRequest *request = user_data;
  g_autoptr (GError) error = NULL;
  gboolean ok = g_task_propagate_boolean (G_TASK (result), &error);

  if (g_cancellable_is_cancelled (g_task_get_cancellable (request->task)))
    {
      nuvashalauncher_download_request_fail (
        request, nuvashalauncher_download_cancelled_error ());
      return;
    }

  if (!ok)
    {
      g_debug ("the API cache directory was not created: %s",
               error != NULL ? error->message : "unknown error");
      nuvashalauncher_download_request_succeed_json (
        request, g_steal_pointer (&request->pending_parser));
      return;
    }

  g_autoptr (GFile) file = g_file_new_for_path (request->cache_path);
  nuvashalauncher_fs_replace_contents_async (
    file, request->pending_cache_data, request->pending_cache_len,
    NULL, FALSE, G_FILE_CREATE_REPLACE_DESTINATION,
    g_task_get_cancellable (request->task),
    nuvashalauncher_download_cache_write_done, request);
}

static void
nuvashalauncher_download_cache_write_done (GObject *source,
                               GAsyncResult *result, gpointer user_data)
{
  DownloadRequest *request = user_data;
  g_autoptr (GError) error = NULL;

  nuvashalauncher_fs_replace_contents_finish (G_FILE (source), result, NULL, &error);
  if (g_cancellable_is_cancelled (g_task_get_cancellable (request->task)))
    {
      nuvashalauncher_download_request_fail (request, nuvashalauncher_download_cancelled_error ());
      return;
    }

  if (error != NULL &&
      g_error_matches (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND) &&
      !request->api_cache_mkdir_tried)
    {
      request->api_cache_mkdir_tried = TRUE;
      g_autoptr (GTask) task = g_task_new (
        NULL, g_task_get_cancellable (request->task), cache_mkdir_ready, request);
      g_task_set_task_data (task, g_path_get_dirname (request->cache_path), g_free);
      g_task_run_in_thread (task, cache_mkdir_worker);
      return;
    }

  if (error != NULL)
    g_debug ("the API cache was not written: %s", error->message);
  nuvashalauncher_download_request_succeed_json (request, g_steal_pointer (&request->pending_parser));
}

char *
nuvashalauncher_download_cache_encode_bytes (const char *response,
                                           gsize response_len,
                                           const char *etag,
                                           gsize *out_length)
{
  gint64 now = g_get_real_time () / G_USEC_PER_SEC;
  gboolean safe_etag = etag != NULL && *etag != '\0' &&
                       strchr (etag, '\n') == NULL && strchr (etag, '\r') == NULL;
  g_autofree char *header = safe_etag
    ? g_strdup_printf (NLC_HEADER_PREFIX "%" G_GINT64_FORMAT " %s\n", now, etag)
    : g_strdup_printf (NLC_HEADER_PREFIX "%" G_GINT64_FORMAT "\n", now);
  gsize header_len = strlen (header);
  gsize total_len = header_len + response_len;
  char *buf = g_malloc (total_len + 1);

  memcpy (buf, header, header_len);
  if (response != NULL && response_len > 0)
    memcpy (buf + header_len, response, response_len);
  buf[total_len] = '\0';

  if (out_length != NULL)
    *out_length = total_len;
  return buf;
}

char *
nuvashalauncher_download_cache_encode (const char *response,
                                     const char *etag,
                                     gsize *out_length)
{
  const char *str = response != NULL ? response : "";
  return nuvashalauncher_download_cache_encode_bytes (str, strlen (str), etag, out_length);
}

void
nuvashalauncher_download_cache_write_encoded (DownloadRequest *request,
                                           char *encoded_data,
                                           gsize encoded_length)
{
  g_autoptr (GFile) file = g_file_new_for_path (request->cache_path);

  g_clear_pointer (&request->pending_cache_data, g_free);
  request->pending_cache_data = encoded_data;
  request->pending_cache_len = encoded_length;
  g_debug ("writing API cache entry (%zu bytes)",
           request->pending_cache_len);
  nuvashalauncher_fs_replace_contents_async (file, request->pending_cache_data,
                                  request->pending_cache_len,
                                  NULL, FALSE,
                                  G_FILE_CREATE_REPLACE_DESTINATION,
                                  g_task_get_cancellable (request->task),
                                  nuvashalauncher_download_cache_write_done, request);
}
