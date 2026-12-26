/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Asynchronous HTTP downloads: files with checksum verification and
 * cache reuse, plus JSON bodies for metadata and API calls.
 *
 * Every function is asynchronous in the GIO style (_async/_finish) and
 * must be called from the thread-default main context that runs the
 * callbacks, normally the GTK main loop. Nothing here blocks it. The
 * result passed to the callback has no source object: give it straight
 * to the matching _finish() function. */

#ifndef NUVASHALAUNCHER_DOWNLOAD_H
#define NUVASHALAUNCHER_DOWNLOAD_H

#include <gio/gio.h>
#include <json-glib/json-glib.h>

#include "download/cache.h"
#include "util/settings.h"
#include "util/task.h"

G_BEGIN_DECLS

typedef struct _NuvashaLauncherDownloadService NuvashaLauncherDownloadService;

typedef gboolean (*NuvashaLauncherDownloadRedirectFunc) (const char *original_url,
                                                         const char *final_url);

NuvashaLauncherDownloadService *nuvashalauncher_download_service_new (void);
NuvashaLauncherDownloadService *nuvashalauncher_download_service_ref (
  NuvashaLauncherDownloadService *service);
void nuvashalauncher_download_service_unref (NuvashaLauncherDownloadService *service);
void nuvashalauncher_download_service_free (NuvashaLauncherDownloadService *service);
void nuvashalauncher_download_service_set_redirect_validator (
  NuvashaLauncherDownloadService    *service,
  NuvashaLauncherDownloadRedirectFunc validator);
/* Cancel every request waiting for a transfer slot. Active transfers are
 * unaffected; their callers still own their individual cancellables. */
void nuvashalauncher_download_service_cancel_queued (NuvashaLauncherDownloadService *service);
guint nuvashalauncher_download_service_active (const NuvashaLauncherDownloadService *service);
guint nuvashalauncher_download_service_queued_interactive (const NuvashaLauncherDownloadService *service);
guint nuvashalauncher_download_service_queued_bulk (const NuvashaLauncherDownloadService *service);

#define NUVASHALAUNCHER_DOWNLOAD_ERROR (nuvashalauncher_download_error_quark ())

typedef enum {
  NUVASHALAUNCHER_DOWNLOAD_ERROR_NETWORK,       /* connection, DNS, socket, timeout */
  NUVASHALAUNCHER_DOWNLOAD_ERROR_HTTP,          /* an HTTP status that is not success */
  NUVASHALAUNCHER_DOWNLOAD_ERROR_RATE_LIMITED,  /* HTTP 429 */
  NUVASHALAUNCHER_DOWNLOAD_ERROR_CHECKSUM,      /* received bytes have the wrong hash */
  NUVASHALAUNCHER_DOWNLOAD_ERROR_IO,            /* local file system failure */
  NUVASHALAUNCHER_DOWNLOAD_ERROR_CANCELLED,     /* the caller cancelled the request */
  NUVASHALAUNCHER_DOWNLOAD_ERROR_INVALID,       /* unsafe URL, malformed/oversized response */
  NUVASHALAUNCHER_DOWNLOAD_ERROR_SIZE_LIMIT    /* file exceeds the requested size limit */
} NuvashaLauncherDownloadError;

GQuark nuvashalauncher_download_error_quark (void);
gboolean nuvashalauncher_download_error_is_http_not_found (const GError *error);

void nuvashalauncher_download_set_cache_settings (NuvashaLauncherDownloadService *service,
                                      NuvashaLauncherSettings *settings);

/* Progress of a running transfer. @bytes_done is the received byte count,
 * @total is the announced length or -1 when the server did not say.
 * Called on the caller's main context; a download served from the
 * cache reports no progress at all. */
typedef void (*NuvashaLauncherDownloadProgressFunc) (goffset bytes_done,
                                         goffset total,
                                         gpointer user_data);

/* Downloads @url into @dest_path.
 *
 * The body is written to a temporary file next to @dest_path, hashed
 * while it arrives, fsynced and renamed over @dest_path only once it is
 * complete, so a failed, cancelled or wrong download never replaces an
 * existing file and never leaves a temporary file behind.
 *
 * @expected_hash is optional: when it is given, an existing @dest_path
 * with that hash is reused without any request, an existing one with a
 * different hash is treated as corrupt and downloaded again, and the
 * bytes just received are checked against it (a mismatch repeats the
 * transfer at most once). Without @expected_hash nothing can be
 * verified, so the transfer always happens. @hash_type selects the
 * GChecksum used for @expected_hash, normally G_CHECKSUM_SHA1,
 * G_CHECKSUM_SHA256 or G_CHECKSUM_SHA512.
 *
 * Network errors, HTTP 5xx and HTTP 429 are retried up to three times
 * with a short pause, honouring a Retry-After header; HTTP 404 and
 * other statuses are not retried. @dest_path must be an absolute path
 * whose directory already exists.
 *
 * @progress and @callback both receive @user_data. */
NuvashaLauncherTaskScope *nuvashalauncher_download_file_async (NuvashaLauncherDownloadService *service,
                                        const char *url,
                                        const char *dest_path,
                                       const char *expected_hash,
                                       GChecksumType hash_type,
                                       NuvashaLauncherDownloadProgressFunc progress,
                                        GAsyncReadyCallback callback,
                                        gpointer user_data);

/* Like nuvashalauncher_download_file_async(), but rejects a response larger
 * than @max_size bytes. Pass -1 when no caller-supplied limit is available. */
NuvashaLauncherTaskScope *nuvashalauncher_download_file_limited_async (NuvashaLauncherDownloadService *service,
                                                const char *url,
                                                const char *dest_path,
                                                const char *expected_hash,
                                                GChecksumType hash_type,
                                                goffset max_size,
                                                NuvashaLauncherDownloadProgressFunc progress,
                                                GAsyncReadyCallback callback,
                                                gpointer user_data);

/* Like nuvashalauncher_download_file_limited_async(), also verifying a second
 * optional digest (@expected_hash2, @hash_type2) in the same streaming pass. */
NuvashaLauncherTaskScope *nuvashalauncher_download_file_dual_hash_async (NuvashaLauncherDownloadService *service,
                                                                          const char *url,
                                                                          const char *dest_path,
                                                                          const char *expected_hash,
                                                                          GChecksumType hash_type,
                                                                          const char *expected_hash2,
                                                                          GChecksumType hash_type2,
                                                                          goffset max_size,
                                                                          NuvashaLauncherDownloadProgressFunc progress,
                                                                          GAsyncReadyCallback callback,
                                                                          gpointer user_data);

/* TRUE on success. Errors use NuvashaLauncherDownloadError. */
gboolean nuvashalauncher_download_file_finish (GAsyncResult *result,
                                   GError     **error);

/* Fetches @url and parses the response body as JSON, with the same
 * retry and rate limit rules as a file download.
 *
 * The returned parser is owned by the caller; a body that does not
 * parse comes back as a JSON_PARSER_ERROR from json-glib and is not
 * retried. */
NuvashaLauncherTaskScope *nuvashalauncher_download_json_async (NuvashaLauncherDownloadService *service,
                                       const char *url,
                                       GAsyncReadyCallback callback,
                                       gpointer user_data);

/* (transfer full). NULL on error. */
JsonParser *nuvashalauncher_download_json_finish (GAsyncResult *result,
                                      GError     **error);

/* Calculate the hexadecimal digest of @file asynchronously.
 *
 * G_IO_ERROR_NOT_FOUND when there is no such file.
 *
 * (transfer full) lowercase hexadecimal digest. */
NuvashaLauncherTaskScope *nuvashalauncher_download_hash_file_async (GFile *file,
                                             GChecksumType type,
                                             GAsyncReadyCallback callback,
                                             gpointer user_data);

/* (transfer full). NULL on error. */
char *nuvashalauncher_download_hash_file_finish (GAsyncResult *result,
                                     GError     **error);

NuvashaLauncherTaskScope *nuvashalauncher_download_json_cached_async (NuvashaLauncherDownloadService *service,
                                               const char *url,
                                              GAsyncReadyCallback callback,
                                              gpointer user_data);

void nuvashalauncher_download_discard_cached_json (const char *url);
void nuvashalauncher_download_discard_cached_json_for_provider (
  NuvashaLauncherCacheProvider provider,
  const char                  *url,
  const char                  *body,
  const char                  *auth_header_name,
  const char                  *auth_header_value);

/* Reads an existing metadata cache entry without issuing a request. */
JsonParser *nuvashalauncher_download_read_cached_json (const char *url);

/* Like nuvashalauncher_download_json_cached_async(), but always caches
 * regardless of the API response cache toggle. */
NuvashaLauncherTaskScope *nuvashalauncher_download_json_metadata_cached_async (NuvashaLauncherDownloadService *service,
                                                        const char *url,
                                                        GAsyncReadyCallback callback,
                                                        gpointer user_data);

NuvashaLauncherTaskScope *nuvashalauncher_download_json_post_cached_async (NuvashaLauncherDownloadService *service,
                                                    const char *url,
                                                   const char *body,
                                                   const char *user_agent,
                                                   GAsyncReadyCallback callback,
                                                   gpointer user_data);

/* Cached JSON request (GET when @body is NULL, allowlisted read-only POST when
 * @body is non-NULL) routed into @provider's cache directory. When
 * @auth_header_name and @auth_header_value are set, the header is sent on the
 * request and isolated in the cache key by cryptographic hash without writing
 * the raw credential to disk. */
NuvashaLauncherTaskScope *nuvashalauncher_download_json_api_cached_async (
  NuvashaLauncherDownloadService *service,
  NuvashaLauncherCacheProvider    provider,
  const char                     *url,
  const char                     *body,
  const char                     *user_agent,
  const char                     *auth_header_name,
  const char                     *auth_header_value,
  GAsyncReadyCallback             callback,
  gpointer                        user_data);

G_END_DECLS

#endif /* NUVASHALAUNCHER_DOWNLOAD_H */
