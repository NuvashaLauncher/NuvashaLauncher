/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_DOWNLOAD_PRIVATE_H
#define NUVASHALAUNCHER_DOWNLOAD_PRIVATE_H

#include "download.h"

#include <libsoup/soup.h>

#define DOWNLOAD_PRIORITY_BULK 0
#define DOWNLOAD_PRIORITY_INTERACTIVE 100

struct _NuvashaLauncherDownloadService {
  gatomicrefcount ref_count;
  SoupSession *session;
  guint interactive_running;
  guint bulk_running;
  guint bulk_limit;
  guint bulk_success_streak;
  GQueue interactive_waiting;
  GQueue bulk_waiting;
  gboolean prefer_interactive;
  NuvashaLauncherSettings *cache_settings;
  NuvashaLauncherDownloadRedirectFunc redirect_validator;
  GHashTable *host_cooldowns; /* lowercase host -> gint64* monotonic deadline (us) */
  GHashTable *host_bulk_active; /* lowercase host -> GUINT_TO_POINTER(count) */
};

typedef struct _DownloadRequest
{
  GTask *task; /* the only reference: dropped when the request ends */
  NuvashaLauncherDownloadService *service; /* application-owned transfer scheduler */

  /* Set once when the request is created. */
  char *url;
  char *host_key;        /* lowercase host for per-provider scheduling */
  char *dest_path;       /* NULL for a JSON request */
  char *expected_hash;   /* NULL for an unverified request */
  char *expected_hash2;  /* optional secondary digest */
  goffset max_size;      /* -1 when the caller supplied no limit */
  GChecksumType hash_type;
  GChecksumType hash_type2;
  char *body;            /* NULL: a GET request */
  char *user_agent;      /* NULL: the session's own */
  char *auth_header_name;  /* optional auth header name (e.g. "x-api-key") */
  char *auth_header_value; /* optional auth header value (never written to disk) */
  NuvashaLauncherCacheProvider cache_provider;
  NuvashaLauncherDownloadProgressFunc progress;
  gpointer user_data;
  gboolean json;
  gboolean api_cache;
  gboolean api_cache_always;
  char *cache_path;
  char *global_cache_path;
  char *global_cache_tmp_path;
  char *global_cache_tmp_name;
  int global_cache_parent_fd;
  char *stale_json;
  char *cache_etag;
  char *response_etag;
  NuvashaLauncherSettingsCacheExpiration cache_expiration;
  JsonParser *pending_parser;
  char *pending_cache_data;
  gsize pending_cache_len;

  /* Start the cache check and transfer after acquiring a scheduler slot. */
  void (*begin) (struct _DownloadRequest *request);

  /* One attempt at a time. */
  SoupMessage *message;
  GUri *redirect_uri;
  guint redirects;
  GInputStream *source;  /* response body, closed when it ends */
  GBytes *queued_chunk;  /* next block waiting on worker write */
  GByteArray *json_body; /* bounded JSON response being streamed */
  GChecksum *checksum;   /* hash of the received bytes */
  GChecksum *checksum2;  /* optional secondary hash of received bytes */
  char *tmp_path;
  char *tmp_name;
  int parent_fd;
  int fd;
  goffset total;         /* announced length, -1 when unknown */
  goffset done;
  goffset received_bytes;
  GError *pending_error; /* waits for in-flight read/write + stream close */
  GError *worker_error;  /* waits for in-flight read/write */
  gboolean read_in_flight;
  gboolean write_in_flight;
  gboolean read_eof;
  guint http_status;     /* status of a failed attempt */
  guint attempts;        /* attempts used, MAX_ATTEMPTS at most */
  gboolean hash_retried; /* a wrong hash is retried only once */
  gboolean api_cache_mkdir_tried;
  gboolean global_cache_mkdir_tried;
  gboolean holds_slot;
  gint64 cache_mtime;
  guint priority;
  guint retry_source;    /* pending retry timeout, 0 while there is none */
  guint retry_cancel_source; /* cancellation watch for a pending retry */
  guint queue_cancel_source; /* cancellation watch while queued */
  NuvashaLauncherTaskScope *scope;
} DownloadRequest;

NuvashaLauncherTaskScope *nuvashalauncher_download_verify_file_hashes_async (
  GFile *file,
  const char *expected_hash,
  GChecksumType type,
  const char *expected_hash2,
  GChecksumType type2,
  GAsyncReadyCallback callback,
  gpointer user_data);
gboolean nuvashalauncher_download_verify_file_hashes_finish (GAsyncResult *result,
                                                             GError **error);
void nuvashalauncher_download_service_note_cooldown (NuvashaLauncherDownloadService *service,
                                                     const char                     *url,
                                                     guint                           delay_ms);
guint nuvashalauncher_download_service_cooldown_ms (NuvashaLauncherDownloadService *service,
                                                    const char                     *url);
void nuvashalauncher_download_service_note_success (NuvashaLauncherDownloadService *service,
                                                    gboolean                        is_bulk);
void nuvashalauncher_download_service_note_throttle (NuvashaLauncherDownloadService *service);
guint nuvashalauncher_download_service_bulk_limit (const NuvashaLauncherDownloadService *service);

NuvashaLauncherSettings *nuvashalauncher_download_get_cache_settings (DownloadRequest *request);
NuvashaLauncherCacheProvider nuvashalauncher_download_cache_provider_for_url (const char *url);
char *nuvashalauncher_download_api_cache_path (DownloadRequest *request);
char *nuvashalauncher_download_global_cache_path_for_provider (NuvashaLauncherCacheProvider provider,
                                                               GChecksumType                hash_type,
                                                               const char                  *hash);
gboolean nuvashalauncher_download_should_global_cache (const char *dest_path);
JsonParser *nuvashalauncher_download_cache_parser (const char *contents,
                                                   gsize length,
                                                   gint64 file_mtime_seconds,
                                                   gint64 max_age_seconds,
                                                   gboolean *out_fresh,
                                                   char **response,
                                                   char **etag);

GError *nuvashalauncher_download_cancelled_error (void);
void nuvashalauncher_download_request_fail (DownloadRequest *request, GError *error);
void nuvashalauncher_download_request_succeed_json (DownloadRequest *request,
                                        JsonParser *parser);
char *nuvashalauncher_download_cache_encode (const char *response,
                                             const char *etag,
                                             gsize *out_length);
char *nuvashalauncher_download_cache_encode_bytes (const char *response,
                                                   gsize response_len,
                                                   const char *etag,
                                                   gsize *out_length);
void nuvashalauncher_download_cache_write_encoded (DownloadRequest *request,
                                                   char *encoded_data,
                                                   gsize encoded_length);

void nuvashalauncher_download_destroy_source (DownloadRequest *request, guint *source_id);
void nuvashalauncher_download_close_sink (DownloadRequest *request);
void nuvashalauncher_download_discard_temporary (DownloadRequest *request);
gboolean nuvashalauncher_download_open_temporary (DownloadRequest *request, GError **error);

void start_attempt (DownloadRequest *request);
GInputStream *download_finish_response (DownloadRequest *request,
                                       SoupSession *session,
                                       GAsyncResult *result);
void nuvashalauncher_download_start_transfer (DownloadRequest *request);
void nuvashalauncher_download_release_slot (DownloadRequest *request);
SoupSession *get_session (NuvashaLauncherDownloadService *service);
char *url_for_message (const char *url);
gboolean request_was_cancelled (DownloadRequest *request, GError *error);
void request_succeed (DownloadRequest *request);
void nuvashalauncher_download_file_cache_start (DownloadRequest *request);
void json_cache_start (DownloadRequest *request);
void global_cache_copy (DownloadRequest *request);
gboolean queued_cancelled (gpointer user_data);

void nuvashalauncher_download_json_process_body (DownloadRequest *request, GBytes *body);
void nuvashalauncher_download_json_stream_ready (GObject *source, GAsyncResult *result, gpointer user_data);

GError *check_status (DownloadRequest *request);
void end_attempt (DownloadRequest *request, GError *error);
void read_next_chunk (DownloadRequest *request);

#endif /* NUVASHALAUNCHER_DOWNLOAD_PRIVATE_H */
