/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* API/file cache keys and JSON envelope parsing for the download engine. */

#include "download-private.h"
#include "cache.h"
#include "util/fs.h"

#include <json-glib/json-glib.h>

NuvashaLauncherSettings *
nuvashalauncher_download_get_cache_settings (DownloadRequest *request)
{
  NuvashaLauncherDownloadService *service = request->service;
  if (service->cache_settings == NULL)
    service->cache_settings = nuvashalauncher_settings_new ();

  return service->cache_settings;
}

char *
nuvashalauncher_download_api_cache_path (DownloadRequest *request)
{
  g_autofree char *directory = nuvashalauncher_cache_get_api_directory ();
  g_autofree char *key = g_strdup_printf ("%s\n%s\n%s",
                                           request->body != NULL ? "POST" : "GET",
                                           request->url,
                                           request->body != NULL ? request->body : "");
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
nuvashalauncher_download_global_cache_path (GChecksumType hash_type,
                                            const char   *hash)
{
  g_autofree char *directory = nuvashalauncher_cache_get_files_directory ();
  g_autofree char *name = g_strconcat (global_cache_hash_prefix (hash_type),
                                       hash != NULL ? hash : "", NULL);

  return g_build_filename (directory, name, NULL);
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

  g_autofree char *cache_root =
    g_build_filename (g_get_user_cache_dir (), "nuvashalauncher", NULL);
  g_autofree char *cache_prefix = g_strdup_printf ("%s/", cache_root);
  if (g_str_has_prefix (dest_path, cache_prefix))
    return FALSE;

  g_autofree char *data_root =
    g_build_filename (g_get_user_data_dir (), "nuvashalauncher", NULL);
  static const char *const shared_subdirs[] = { "assets", "libraries", "versions", "java" };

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

JsonParser *
nuvashalauncher_download_read_cached_json (const char *url)
{
  DownloadRequest request = { .url = (char *) url };
  g_autofree char *path = nuvashalauncher_download_api_cache_path (&request);
  g_autoptr (GFile) file = g_file_new_for_path (path);
  g_autoptr (GFileInputStream) input = g_file_read (file, NULL, NULL);
  g_autoptr (GByteArray) bytes = g_byte_array_new ();
  guint8 buffer[8192];
  gssize count;

  if (input == NULL)
    return NULL;

  while ((count = g_input_stream_read (G_INPUT_STREAM (input), buffer,
                                       sizeof buffer, NULL, NULL)) > 0)
    {
      if (bytes->len + (gsize) count > MAX_JSON_RESPONSE_SIZE)
        return NULL;
      g_byte_array_append (bytes, buffer, (guint) count);
    }

  if (count < 0)
    return NULL;

  return nuvashalauncher_download_cache_parser ((const char *) bytes->data, bytes->len,
                                                0, G_MAXINT64, NULL, NULL, NULL);
}

static void nuvashalauncher_download_cache_write_cache_done (GObject *source,
                                                             GAsyncResult *result,
                                                             gpointer user_data);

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
      g_autoptr (GFile) file = g_file_new_for_path (request->cache_path);
      g_autoptr (GFile) directory = g_file_get_parent (file);
      g_autoptr (GFile) parent = g_file_get_parent (directory);
      g_autoptr (GFile) cache_root = g_file_get_parent (parent);

      request->api_cache_mkdir_tried = TRUE;
      g_object_set_data (G_OBJECT (file), "nuvashalauncher-cache-request", request);
      nuvashalauncher_fs_make_directory_async (cache_root, G_PRIORITY_DEFAULT,
                                   g_task_get_cancellable (request->task),
                                   nuvashalauncher_download_cache_write_cache_done,
                                   g_object_ref (file));
      return;
    }

  if (error != NULL)
    g_debug ("the Modrinth API cache was not written: %s", error->message);
  nuvashalauncher_download_request_succeed_json (request, g_steal_pointer (&request->pending_parser));
}

static void
nuvashalauncher_download_cache_write_directory_done (GObject *source,
                                         GAsyncResult *result,
                                         gpointer user_data)
{
  GFile *file = user_data;
  DownloadRequest *request = g_object_get_data (G_OBJECT (file),
                                                "nuvashalauncher-cache-request");
  g_autoptr (GError) error = NULL;

  if (!nuvashalauncher_fs_make_directory_finish (G_FILE (source), result, &error) &&
      !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_EXISTS))
    {
      if (g_cancellable_is_cancelled (g_task_get_cancellable (request->task)))
        {
          nuvashalauncher_download_request_fail (request, nuvashalauncher_download_cancelled_error ());
          g_object_unref (file);
          return;
        }
      g_debug ("the Modrinth API cache directory was not created: %s",
               error->message);
      nuvashalauncher_download_request_succeed_json (request, g_steal_pointer (&request->pending_parser));
      g_object_unref (file);
      return;
    }

  if (g_cancellable_is_cancelled (g_task_get_cancellable (request->task)))
    {
      nuvashalauncher_download_request_fail (request, nuvashalauncher_download_cancelled_error ());
      g_object_unref (file);
      return;
    }

  nuvashalauncher_fs_replace_contents_async (file, request->pending_cache_data,
                                  request->pending_cache_len,
                                  NULL, FALSE,
                                  G_FILE_CREATE_REPLACE_DESTINATION,
                                  g_task_get_cancellable (request->task),
                                  nuvashalauncher_download_cache_write_done, request);
  g_object_unref (file);
}

static void
nuvashalauncher_download_cache_write_parent_done (GObject *source, GAsyncResult *result,
                                      gpointer user_data)
{
  GFile *file = user_data;
  DownloadRequest *request = g_object_get_data (G_OBJECT (file),
                                                "nuvashalauncher-cache-request");
  g_autoptr (GError) error = NULL;
  g_autoptr (GFile) directory = g_file_get_parent (file);

  if (!nuvashalauncher_fs_make_directory_finish (G_FILE (source), result, &error) &&
      !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_EXISTS))
    {
      if (g_cancellable_is_cancelled (g_task_get_cancellable (request->task)))
        {
          nuvashalauncher_download_request_fail (request, nuvashalauncher_download_cancelled_error ());
          g_object_unref (file);
          return;
        }
      g_debug ("the Modrinth API cache parent was not created: %s",
               error->message);
      nuvashalauncher_download_request_succeed_json (request, g_steal_pointer (&request->pending_parser));
      g_object_unref (file);
      return;
    }

  if (g_cancellable_is_cancelled (g_task_get_cancellable (request->task)))
    {
      nuvashalauncher_download_request_fail (request, nuvashalauncher_download_cancelled_error ());
      g_object_unref (file);
      return;
    }

  nuvashalauncher_fs_make_directory_async (directory, G_PRIORITY_DEFAULT,
                               g_task_get_cancellable (request->task),
                               nuvashalauncher_download_cache_write_directory_done, file);
}

static void
nuvashalauncher_download_cache_write_cache_done (GObject *source, GAsyncResult *result,
                                     gpointer user_data)
{
  GFile *file = user_data;
  DownloadRequest *request = g_object_get_data (G_OBJECT (file),
                                                "nuvashalauncher-cache-request");
  g_autoptr (GError) error = NULL;
  g_autoptr (GFile) directory = g_file_get_parent (file);
  g_autoptr (GFile) parent = g_file_get_parent (directory);

  if (!nuvashalauncher_fs_make_directory_finish (G_FILE (source), result, &error) &&
      !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_EXISTS))
    {
      if (g_cancellable_is_cancelled (g_task_get_cancellable (request->task)))
        {
          nuvashalauncher_download_request_fail (request, nuvashalauncher_download_cancelled_error ());
          g_object_unref (file);
          return;
        }
      g_debug ("the Modrinth API cache root was not created: %s",
               error->message);
      nuvashalauncher_download_request_succeed_json (request, g_steal_pointer (&request->pending_parser));
      g_object_unref (file);
      return;
    }

  if (g_cancellable_is_cancelled (g_task_get_cancellable (request->task)))
    {
      nuvashalauncher_download_request_fail (request, nuvashalauncher_download_cancelled_error ());
      g_object_unref (file);
      return;
    }

  nuvashalauncher_fs_make_directory_async (parent, G_PRIORITY_DEFAULT,
                               g_task_get_cancellable (request->task),
                               nuvashalauncher_download_cache_write_parent_done, file);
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
  g_debug ("writing Modrinth API cache entry (%zu bytes)",
           request->pending_cache_len);
  nuvashalauncher_fs_replace_contents_async (file, request->pending_cache_data,
                                  request->pending_cache_len,
                                  NULL, FALSE,
                                  G_FILE_CREATE_REPLACE_DESTINATION,
                                  g_task_get_cancellable (request->task),
                                  nuvashalauncher_download_cache_write_done, request);
}
