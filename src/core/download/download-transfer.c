/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* HTTP streaming, verification, and retry handling. */
#include "download-private.h"
#include "app/errors.h"
#include "http-client.h"
#include "cache.h"
#include "util/fs.h"
#include "util/task.h"
#include <errno.h>
#include <fcntl.h>
#include <libsoup/soup.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_ATTEMPTS 3
#define MAX_REDIRECTS 10
#define RETRY_DELAY_MS 100
#define MAX_RETRY_AFTER_MS (30 * 1000)
#define CHUNK_SIZE (256 * 1024)

static void read_chunk_ready (GObject *, GAsyncResult *, gpointer);
static void start_write_chunk (DownloadRequest *, GBytes *);
static void write_chunk_ready (GObject *, GAsyncResult *, gpointer);
static void source_closed_ready (GObject *, GAsyncResult *, gpointer);
static void attempt_next (DownloadRequest *);
static void attempt_failed (DownloadRequest *, GError *);
static gboolean retry_when_due (gpointer);
static gboolean retry_cancelled (gpointer);
static void
publish_thread (GTask *task,
                gpointer source_object G_GNUC_UNUSED,
                gpointer task_data,
                GCancellable *cancellable G_GNUC_UNUSED)
{
  DownloadRequest *request = task_data;
  g_autoptr (GError) rename_error = NULL;
  g_autofree char *destination_name = g_path_get_basename (request->dest_path);

  if (request->priority >= DOWNLOAD_PRIORITY_INTERACTIVE)
    {
      int rc;
      do
        rc = fsync (request->fd);
      while (rc != 0 && errno == EINTR);

      if (rc != 0)
        {
          int errsv = errno;
          g_task_return_new_error (task, NUVASHALAUNCHER_DOWNLOAD_ERROR,
                                   NUVASHALAUNCHER_DOWNLOAD_ERROR_IO,
                                   "cannot flush \"%s\": %s", request->tmp_path,
                                   g_strerror (errsv));
          return;
        }
    }

  if (!nuvashalauncher_fs_rename_at (request->parent_fd, request->tmp_name,
                                     destination_name, &rename_error))
    {
      g_task_return_new_error (task, NUVASHALAUNCHER_DOWNLOAD_ERROR,
                               NUVASHALAUNCHER_DOWNLOAD_ERROR_IO,
                               "cannot rename \"%s\" to \"%s\": %s",
                               request->tmp_path, request->dest_path,
                               rename_error->message);
      return;
    }

  g_task_return_boolean (task, TRUE);
}

static void
publish_ready (GObject *source G_GNUC_UNUSED,
               GAsyncResult *result,
               gpointer user_data)
{
  DownloadRequest *request = user_data;
  g_autoptr (GError) error = NULL;

  nuvashalauncher_download_close_sink (request);

  if (!g_task_propagate_boolean (G_TASK (result), &error))
    {
      attempt_failed (request, g_steal_pointer (&error));
      return;
    }

  g_clear_pointer (&request->tmp_path, g_free);
  if (request->expected_hash != NULL &&
      nuvashalauncher_download_should_global_cache (request->dest_path))
    {
      if (request->global_cache_path == NULL)
        {
          NuvashaLauncherCacheProvider provider =
            request->cache_provider != NUVASHALAUNCHER_CACHE_PROVIDER_DEFAULT
              ? request->cache_provider
              : nuvashalauncher_download_cache_provider_for_url (request->url);
          request->global_cache_path =
            nuvashalauncher_download_global_cache_path_for_provider (provider,
                                                                     request->hash_type,
                                                                     request->expected_hash);
        }
      global_cache_copy (request);
      return;
    }
  request_succeed (request);
}

static gint64
retry_after_ms (DownloadRequest *request)
{
  gint64 ms = nuvashalauncher_http_parse_retry_after_ms (request->message);

  if (ms < 0)
    return -1;

  return CLAMP (ms, (gint64) RETRY_DELAY_MS, (gint64) MAX_RETRY_AFTER_MS);
}

/* NULL when the response is a success status, otherwise the error this
 * attempt ends with. HTTP 429 gets its own code so the caller can see
 * that the server asked to slow down. */
GError *
check_status (DownloadRequest *request)
{
  guint status = soup_message_get_status (request->message);
  const char *reason = NULL;
  g_autofree char *url = NULL;

  if (SOUP_STATUS_IS_SUCCESSFUL (status))
    return NULL;

  request->http_status = status;
  url = url_for_message (request->url);

  if (status == 429)
    return g_error_new (NUVASHALAUNCHER_DOWNLOAD_ERROR, NUVASHALAUNCHER_DOWNLOAD_ERROR_RATE_LIMITED,
                        "HTTP 429 too many requests for %s", url);

  reason = soup_message_get_reason_phrase (request->message);

  return g_error_new (NUVASHALAUNCHER_DOWNLOAD_ERROR, NUVASHALAUNCHER_DOWNLOAD_ERROR_HTTP, "HTTP %u %s for %s",
                      status, reason != NULL ? reason : "Error", url);
}

/* ---------------------------------------------------------- *
 * Transferring the body
 * ---------------------------------------------------------- */

static void
report_progress (DownloadRequest *request)
{
  if (request->progress != NULL)
    request->progress (request->done, request->total, request->user_data);
}

static void send_ready (GObject *, GAsyncResult *, gpointer);

static gboolean
uri_is_loopback (GUri *uri)
{
  const char *host = g_uri_get_host (uri);
  if (host == NULL)
    return FALSE;

  g_autoptr (GInetAddress) address = g_inet_address_new_from_string (host);
  return g_ascii_strcasecmp (host, "localhost") == 0 ||
         (address != NULL && g_inet_address_get_is_loopback (address));
}

static gboolean
loopback_http (GUri *uri)
{
  return g_strcmp0 (g_uri_get_scheme (uri), "http") == 0 &&
         uri_is_loopback (uri);
}

static void
redirect_stream_closed (GObject *source, GAsyncResult *result, gpointer user_data)
{
  DownloadRequest *request = user_data;
  g_autoptr (GError) error = NULL;

  if (!g_input_stream_close_finish (G_INPUT_STREAM (source), result, &error))
    {
      end_attempt (request, g_steal_pointer (&error));
      return;
    }

  g_clear_object (&request->source);
  soup_message_set_uri (request->message, request->redirect_uri);
  g_clear_pointer (&request->redirect_uri, g_uri_unref);

  soup_session_send_async (get_session (request->service), request->message,
                           G_PRIORITY_DEFAULT, g_task_get_cancellable (request->task),
                           request->json ? nuvashalauncher_download_json_stream_ready : send_ready,
                           request);
}

static gboolean
redirect_allowed (DownloadRequest *request, GUri *current, GUri *next,
                  guint status, gboolean post)
{
  if (request->redirects >= MAX_REDIRECTS || (post && (status == 307 || status == 308)))
    return FALSE;
  if (next == NULL || g_uri_get_host (next) == NULL || g_uri_get_userinfo (next) != NULL)
    return FALSE;
  if (g_strcmp0 (g_uri_get_scheme (next), "https") != 0 &&
      !(loopback_http (current) && loopback_http (next)))
    return FALSE;
  if (request->service->redirect_validator == NULL)
    return TRUE;
  g_autofree char *url = g_uri_to_string (next);
  return request->service->redirect_validator (request->url, url);
}

GInputStream *
download_finish_response (DownloadRequest *request, SoupSession *session, GAsyncResult *result)
{
  g_autoptr (GError) error = NULL;
  GInputStream *stream = soup_session_send_finish (session, result, &error);
  if (stream == NULL)
    {
      end_attempt (request, g_steal_pointer (&error));
      return NULL;
    }

  guint status = soup_message_get_status (request->message);
  if (status != 301 && status != 302 && status != 303 && status != 307 && status != 308)
    return stream;

  request->source = stream;
  const char *location = soup_message_headers_get_one (
    soup_message_get_response_headers (request->message), "Location");
  GUri *current = soup_message_get_uri (request->message);
  g_autoptr (GUri) next = location != NULL && *location != '\0'
    ? g_uri_parse_relative (current, location, SOUP_HTTP_URI_FLAGS, NULL) : NULL;
  gboolean post = g_strcmp0 (soup_message_get_method (request->message), SOUP_METHOD_POST) == 0;
  if (!redirect_allowed (request, current, next, status, post))
    {
      end_attempt (request,
                   g_error_new_literal (NUVASHALAUNCHER_DOWNLOAD_ERROR,
                                         NUVASHALAUNCHER_DOWNLOAD_ERROR_INVALID,
                                         "a download tried to follow an invalid redirect"));
      return NULL;
    }

  SoupMessageHeaders *req_headers =
    soup_message_get_request_headers (request->message);
  const char *host = g_uri_get_host (current);
  if (host == NULL || g_ascii_strcasecmp (host, g_uri_get_host (next)) != 0 ||
      g_strcmp0 (g_uri_get_scheme (current), g_uri_get_scheme (next)) != 0 ||
      g_uri_get_port (current) != g_uri_get_port (next))
    {
      soup_message_headers_remove (req_headers, "Authorization");
      soup_message_headers_remove (req_headers, "Cookie");
      soup_message_headers_remove (req_headers, "If-None-Match");
      soup_message_headers_remove (req_headers, "x-api-key");
      if (request->auth_header_name != NULL && request->auth_header_name[0] != '\0')
        soup_message_headers_remove (req_headers, request->auth_header_name);
    }

  if (post)
    {
      soup_message_set_method (request->message, SOUP_METHOD_GET);
      soup_message_set_request_body (request->message, NULL, NULL, 0);
      soup_message_headers_remove (req_headers, "Content-Type");
      soup_message_headers_remove (req_headers, "Content-Length");
      soup_message_headers_remove (req_headers, "Transfer-Encoding");
    }
  request->redirects++;
  request->redirect_uri = g_steal_pointer (&next);
  g_input_stream_close_async (stream, G_PRIORITY_DEFAULT,
                              g_task_get_cancellable (request->task),
                              redirect_stream_closed, request);
  return NULL;
}

static void
send_ready (GObject *source, GAsyncResult *result, gpointer user_data)
{
  DownloadRequest *request = user_data;
  GInputStream *stream = download_finish_response (request, SOUP_SESSION (source), result);
  GError *status_error = NULL;
  SoupMessageHeaders *headers = NULL;
  const char *length = NULL;

  if (stream == NULL)
    return;

  request->source = stream;

  status_error = check_status (request);

  if (status_error != NULL)
    {
      end_attempt (request, status_error);
      return;
    }

  headers = soup_message_get_response_headers (request->message);
  length = soup_message_headers_get_one (headers, "Content-Length");
  request->done = 0;
  request->total = length != NULL
                     ? (goffset) soup_message_headers_get_content_length (
                         headers)
                     : -1;

  if (!request->json && request->max_size >= 0 && request->total >= 0 &&
      request->total > request->max_size)
    {
      end_attempt (request,
                   g_error_new_literal (NUVASHALAUNCHER_DOWNLOAD_ERROR,
                                        NUVASHALAUNCHER_DOWNLOAD_ERROR_SIZE_LIMIT,
                                        "the download is larger than the permitted size"));
      return;
    }

  report_progress (request);
  read_next_chunk (request);
}

typedef struct
{
  DownloadRequest *request;
  GBytes *bytes;
  gsize written;
} WriteChunkData;

static void
write_chunk_data_free (gpointer ptr)
{
  WriteChunkData *data = ptr;

  if (data == NULL)
    return;
  g_clear_pointer (&data->bytes, g_bytes_unref);
  g_free (data);
}

static void
write_chunk_thread (GTask *task,
                    gpointer source_object G_GNUC_UNUSED,
                    gpointer task_data,
                    GCancellable *cancellable G_GNUC_UNUSED)
{
  WriteChunkData *data = task_data;
  DownloadRequest *request = data->request;
  gsize size = 0;
  const guint8 *ptr = g_bytes_get_data (data->bytes, &size);
  gsize written = 0;

  /* Single-worker invariant guarantees request->checksum* and request->fd
   * are touched exclusively by this task until write_chunk_ready() runs. */
  if (request->checksum != NULL && size > 0)
    g_checksum_update (request->checksum, ptr, size);
  if (request->checksum2 != NULL && size > 0)
    g_checksum_update (request->checksum2, ptr, size);

  while (written < size)
    {
      ssize_t put = write (request->fd, ptr + written, size - written);
      if (put < 0)
        {
          int errsv = errno;
          if (errsv == EINTR)
            continue;
          g_task_return_new_error (task, NUVASHALAUNCHER_DOWNLOAD_ERROR,
                                   NUVASHALAUNCHER_DOWNLOAD_ERROR_IO,
                                   "cannot write to \"%s\": %s",
                                   request->tmp_path, g_strerror (errsv));
          return;
        }
      written += (gsize) put;
    }

  data->written = written;
  g_task_return_boolean (task, TRUE);
}

static void
maybe_finish_attempt (DownloadRequest *request)
{
  if (request->read_in_flight || request->write_in_flight)
    return;

  if (request->pending_error != NULL)
    {
      end_attempt (request, g_steal_pointer (&request->pending_error));
      return;
    }

  if (request->worker_error != NULL)
    {
      end_attempt (request, g_steal_pointer (&request->worker_error));
      return;
    }

  if (g_cancellable_is_cancelled (g_task_get_cancellable (request->task)))
    {
      end_attempt (request, nuvashalauncher_download_cancelled_error ());
      return;
    }

  if (request->read_eof)
    end_attempt (request, NULL);
}

static void
start_write_chunk (DownloadRequest *request, GBytes *bytes)
{
  WriteChunkData *data = g_new0 (WriteChunkData, 1);
  data->request = request;
  data->bytes = bytes;
  request->write_in_flight = TRUE;
  nuvashalauncher_task_scope_run_worker (
    nuvashalauncher_task_scope_new (NULL, NULL, write_chunk_ready, request),
    write_chunk_thread, data, write_chunk_data_free);
}

void
read_next_chunk (DownloadRequest *request)
{
  request->read_in_flight = TRUE;
  g_input_stream_read_bytes_async (request->source, CHUNK_SIZE,
                                   G_PRIORITY_DEFAULT,
                                   g_task_get_cancellable (request->task),
                                   read_chunk_ready, request);
}

static void
read_chunk_ready (GObject *source, GAsyncResult *result, gpointer user_data)
{
  DownloadRequest *request = user_data;
  GCancellable *cancellable = g_task_get_cancellable (request->task);
  g_autoptr (GError) error = NULL;
  g_autoptr (GBytes) bytes =
    g_input_stream_read_bytes_finish (G_INPUT_STREAM (source), result, &error);

  request->read_in_flight = FALSE;

  if (bytes == NULL)
    {
      if (request->pending_error == NULL)
        request->pending_error = g_steal_pointer (&error);
      g_clear_pointer (&request->queued_chunk, g_bytes_unref);
      maybe_finish_attempt (request);
      return;
    }

  if (g_bytes_get_size (bytes) == 0)
    {
      request->read_eof = TRUE;
      /* End of the response body. */
      if (request->json)
        {
          end_attempt (request, NULL);
          return;
        }
      maybe_finish_attempt (request);
      return;
    }

  gsize size = g_bytes_get_size (bytes);

  if (request->json)
    {
      const char *data = g_bytes_get_data (bytes, &size);
      if (request->json_body->len + size > NUVASHALAUNCHER_FS_MAX_REMOTE_JSON_SIZE)
        {
          end_attempt (request,
                       g_error_new_literal (NUVASHALAUNCHER_DOWNLOAD_ERROR,
                                            NUVASHALAUNCHER_DOWNLOAD_ERROR_INVALID,
                                            "the JSON response is too large"));
          return;
        }
      g_byte_array_append (request->json_body, (const guint8 *) data, size);
      read_next_chunk (request);
      return;
    }

  if (request->worker_error != NULL || request->pending_error != NULL ||
      g_cancellable_is_cancelled (cancellable))
    {
      g_clear_pointer (&request->queued_chunk, g_bytes_unref);
      maybe_finish_attempt (request);
      return;
    }

  if (request->max_size >= 0 &&
      (request->received_bytes > request->max_size ||
       (goffset) size > request->max_size - request->received_bytes))
    {
      request->pending_error =
        g_error_new_literal (NUVASHALAUNCHER_DOWNLOAD_ERROR,
                             NUVASHALAUNCHER_DOWNLOAD_ERROR_SIZE_LIMIT,
                             "the download is larger than the permitted size");
      g_clear_pointer (&request->queued_chunk, g_bytes_unref);
      maybe_finish_attempt (request);
      return;
    }

  request->received_bytes += (goffset) size;

  if (!request->write_in_flight)
    {
      start_write_chunk (request, g_steal_pointer (&bytes));
      read_next_chunk (request);
    }
  else
    {
      g_assert (request->queued_chunk == NULL);
      request->queued_chunk = g_steal_pointer (&bytes);
    }
}

static void
write_chunk_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer user_data)
{
  DownloadRequest *request = user_data;
  GCancellable *cancellable = g_task_get_cancellable (request->task);
  WriteChunkData *data = g_task_get_task_data (G_TASK (result));
  g_autoptr (GError) error = NULL;

  request->write_in_flight = FALSE;

  if (!g_task_propagate_boolean (G_TASK (result), &error))
    {
      if (request->worker_error == NULL)
        request->worker_error = g_steal_pointer (&error);
      g_clear_pointer (&request->queued_chunk, g_bytes_unref);
      maybe_finish_attempt (request);
      return;
    }

  request->done += (goffset) data->written;
  report_progress (request);

  if (request->pending_error != NULL || g_cancellable_is_cancelled (cancellable))
    {
      g_clear_pointer (&request->queued_chunk, g_bytes_unref);
      maybe_finish_attempt (request);
      return;
    }

  if (request->queued_chunk != NULL)
    {
      GBytes *next = g_steal_pointer (&request->queued_chunk);
      start_write_chunk (request, next);
      if (!request->read_in_flight && !request->read_eof)
        read_next_chunk (request);
      return;
    }

  if (request->read_eof)
    maybe_finish_attempt (request);
}

/* The whole body arrived: verify it, get it onto the disk and move it
 * into place. Only reached by a file request; a JSON request answers
 * from json_ready() instead. */
static void
verify_and_install (DownloadRequest *request)
{
  if (g_cancellable_is_cancelled (g_task_get_cancellable (request->task)))
    {
      nuvashalauncher_download_request_fail (request, nuvashalauncher_download_cancelled_error ());
      return;
    }

  if (request->expected_hash != NULL &&
      g_ascii_strcasecmp (g_checksum_get_string (request->checksum),
                          request->expected_hash) != 0)
    {
      g_autofree char *got =
        g_strdup (g_checksum_get_string (request->checksum));

      attempt_failed (request,
                      g_error_new (NUVASHALAUNCHER_DOWNLOAD_ERROR,
                                   NUVASHALAUNCHER_DOWNLOAD_ERROR_CHECKSUM,
                                   "checksum of \"%s\" does not match: "
                                   "expected %s, got %s",
                                   request->dest_path, request->expected_hash,
                                   got));
      return;
    }

  if (request->expected_hash2 != NULL &&
      g_ascii_strcasecmp (g_checksum_get_string (request->checksum2),
                          request->expected_hash2) != 0)
    {
      g_autofree char *got =
        g_strdup (g_checksum_get_string (request->checksum2));

      attempt_failed (request,
                      g_error_new (NUVASHALAUNCHER_DOWNLOAD_ERROR,
                                   NUVASHALAUNCHER_DOWNLOAD_ERROR_CHECKSUM,
                                   "secondary checksum of \"%s\" does not match: "
                                   "expected %s, got %s",
                                   request->dest_path, request->expected_hash2,
                                   got));
      return;
    }

  /* Flush (for interactive priority) and atomically rename in a worker thread
   * so fsync()/renameat() never block the main thread. */
  {
    nuvashalauncher_task_scope_run_worker (
      nuvashalauncher_task_scope_new (NULL, g_task_get_cancellable (request->task), publish_ready, request),
      publish_thread, request, NULL);
  }
}

/* Ends one attempt. A NULL @error means that a file body arrived
 * complete, which only a file request reports. The response stream is
 * always closed first so the connection goes back to the session. */
void
end_attempt (DownloadRequest *request, GError *error)
{
  g_assert (request->pending_error == NULL);

  request->pending_error = error;

  if (request->source == NULL)
    {
      attempt_next (request);
      return;
    }

  g_input_stream_close_async (request->source, G_PRIORITY_DEFAULT, NULL,
                              source_closed_ready, request);
}

static void
source_closed_ready (GObject *source, GAsyncResult *result, gpointer user_data)
{
  DownloadRequest *request = user_data;

  g_input_stream_close_finish (G_INPUT_STREAM (source), result, NULL);
  g_clear_object (&request->source);

  attempt_next (request);
}

static void
attempt_next (DownloadRequest *request)
{
  g_autoptr (GError) error = g_steal_pointer (&request->pending_error);

  if (error != NULL)
    {
      attempt_failed (request, g_steal_pointer (&error));
      return;
    }

  if (request->json)
    {
      g_autoptr (GBytes) body =
        g_byte_array_free_to_bytes (g_steal_pointer (&request->json_body));
      nuvashalauncher_download_json_process_body (request, body);
      return;
    }

  verify_and_install (request);
}

typedef struct {
  DownloadRequest *request;
  char *json;
  GError *fallback_error;
} StaleJsonParse;

static void
stale_json_parse_free (gpointer ptr)
{
  StaleJsonParse *data = ptr;
  g_free (data->json);
  g_clear_error (&data->fallback_error);
  g_free (data);
}

static void
stale_json_parse_thread (GTask *task, gpointer source_object G_GNUC_UNUSED,
                         gpointer task_data, GCancellable *cancellable G_GNUC_UNUSED)
{
  StaleJsonParse *data = task_data;
  g_autoptr (JsonParser) parser = json_parser_new ();

  if (json_parser_load_from_data (parser, data->json, -1, NULL) &&
      json_parser_get_root (parser) != NULL)
    g_task_return_pointer (task, g_steal_pointer (&parser), g_object_unref);
  else
    g_task_return_pointer (task, NULL, NULL);
}

static void
stale_json_parse_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer user_data)
{
  StaleJsonParse *data = user_data;
  DownloadRequest *request = data->request;
  g_autoptr (GError) parse_error = NULL;
  g_autoptr (JsonParser) parser = g_task_propagate_pointer (G_TASK (result), &parse_error);

  if (nuvashalauncher_error_is_cancelled (parse_error))
    nuvashalauncher_download_request_fail (request, g_steal_pointer (&parse_error));
  else if (parser != NULL)
    nuvashalauncher_download_request_succeed_json (request, g_steal_pointer (&parser));
  else
    nuvashalauncher_download_request_fail (request, g_steal_pointer (&data->fallback_error));
}

/* ---------------------------------------------------------- *
 * Retrying an attempt
 * ---------------------------------------------------------- */

/* Decides whether the attempt is worth repeating and schedules it, or
 * ends the request with the error. Consumes @error. */
static gboolean
should_retry (DownloadRequest *request, int code)
{
  if (request->attempts >= MAX_ATTEMPTS)
    return FALSE;

  switch (code)
    {
    case NUVASHALAUNCHER_DOWNLOAD_ERROR_IO:
    case NUVASHALAUNCHER_DOWNLOAD_ERROR_SIZE_LIMIT:
    case NUVASHALAUNCHER_DOWNLOAD_ERROR_INVALID:
      return FALSE;
    case NUVASHALAUNCHER_DOWNLOAD_ERROR_CHECKSUM:
      if (request->hash_retried)
        return FALSE;
      request->hash_retried = TRUE;
      return TRUE;
    case NUVASHALAUNCHER_DOWNLOAD_ERROR_HTTP:
      return request->http_status >= 500;
    default:
      return TRUE;
    }
}

static guint
retry_delay (DownloadRequest *request, int code)
{
  if (code == NUVASHALAUNCHER_DOWNLOAD_ERROR_RATE_LIMITED ||
      (code == NUVASHALAUNCHER_DOWNLOAD_ERROR_HTTP && request->http_status == 503))
    {
      gint64 asked = retry_after_ms (request);
      if (asked >= 0 && asked != RETRY_DELAY_MS)
        return (guint) asked;
    }
  guint shift = request->attempts > 0 ? MIN (request->attempts - 1, 6u) : 0u;
  guint backoff = MIN ((guint) (RETRY_DELAY_MS << shift), (guint) MAX_RETRY_AFTER_MS);
  guint jitter = backoff > 4 ? (guint) g_random_int_range (0, (gint) (backoff / 4 + 1)) : 0u;
  return MIN (backoff + jitter, (guint) MAX_RETRY_AFTER_MS);
}

static void
attempt_failed (DownloadRequest *request, GError *error)
{
  if (request_was_cancelled (request, error))
    {
      g_clear_error (&error);
      nuvashalauncher_download_request_fail (request, nuvashalauncher_download_cancelled_error ());
      return;
    }

  if (error->domain != NUVASHALAUNCHER_DOWNLOAD_ERROR)
    {
      /* The transport reports in its own domains: refused connection,
         name resolution, timeout, broken pipe. The caller sees one. */
      GError *wrapped =
        g_error_new (NUVASHALAUNCHER_DOWNLOAD_ERROR, NUVASHALAUNCHER_DOWNLOAD_ERROR_NETWORK, "%s",
                     error->message);

      g_error_free (error);
      error = wrapped;
    }

  if (should_retry (request, error->code))
    {
      guint delay_ms = retry_delay (request, error->code);
      if (delay_ms > 1 && nuvashalauncher_task_use_fast_timers ())
        delay_ms = 1;
      if (error->code == NUVASHALAUNCHER_DOWNLOAD_ERROR_RATE_LIMITED ||
          (error->code == NUVASHALAUNCHER_DOWNLOAD_ERROR_HTTP && request->http_status == 503))
        {
          nuvashalauncher_download_service_note_cooldown (request->service, request->url, delay_ms);
          nuvashalauncher_download_service_note_throttle (request->service);
        }
      else if (error->code == NUVASHALAUNCHER_DOWNLOAD_ERROR_NETWORK)
        {
          nuvashalauncher_download_service_note_throttle (request->service);
        }
      nuvashalauncher_download_discard_temporary (request);
      nuvashalauncher_download_release_slot (request);
      g_clear_error (&error);
      nuvashalauncher_task_scope_set_state (request->scope, NUVASHALAUNCHER_TASK_STATE_RETRYING);
      g_debug ("download operation=%" G_GUINT64_FORMAT " retry attempt=%u",
               nuvashalauncher_task_scope_get_id (request->scope), request->attempts + 1);
      GSource *timer = g_timeout_source_new (delay_ms);
      g_source_set_callback (timer, retry_when_due, request, NULL);
      g_source_set_name (timer, "nuvashalauncher-download-retry");
      request->retry_source = g_source_attach (timer, g_task_get_context (request->task));
      g_source_unref (timer);
      nuvashalauncher_task_scope_track_source (request->scope, request->retry_source);
      request->retry_cancel_source =
        nuvashalauncher_cancellable_watch (g_task_get_cancellable (request->task),
                               retry_cancelled, request, NULL);
      return;
    }

  if (request->stale_json != NULL &&
      (error->code == NUVASHALAUNCHER_DOWNLOAD_ERROR_NETWORK ||
       error->code == NUVASHALAUNCHER_DOWNLOAD_ERROR_RATE_LIMITED ||
       (error->code == NUVASHALAUNCHER_DOWNLOAD_ERROR_HTTP && request->http_status >= 500)))
    {
      StaleJsonParse *parse = g_new0 (StaleJsonParse, 1);

      parse->request = request;
      parse->json = g_steal_pointer (&request->stale_json);
      parse->fallback_error = error;
      nuvashalauncher_task_scope_run_worker (
        nuvashalauncher_task_scope_new (NULL, g_task_get_cancellable (request->task), stale_json_parse_ready, parse),
        stale_json_parse_thread, parse, stale_json_parse_free);
      return;
    }

  nuvashalauncher_download_request_fail (request, error);
}

static gboolean
retry_when_due (gpointer user_data)
{
  DownloadRequest *request = user_data;

  nuvashalauncher_task_scope_forget_source (request->scope, request->retry_source);
  request->retry_source = 0;
  nuvashalauncher_download_destroy_source (request, &request->retry_cancel_source);

  if (g_cancellable_is_cancelled (g_task_get_cancellable (request->task)))
    {
      nuvashalauncher_download_request_fail (request, nuvashalauncher_download_cancelled_error ());
      return G_SOURCE_REMOVE;
    }

  request->begin = start_attempt;
  nuvashalauncher_download_start_transfer (request);

  return G_SOURCE_REMOVE;
}

static gboolean
retry_cancelled (gpointer user_data)
{
  DownloadRequest *request = user_data;

  /* Off the scope before the answer, so nothing is left holding an id for
     a source this one is about to destroy. */
  nuvashalauncher_download_destroy_source (request, &request->retry_cancel_source);

  nuvashalauncher_download_request_fail (request, nuvashalauncher_download_cancelled_error ());
  return G_SOURCE_REMOVE;
}

/* Cancelled while waiting for a transfer slot. The watch is torn down by
   returning G_SOURCE_REMOVE, which also means this cannot be asked twice. */
gboolean
queued_cancelled (gpointer user_data)
{
  DownloadRequest *request = user_data;
  NuvashaLauncherDownloadService *service = request->service;

  request->queue_cancel_source = 0;

  if (service != NULL &&
      g_queue_remove (request->priority >= DOWNLOAD_PRIORITY_INTERACTIVE
                        ? &service->interactive_waiting
                        : &service->bulk_waiting,
                      request))
    nuvashalauncher_download_request_fail (request, nuvashalauncher_download_cancelled_error ());

  return G_SOURCE_REMOVE;
}

static gboolean
prepare_download_message (DownloadRequest *request)
{
  request->message = soup_message_new (
      request->body != NULL ? SOUP_METHOD_POST : SOUP_METHOD_GET,
      request->url);

  GUri *uri = request->message != NULL ? soup_message_get_uri (request->message) : NULL;
  if (uri == NULL || g_uri_get_host (uri) == NULL || g_uri_get_userinfo (uri) != NULL ||
      (g_strcmp0 (g_uri_get_scheme (uri), "https") != 0 && !loopback_http (uri)))
    {
      g_autofree char *url = url_for_message (request->url);

      nuvashalauncher_download_request_fail (request,
                    g_error_new (NUVASHALAUNCHER_DOWNLOAD_ERROR, NUVASHALAUNCHER_DOWNLOAD_ERROR_INVALID,
                                 "\"%s\" is not a usable download url", url));
      return FALSE;
    }

  if (g_strcmp0 (g_getenv ("NUVASHALAUNCHER_TEST_OFFLINE"), "1") == 0 &&
      !uri_is_loopback (uri))
    {
      g_autofree char *url = url_for_message (request->url);

      nuvashalauncher_download_request_fail (
        request,
        g_error_new (NUVASHALAUNCHER_DOWNLOAD_ERROR, NUVASHALAUNCHER_DOWNLOAD_ERROR_NETWORK,
                     "external network access is disabled in tests for %s", url));
      return FALSE;
    }

  soup_message_add_flags (request->message, SOUP_MESSAGE_NO_REDIRECT);

  if (request->body != NULL)
    {
      g_autoptr (GBytes) body =
        g_bytes_new (request->body, strlen (request->body));

      soup_message_set_request_body_from_bytes (
        request->message, "application/json", body);
    }

  SoupMessageHeaders *headers = soup_message_get_request_headers (request->message);
  if (request->user_agent)
    soup_message_headers_replace (headers, "User-Agent", request->user_agent);
  if (request->auth_header_name && *request->auth_header_name &&
      request->auth_header_value && *request->auth_header_value)
    soup_message_headers_replace (headers, request->auth_header_name, request->auth_header_value);
  if (request->json)
    {
      soup_message_headers_replace (headers, "Accept", "application/json");
      if (request->cache_etag)
        soup_message_headers_replace (headers, "If-None-Match", request->cache_etag);
    }
  return TRUE;
}

void
start_attempt (DownloadRequest *request)
{
  GCancellable *cancellable = g_task_get_cancellable (request->task);
  g_autoptr (GError) error = NULL;

  if (g_cancellable_is_cancelled (cancellable))
    {
      nuvashalauncher_download_request_fail (request, nuvashalauncher_download_cancelled_error ());
      return;
    }

  if (!request->holds_slot)
    {
      request->begin = start_attempt;
      nuvashalauncher_download_start_transfer (request);
      return;
    }

  guint cooldown_ms = nuvashalauncher_download_service_cooldown_ms (request->service, request->url);
  if (cooldown_ms > 0)
    {
      if (cooldown_ms > 1 && nuvashalauncher_task_use_fast_timers ())
        cooldown_ms = 1;
      nuvashalauncher_download_release_slot (request);
      nuvashalauncher_task_scope_set_state (request->scope, NUVASHALAUNCHER_TASK_STATE_RETRYING);
      GSource *timer = g_timeout_source_new (cooldown_ms);
      g_source_set_callback (timer, retry_when_due, request, NULL);
      g_source_set_name (timer, "nuvashalauncher-download-cooldown");
      request->retry_source = g_source_attach (timer, g_task_get_context (request->task));
      g_source_unref (timer);
      nuvashalauncher_task_scope_track_source (request->scope, request->retry_source);
      request->retry_cancel_source =
        nuvashalauncher_cancellable_watch (cancellable, retry_cancelled, request, NULL);
      return;
    }

  g_clear_object (&request->message);
  g_clear_object (&request->source);
  g_clear_pointer (&request->queued_chunk, g_bytes_unref);
  g_clear_pointer (&request->json_body, g_byte_array_unref);
  g_clear_pointer (&request->checksum, g_checksum_free);
  g_clear_pointer (&request->checksum2, g_checksum_free);
  g_clear_error (&request->pending_error);
  g_clear_error (&request->worker_error);
  request->read_in_flight = FALSE;
  request->write_in_flight = FALSE;
  request->read_eof = FALSE;
  request->done = 0;
  request->received_bytes = 0;
  request->total = -1;
  request->http_status = 0;
  request->attempts++;
  request->redirects = 0;

  if (!prepare_download_message (request))
    return;

  if (request->json)
    {
      request->json_body = g_byte_array_new ();
      soup_session_send_async (get_session (request->service), request->message,
                               G_PRIORITY_DEFAULT, cancellable,
                               nuvashalauncher_download_json_stream_ready, request);
      return;
    }

  if (!nuvashalauncher_download_open_temporary (request, &error))
    {
      nuvashalauncher_download_request_fail (request, g_steal_pointer (&error));
      return;
    }

  if (request->expected_hash != NULL)
    request->checksum = g_checksum_new (request->hash_type);
  if (request->expected_hash2 != NULL)
    request->checksum2 = g_checksum_new (request->hash_type2);

  soup_session_send_async (get_session (request->service), request->message,
                           G_PRIORITY_DEFAULT, cancellable, send_ready,
                           request);
}

/* ---------------------------------------------------------- *
 * Temporary-file management
 * ---------------------------------------------------------- */

void
nuvashalauncher_download_close_sink (DownloadRequest *request)
{
  if (request->fd >= 0)
    {
      close (request->fd);
      request->fd = -1;
    }
}

void
nuvashalauncher_download_discard_temporary (DownloadRequest *request)
{
  if (request->tmp_path != NULL)
    {
      if (request->parent_fd >= 0 && request->tmp_name != NULL)
        nuvashalauncher_fs_unlink_at (request->parent_fd, request->tmp_name, NULL);
      else
        nuvashalauncher_fs_unlink (request->tmp_path, NULL);
      g_clear_pointer (&request->tmp_path, g_free);
    }
  g_clear_pointer (&request->tmp_name, g_free);
  if (request->parent_fd >= 0)
    {
      close (request->parent_fd);
      request->parent_fd = -1;
    }

  nuvashalauncher_download_close_sink (request);
}

gboolean
nuvashalauncher_download_open_temporary (DownloadRequest *request, GError **error)
{
  g_autofree char *directory = g_path_get_dirname (request->dest_path);

  /* Do not create a temporary beside a destination reached through a
   * symlink. The download is later published with rename(), so accepting a
   * substituted parent would write into a directory other than the one the
   * caller selected. The instance installer creates real private temporary
   * directories, and rejecting symlink parents is the safe default for all
   * other callers too. */
  g_autoptr (GError) fs_error = NULL;
  request->fd = nuvashalauncher_fs_open_temporary_file_nofollow (
    directory, &request->tmp_name, &request->tmp_path, &request->parent_fd,
    &fs_error);
  if (request->fd < 0)
    {
      g_set_error (error, NUVASHALAUNCHER_DOWNLOAD_ERROR, NUVASHALAUNCHER_DOWNLOAD_ERROR_IO,
                   "cannot create temporary file in \"%s\": %s",
                   directory, fs_error != NULL ? fs_error->message : "I/O error");
      return FALSE;
    }

  return TRUE;
}
