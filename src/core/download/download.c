/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#define _GNU_SOURCE

/* Asynchronous HTTP downloads on top of libsoup 3 and GIO.
 *
 * A file is written into a temporary file next to its destination, the
 * received bytes are hashed while they arrive, the finished file is
 * fsynced and only then renamed over the destination. A transfer that
 * fails, is cancelled or has the wrong hash therefore never touches a
 * file already in place and never leaves a temporary file behind.
 *
 * Everything runs asynchronously in the caller's thread-default main
 * context, normally the GTK main loop: no operation blocks the loop,
 * and fsync(2) after a completed transfer runs in a worker thread.
 *
 * The module keeps one SoupSession and a counter of running transfers
 * for the life of the process, so all of its functions must be called
 * from the same main context. */

#include "download.h"
#include "util/errors.h"
#include "download-private.h"
#include "http-client.h"

#include "cache.h"
#include "util/fs.h"
#include "util/task-private.h"

#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <libsoup/soup.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* API documents are parsed in the main context. Refuse unexpectedly huge
 * responses before they can monopolize memory or freeze the UI. */

GQuark
nuvashalauncher_download_error_quark (void)
{
  return g_quark_from_static_string ("nuvashalauncher-download-error");
}

gboolean
nuvashalauncher_download_error_is_http_not_found (const GError *error)
{
  return error != NULL &&
         error->domain == NUVASHALAUNCHER_DOWNLOAD_ERROR &&
         error->code == NUVASHALAUNCHER_DOWNLOAD_ERROR_HTTP &&
         error->message != NULL &&
         (g_str_has_prefix (error->message, "HTTP 404 ") ||
          strstr (error->message, "HTTP 404") != NULL);
}

/* ---------------------------------------------------------- *
 * State shared by every request
 * ---------------------------------------------------------- */

/* One session for the whole launcher: a session per download would
 * throw away the connection pool. It lives until the process exits. */

guint
nuvashalauncher_download_service_active (const NuvashaLauncherDownloadService *service)
{
  return service == NULL ? 0 : service->interactive_running +
                                service->bulk_running;
}

guint
nuvashalauncher_download_service_queued_interactive (const NuvashaLauncherDownloadService *service)
{
  return service == NULL ? 0 :
    g_queue_get_length ((GQueue *) &service->interactive_waiting);
}

guint
nuvashalauncher_download_service_queued_bulk (const NuvashaLauncherDownloadService *service)
{
  return service == NULL ? 0 :
    g_queue_get_length ((GQueue *) &service->bulk_waiting);
}

NuvashaLauncherDownloadService *
nuvashalauncher_download_service_new (void)
{
  NuvashaLauncherDownloadService *service = g_new0 (NuvashaLauncherDownloadService, 1);
  g_atomic_ref_count_init (&service->ref_count);
  g_queue_init (&service->interactive_waiting);
  g_queue_init (&service->bulk_waiting);
  service->prefer_interactive = TRUE;
  return service;
}

NuvashaLauncherDownloadService *
nuvashalauncher_download_service_ref (NuvashaLauncherDownloadService *service)
{
  g_return_val_if_fail (service != NULL, NULL);
  g_atomic_ref_count_inc (&service->ref_count);
  return service;
}

void
nuvashalauncher_download_service_unref (NuvashaLauncherDownloadService *service)
{
  if (service == NULL || !g_atomic_ref_count_dec (&service->ref_count))
    return;

  if (service->session != NULL)
    soup_session_abort (service->session);
  g_clear_object (&service->session);
  g_clear_object (&service->cache_settings);
  g_free (service);
}

void
nuvashalauncher_download_service_set_redirect_validator (
  NuvashaLauncherDownloadService     *service,
  NuvashaLauncherDownloadRedirectFunc validator)
{
  g_return_if_fail (service != NULL);
  service->redirect_validator = validator;
}

void
nuvashalauncher_download_service_free (NuvashaLauncherDownloadService *owned_service)
{
  if (owned_service == NULL)
    return;
  nuvashalauncher_download_service_cancel_queued (owned_service);
  nuvashalauncher_download_service_unref (owned_service);
}

SoupSession *
get_session (NuvashaLauncherDownloadService *service)
{
  if (service->session == NULL)
    /* Set connection limits when constructing the session so they match
       the transfer scheduler. */
    service->session = nuvashalauncher_http_session_new (60, MAX_CONCURRENT, MAX_CONCURRENT);

  return service->session;
}

/* The URL without query or fragment. Query parameters may carry
 * signatures or tokens, and error messages end up in the log. */
char *
url_for_message (const char *url)
{
  if (url == NULL)
    return g_strdup ("");

  g_autoptr (GUri) uri = g_uri_parse (url, SOUP_HTTP_URI_FLAGS, NULL);
  if (uri != NULL && g_uri_get_scheme (uri) != NULL && g_uri_get_host (uri) != NULL)
    {
      g_autoptr (GUri) clean = g_uri_build (
        G_URI_FLAGS_NONE,
        g_uri_get_scheme (uri),
        NULL,
        g_uri_get_host (uri),
        g_uri_get_port (uri),
        g_uri_get_path (uri) != NULL ? g_uri_get_path (uri) : "",
        NULL,
        NULL);
      if (clean != NULL)
        return g_uri_to_string (clean);
    }

  const char *end = strpbrk (url, "?#");

  return end == NULL ? g_strdup (url) : g_strndup (url, end - url);
}

GError *
nuvashalauncher_download_cancelled_error (void)
{
  return g_error_new (NUVASHALAUNCHER_DOWNLOAD_ERROR, NUVASHALAUNCHER_DOWNLOAD_ERROR_CANCELLED,
                      "the download was cancelled");
}

/* Cancellation wins over whatever the transport reported, so a
 * cancelled transfer is never reported as a network error. */
gboolean
request_was_cancelled (DownloadRequest *request, GError *error)
{
  if (g_cancellable_is_cancelled (g_task_get_cancellable (request->task)))
    return TRUE;

  return error != NULL &&
         nuvashalauncher_error_is_cancelled (error);
}

/* TRUE when libsoup accepts the string as the URL of a request. */
static gboolean
usable_url (const char *url)
{
  if (url == NULL || *url == '\0')
    return FALSE;

  g_autoptr (GUri) uri = g_uri_parse (url, SOUP_HTTP_URI_FLAGS, NULL);
  if (uri == NULL)
    return FALSE;

  const char *scheme = g_uri_get_scheme (uri);
  const char *host = g_uri_get_host (uri);
  if (scheme == NULL || host == NULL || *host == '\0' || g_uri_get_userinfo (uri) != NULL)
    return FALSE;

  if (g_ascii_strcasecmp (scheme, "https") == 0)
    return TRUE;

  if (g_ascii_strcasecmp (scheme, "http") == 0)
    {
      g_autoptr (GInetAddress) address = g_inet_address_new_from_string (host);
      return g_ascii_strcasecmp (host, "localhost") == 0 ||
             (address != NULL && g_inet_address_get_is_loopback (address));
    }

  return FALSE;
}

static gboolean
usable_expected_hash (const char *hash, GChecksumType type)
{
  gssize digest_length = g_checksum_type_get_length (type);

  if (hash == NULL || digest_length <= 0 ||
      strlen (hash) != (gsize) digest_length * 2)
    return FALSE;

  for (const char *p = hash; *p != '\0'; p++)
    if (!g_ascii_isxdigit (*p))
      return FALSE;

  return TRUE;
}

/* ---------------------------------------------------------- *
 * Scheduler slot management
 * ---------------------------------------------------------- */

void
nuvashalauncher_download_start_transfer (DownloadRequest *request)
{
  NuvashaLauncherDownloadService *service = request->service;

  /* Run local cache/hash checks before acquiring a network concurrency slot
   * so cache hits never stall queued network transfers. */
  if (request->begin != start_attempt)
    {
      nuvashalauncher_task_scope_set_state (request->scope, NUVASHALAUNCHER_TASK_STATE_RUNNING);
      request->begin (request);
      return;
    }

  gboolean interactive = request->priority >= DOWNLOAD_PRIORITY_INTERACTIVE;
  guint total = service->interactive_running + service->bulk_running;
  gboolean has_slot = total < MAX_CONCURRENT &&
                      (interactive || service->bulk_running < MAX_BULK_CONCURRENT);

  if (has_slot)
    {
      if (interactive)
        service->interactive_running++;
      else
        service->bulk_running++;
      request->holds_slot = TRUE;
      nuvashalauncher_task_scope_set_state (request->scope, NUVASHALAUNCHER_TASK_STATE_RUNNING);
      g_debug ("download operation=%" G_GUINT64_FORMAT " start pool=%s active=%u queued=%u/%u",
               nuvashalauncher_task_scope_get_id (request->scope), interactive ? "interactive" : "bulk",
               nuvashalauncher_download_service_active (service),
               nuvashalauncher_download_service_queued_interactive (service),
               nuvashalauncher_download_service_queued_bulk (service));
      request->begin (request);
      return;
    }

  GQueue *queue = interactive ? &service->interactive_waiting
                              : &service->bulk_waiting;
  GCancellable *cancellable = g_task_get_cancellable (request->task);

  g_queue_push_tail (queue, request);
  g_debug ("download operation=%" G_GUINT64_FORMAT " queued pool=%s queued=%u/%u",
           nuvashalauncher_task_scope_get_id (request->scope), interactive ? "interactive" : "bulk",
           nuvashalauncher_download_service_queued_interactive (service),
           nuvashalauncher_download_service_queued_bulk (service));

  /* Watched through the scope, so the watch is removed along with every
     other source this request owns. nuvashalauncher_cancellable_watch() hands the
     callback this request and not the cancellable, which a cancellable
     source would have done instead. */
  request->queue_cancel_source =
    nuvashalauncher_cancellable_watch (cancellable, queued_cancelled, request, NULL);
}

void
nuvashalauncher_download_release_slot (DownloadRequest *request)
{
  NuvashaLauncherDownloadService *service = request->service;
  if (service == NULL || !request->holds_slot)
    return;

  request->holds_slot = FALSE;
  if (request->priority >= DOWNLOAD_PRIORITY_INTERACTIVE)
    service->interactive_running--;
  else
    service->bulk_running--;

  while (service->interactive_running + service->bulk_running < MAX_CONCURRENT)
    {
      DownloadRequest *next = NULL;
      gboolean interactive_available =
        !g_queue_is_empty (&service->interactive_waiting);
      gboolean bulk_available =
        service->bulk_running < MAX_BULK_CONCURRENT &&
        !g_queue_is_empty (&service->bulk_waiting);

      /* Alternate between classes whenever both have work. This preserves
       * responsiveness without allowing a long stream of interactive/API
       * requests to starve the bulk queue. Priority still applies within
       * each class through g_queue_insert_sorted(). */
      if (interactive_available && bulk_available && service->prefer_interactive)
        next = g_queue_pop_head (&service->interactive_waiting);
      else if (interactive_available && !bulk_available)
        next = g_queue_pop_head (&service->interactive_waiting);
      else if (bulk_available)
        next = g_queue_pop_head (&service->bulk_waiting);
      else if (interactive_available)
        next = g_queue_pop_head (&service->interactive_waiting);

      if (next == NULL)
        break;

      nuvashalauncher_download_destroy_source (next, &next->queue_cancel_source);

      if (next->priority >= DOWNLOAD_PRIORITY_INTERACTIVE)
        {
          service->interactive_running++;
          service->prefer_interactive = FALSE;
        }
      else
        {
          service->bulk_running++;
          service->prefer_interactive = TRUE;
        }
      next->holds_slot = TRUE;
      nuvashalauncher_task_scope_set_state (next->scope, NUVASHALAUNCHER_TASK_STATE_RUNNING);
      g_debug ("download operation=%" G_GUINT64_FORMAT " dequeued active=%u queued=%u/%u",
               nuvashalauncher_task_scope_get_id (next->scope), nuvashalauncher_download_service_active (service),
               nuvashalauncher_download_service_queued_interactive (service),
               nuvashalauncher_download_service_queued_bulk (service));
      next->begin (next);
    }
}

void
nuvashalauncher_download_service_cancel_queued (NuvashaLauncherDownloadService *owned_service)
{
  if (owned_service == NULL)
    return;
  NuvashaLauncherDownloadService *service = owned_service;

  while (!g_queue_is_empty (&service->interactive_waiting))
    {
      DownloadRequest *request =
        g_queue_pop_head (&service->interactive_waiting);
      nuvashalauncher_download_destroy_source (request, &request->queue_cancel_source);
      nuvashalauncher_download_request_fail (request, nuvashalauncher_download_cancelled_error ());
    }

  while (!g_queue_is_empty (&service->bulk_waiting))
    {
      DownloadRequest *request = g_queue_pop_head (&service->bulk_waiting);
      nuvashalauncher_download_destroy_source (request, &request->queue_cancel_source);
      nuvashalauncher_download_request_fail (request, nuvashalauncher_download_cancelled_error ());
    }
}

/* ---------------------------------------------------------- *
 * Ending a request
 * ---------------------------------------------------------- */

void
nuvashalauncher_download_destroy_source (DownloadRequest *request, guint *source_id)
{
  if (*source_id == 0)
    return;

  GMainContext *context =
    request->task != NULL ? g_task_get_context (request->task) : NULL;
  GSource *source = g_main_context_find_source_by_id (context, *source_id);

  *source_id = 0;
  if (source != NULL)
    g_source_destroy (source);
}

static void
request_free (DownloadRequest *request)
{
  if (request->scope != NULL)
    {
      nuvashalauncher_task_scope_set_state (request->scope, NUVASHALAUNCHER_TASK_STATE_CLEANING);
      g_debug ("download operation=%" G_GUINT64_FORMAT " cleaning",
               nuvashalauncher_task_scope_get_id (request->scope));
    }
  if (request->retry_source != 0)
    nuvashalauncher_task_scope_remove_source (request->scope, request->retry_source);

  nuvashalauncher_download_destroy_source (request, &request->retry_cancel_source);
  nuvashalauncher_download_destroy_source (request, &request->queue_cancel_source);
  if (request->service != NULL)
    {
      g_queue_remove (&request->service->interactive_waiting, request);
      g_queue_remove (&request->service->bulk_waiting, request);
      g_clear_pointer (&request->service, nuvashalauncher_download_service_unref);
    }

  nuvashalauncher_download_close_sink (request);
  g_clear_pointer (&request->queued_chunk, g_bytes_unref);
  g_clear_pointer (&request->json_body, g_byte_array_unref);
  g_clear_pointer (&request->checksum, g_checksum_free);
  g_clear_pointer (&request->checksum2, g_checksum_free);
  g_clear_pointer (&request->tmp_path, g_free);
  g_clear_pointer (&request->tmp_name, g_free);
  g_clear_pointer (&request->scope, nuvashalauncher_task_scope_unref);
  if (request->parent_fd >= 0)
    close (request->parent_fd);
  if (request->global_cache_tmp_path != NULL)
    {
      if (request->global_cache_parent_fd >= 0 && request->global_cache_tmp_name != NULL)
        nuvashalauncher_fs_unlink_at (request->global_cache_parent_fd,
                                      request->global_cache_tmp_name, NULL);
      else
        nuvashalauncher_fs_unlink (request->global_cache_tmp_path, NULL);
      g_clear_pointer (&request->global_cache_tmp_path, g_free);
    }
  g_clear_pointer (&request->global_cache_tmp_name, g_free);
  if (request->global_cache_parent_fd >= 0)
    close (request->global_cache_parent_fd);
  g_clear_object (&request->source);
  g_clear_object (&request->message);
  g_clear_object (&request->task);
  g_clear_error (&request->pending_error);
  g_clear_error (&request->worker_error);
  g_clear_pointer (&request->redirect_uri, g_uri_unref);
  g_free (request->url);
  g_free (request->dest_path);
  g_free (request->expected_hash);
  g_free (request->expected_hash2);
  g_free (request->body);
  g_free (request->user_agent);
  g_free (request->cache_path);
  g_free (request->global_cache_path);
  g_free (request->stale_json);
  g_free (request->cache_etag);
  g_free (request->response_etag);
  g_clear_object (&request->pending_parser);
  g_free (request->pending_cache_data);
  g_free (request);
}

/* Every answer is given in the same order: the request is torn down first,
   the task is completed second. The caller's callback is free to drop the
   last reference on the scope, and request_free() still has to reach the
   scope to take this request's sources off it. */
void
nuvashalauncher_download_request_fail (DownloadRequest *request, GError *error)
{
  g_autoptr (NuvashaLauncherTaskScope) scope =
    request->scope != NULL ? nuvashalauncher_task_scope_ref (request->scope) : NULL;
  gboolean cancelled = g_error_matches (error, NUVASHALAUNCHER_DOWNLOAD_ERROR,
                                        NUVASHALAUNCHER_DOWNLOAD_ERROR_CANCELLED);

  if (scope != NULL)
    nuvashalauncher_task_scope_set_state (scope, cancelled ? NUVASHALAUNCHER_TASK_STATE_CANCELLED
                                                           : NUVASHALAUNCHER_TASK_STATE_FAILED);
  if (scope != NULL)
    g_debug ("download operation=%" G_GUINT64_FORMAT " %s",
             nuvashalauncher_task_scope_get_id (scope), cancelled ? "cancelled" : "failed");
  nuvashalauncher_download_discard_temporary (request);
  if (request->service != NULL)
    {
      g_queue_remove (&request->service->interactive_waiting, request);
      g_queue_remove (&request->service->bulk_waiting, request);
    }
  nuvashalauncher_download_release_slot (request);
  request_free (request);
  if (scope != NULL)
    nuvashalauncher_task_scope_return_error (scope, error);
  else
    g_clear_error (&error);
}

void
request_succeed (DownloadRequest *request)
{
  g_autoptr (NuvashaLauncherTaskScope) scope =
    request->scope != NULL ? nuvashalauncher_task_scope_ref (request->scope) : NULL;
  if (scope != NULL)
    g_debug ("download operation=%" G_GUINT64_FORMAT " completed",
             nuvashalauncher_task_scope_get_id (scope));

  if (request->service != NULL)
    {
      g_queue_remove (&request->service->interactive_waiting, request);
      g_queue_remove (&request->service->bulk_waiting, request);
    }
  nuvashalauncher_download_release_slot (request);
  request_free (request);
  if (scope != NULL)
    nuvashalauncher_task_scope_return_boolean (scope, TRUE);
}

void
nuvashalauncher_download_request_succeed_json (DownloadRequest *request, JsonParser *parser)
{
  g_autoptr (NuvashaLauncherTaskScope) scope =
    request->scope != NULL ? nuvashalauncher_task_scope_ref (request->scope) : NULL;
  if (scope != NULL)
    g_debug ("download operation=%" G_GUINT64_FORMAT " completed",
             nuvashalauncher_task_scope_get_id (scope));

  if (request->service != NULL)
    {
      g_queue_remove (&request->service->interactive_waiting, request);
      g_queue_remove (&request->service->bulk_waiting, request);
    }
  nuvashalauncher_download_release_slot (request);
  request_free (request);
  if (scope != NULL)
    nuvashalauncher_task_scope_return_pointer (scope, parser, g_object_unref);
  else
    g_clear_object (&parser);
}

/* Transfer and retry state machine lives in nuvashalauncher-download-transfer.c. */
NuvashaLauncherTaskScope *
nuvashalauncher_download_file_async (NuvashaLauncherDownloadService *service, const char *url,
                          const char *dest_path,
                         const char *expected_hash,
                         GChecksumType hash_type,
                          NuvashaLauncherDownloadProgressFunc progress,
                          GAsyncReadyCallback callback,
                          gpointer user_data)
{
  return nuvashalauncher_download_file_limited_async (
    service, url, dest_path, expected_hash, hash_type, -1, progress, callback,
    user_data);
}

NuvashaLauncherTaskScope *
nuvashalauncher_download_file_limited_async (NuvashaLauncherDownloadService *service,
                          const char *url, const char *dest_path,
                          const char *expected_hash, GChecksumType hash_type,
                          goffset max_size,
                          NuvashaLauncherDownloadProgressFunc progress,
                          GAsyncReadyCallback callback, gpointer user_data)
{
  return nuvashalauncher_download_file_dual_hash_async (
    service, url, dest_path, expected_hash, hash_type, NULL, G_CHECKSUM_SHA1,
    max_size, progress, callback, user_data);
}

NuvashaLauncherTaskScope *
nuvashalauncher_download_file_dual_hash_async (NuvashaLauncherDownloadService *service,
                          const char *url, const char *dest_path,
                          const char *expected_hash, GChecksumType hash_type,
                          const char *expected_hash2, GChecksumType hash_type2,
                          goffset max_size,
                          NuvashaLauncherDownloadProgressFunc progress,
                          GAsyncReadyCallback callback, gpointer user_data)
{
  g_return_val_if_fail (service != NULL, NULL);
  g_return_val_if_fail (url != NULL, NULL);
  g_return_val_if_fail (dest_path != NULL, NULL);
  g_return_val_if_fail (g_path_is_absolute (dest_path), NULL);
  g_return_val_if_fail (max_size >= -1, NULL);

  g_autoptr (NuvashaLauncherTaskScope) scope =
    nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);

  /* Cancellation is reported by this module, in its own error domain,
     so GTask must not replace the error with G_IO_ERROR_CANCELLED. */
  g_task_set_check_cancellable (nuvashalauncher_task_scope_task (scope), FALSE);

  if ((expected_hash != NULL &&
       !usable_expected_hash (expected_hash, hash_type)) ||
      (expected_hash2 != NULL &&
       !usable_expected_hash (expected_hash2, hash_type2)))
    {
      nuvashalauncher_task_scope_return_error_deferred (
        scope,
        g_error_new_literal (NUVASHALAUNCHER_DOWNLOAD_ERROR,
                             NUVASHALAUNCHER_DOWNLOAD_ERROR_INVALID,
                             "the expected checksum is not valid"));
      return g_steal_pointer (&scope);
    }

  if (!usable_url (url))
    {
      g_autofree char *shown = url_for_message (url);

      nuvashalauncher_task_scope_return_error_deferred (
        scope,
        g_error_new (NUVASHALAUNCHER_DOWNLOAD_ERROR,
                     NUVASHALAUNCHER_DOWNLOAD_ERROR_INVALID,
                     "\"%s\" is not a usable download url", shown));
      return g_steal_pointer (&scope);
    }

  DownloadRequest *request = g_new0 (DownloadRequest, 1);
  request->parent_fd = -1;
  request->global_cache_parent_fd = -1;

  /* Held: the request holds a reference until freed. */
  request->scope = nuvashalauncher_task_scope_ref (scope);
  request->service = nuvashalauncher_download_service_ref (service);
  request->task = g_object_ref (nuvashalauncher_task_scope_task (scope));
  request->url = g_strdup (url);
  request->dest_path = g_strdup (dest_path);
  request->expected_hash = g_strdup (expected_hash);
  request->expected_hash2 = g_strdup (expected_hash2);
  request->max_size = max_size;
  request->hash_type = hash_type;
  request->hash_type2 = hash_type2;
  request->progress = progress;
  request->user_data = user_data;
  request->fd = -1;
  request->total = -1;
  request->priority = DOWNLOAD_PRIORITY_BULK;
  request->begin = nuvashalauncher_download_file_cache_start;

  nuvashalauncher_download_start_transfer (request);

  return g_steal_pointer (&scope);
}

gboolean
nuvashalauncher_download_file_finish (GAsyncResult *result, GError **error)
{
  g_return_val_if_fail (nuvashalauncher_task_result_is_valid (result, "nuvashalauncher-task-scope"), FALSE);

  return g_task_propagate_boolean (G_TASK (result), error);
}

NuvashaLauncherTaskScope *
nuvashalauncher_download_json_async (NuvashaLauncherDownloadService *service, const char *url,
                         GAsyncReadyCallback callback,
                         gpointer user_data)
{
  g_return_val_if_fail (service != NULL, NULL);
  g_return_val_if_fail (url != NULL, NULL);

  g_autoptr (NuvashaLauncherTaskScope) scope =
    nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);

  /* See nuvashalauncher_download_file_async(). */
  g_task_set_check_cancellable (nuvashalauncher_task_scope_task (scope), FALSE);

  if (!usable_url (url))
    {
      g_autofree char *shown = url_for_message (url);

      nuvashalauncher_task_scope_return_error_deferred (
        scope,
        g_error_new (NUVASHALAUNCHER_DOWNLOAD_ERROR,
                     NUVASHALAUNCHER_DOWNLOAD_ERROR_INVALID,
                     "\"%s\" is not a usable download url", shown));
      return g_steal_pointer (&scope);
    }

   DownloadRequest *request = g_new0 (DownloadRequest, 1);
   request->parent_fd = -1;
   request->global_cache_parent_fd = -1;

  /* Held: the request holds a reference until freed. */
  request->scope = nuvashalauncher_task_scope_ref (scope);
   request->service = nuvashalauncher_download_service_ref (service);
   request->task = g_object_ref (nuvashalauncher_task_scope_task (scope));
  request->url = g_strdup (url);
  request->json = TRUE;
  request->user_data = user_data;
  request->fd = -1;
  request->total = -1;
  request->priority = DOWNLOAD_PRIORITY_INTERACTIVE;
  request->begin = start_attempt;

  nuvashalauncher_download_start_transfer (request);

  return g_steal_pointer (&scope);
}

void
nuvashalauncher_download_set_cache_settings (NuvashaLauncherDownloadService *service,
                                  NuvashaLauncherSettings *settings)
{
  g_return_if_fail (service != NULL);
  g_return_if_fail (settings == NULL || NUVASHALAUNCHER_IS_SETTINGS (settings));

  g_set_object (&service->cache_settings, settings);
}

JsonParser *
nuvashalauncher_download_json_finish (GAsyncResult *result, GError **error)
{
  g_return_val_if_fail (nuvashalauncher_task_result_is_valid (result, "nuvashalauncher-task-scope"), NULL);

  return g_task_propagate_pointer (G_TASK (result), error);
}

static NuvashaLauncherTaskScope *
download_json_cached_internal (NuvashaLauncherDownloadService *service,
                               const char *url,
                               gboolean always_cache,
                               GAsyncReadyCallback callback,
                               gpointer user_data)
{
  g_return_val_if_fail (service != NULL, NULL);
  g_return_val_if_fail (url != NULL, NULL);
  g_autoptr (NuvashaLauncherTaskScope) scope =
    nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);

  g_task_set_check_cancellable (nuvashalauncher_task_scope_task (scope), FALSE);
  if (!usable_url (url))
    {
      g_autofree char *shown = url_for_message (url);
      nuvashalauncher_task_scope_return_error_deferred (
        scope,
        g_error_new (NUVASHALAUNCHER_DOWNLOAD_ERROR,
                     NUVASHALAUNCHER_DOWNLOAD_ERROR_INVALID,
                     "\"%s\" is not a usable download url", shown));
      return g_steal_pointer (&scope);
    }

  DownloadRequest *request = g_new0 (DownloadRequest, 1);
  request->parent_fd = -1;
  request->global_cache_parent_fd = -1;
  /* Held: the request holds a reference until freed. */
  request->scope = nuvashalauncher_task_scope_ref (scope);
  request->service = nuvashalauncher_download_service_ref (service);
  request->task = g_object_ref (nuvashalauncher_task_scope_task (scope));
  request->url = g_strdup (url);
  request->json = TRUE;
  request->api_cache_always = always_cache;
  request->fd = -1;
  request->total = -1;
  request->priority = DOWNLOAD_PRIORITY_INTERACTIVE;
  request->begin = json_cache_start;
  nuvashalauncher_download_start_transfer (request);

  return g_steal_pointer (&scope);
}

NuvashaLauncherTaskScope *
nuvashalauncher_download_json_cached_async (NuvashaLauncherDownloadService *service, const char *url,
                                GAsyncReadyCallback callback,
                                gpointer user_data)
{
  return download_json_cached_internal (service, url, FALSE, callback, user_data);
}

NuvashaLauncherTaskScope *
nuvashalauncher_download_json_metadata_cached_async (NuvashaLauncherDownloadService *service,
                                         const char *url,
                                         GAsyncReadyCallback callback,
                                         gpointer user_data)
{
  return download_json_cached_internal (service, url, TRUE, callback, user_data);
}

NuvashaLauncherTaskScope *
nuvashalauncher_download_json_post_cached_async (NuvashaLauncherDownloadService *service,
                                     const char *url, const char *body,
                                     const char *user_agent,
                                     GAsyncReadyCallback callback,
                                     gpointer user_data)
{
  g_return_val_if_fail (service != NULL, NULL);
  g_return_val_if_fail (url != NULL, NULL);
  g_return_val_if_fail (body != NULL, NULL);
  g_autoptr (NuvashaLauncherTaskScope) scope =
    nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);

  g_task_set_check_cancellable (nuvashalauncher_task_scope_task (scope), FALSE);
  if (!usable_url (url))
    {
      g_autofree char *shown = url_for_message (url);
      nuvashalauncher_task_scope_return_error_deferred (
        scope,
        g_error_new (NUVASHALAUNCHER_DOWNLOAD_ERROR, NUVASHALAUNCHER_DOWNLOAD_ERROR_INVALID,
                     "\"%s\" is not a usable request url", shown));
      return g_steal_pointer (&scope);
    }

   DownloadRequest *request = g_new0 (DownloadRequest, 1);
   request->parent_fd = -1;
   request->global_cache_parent_fd = -1;
  /* Held: the request holds a reference until freed. */
  request->scope = nuvashalauncher_task_scope_ref (scope);
   request->service = nuvashalauncher_download_service_ref (service);
   request->task = g_object_ref (nuvashalauncher_task_scope_task (scope));
  request->url = g_strdup (url);
  request->body = g_strdup (body);
  request->user_agent = g_strdup (user_agent);
  request->json = TRUE;
  request->fd = -1;
  request->total = -1;
  request->priority = DOWNLOAD_PRIORITY_INTERACTIVE;
  request->begin = json_cache_start;
  nuvashalauncher_download_start_transfer (request);

  return g_steal_pointer (&scope);
}
