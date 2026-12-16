/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#define _GNU_SOURCE

/* File and API response cache flow for downloads. */
#include "download-private.h"
#include "cache.h"
#include "util/fs.h"
#include "util/settings.h"
#include "util/task-private.h"
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void cache_ready (GObject *, GAsyncResult *, gpointer);
static void global_cache_copy_thread_ready (GObject *, GAsyncResult *, gpointer);
static void global_cache_restore_thread_ready (GObject *, GAsyncResult *, gpointer);

/* ---------------------------------------------------------- *
 * Checking the cache before downloading
 * ---------------------------------------------------------- */

static gboolean
cache_file_too_large (DownloadRequest *request, const char *path)
{
  struct stat info;

  return request->max_size >= 0 && lstat (path, &info) == 0 &&
         S_ISREG (info.st_mode) && info.st_size > request->max_size;
}

void
nuvashalauncher_download_file_cache_start (DownloadRequest *request)
{
  if (request->expected_hash == NULL)
    {
      /* Without an expected hash there is nothing an existing file
         could be compared against. The slot is already held. */
      start_attempt (request);
      return;
    }

  g_autoptr (GFile) destination = g_file_new_for_path (request->dest_path);

  nuvashalauncher_task_scope_release_when_done (
    nuvashalauncher_download_verify_file_hashes_async (
      destination, request->expected_hash, request->hash_type,
      request->expected_hash2, request->hash_type2, cache_ready, request),
    g_task_get_cancellable (request->task));
}

typedef struct {
  char *dest_path;
  char *global_cache_path;
  char *cache_dir;
} GlobalCacheCopyData;

static void
global_cache_copy_data_free (GlobalCacheCopyData *data)
{
  g_free (data->dest_path);
  g_free (data->global_cache_path);
  g_free (data->cache_dir);
  g_free (data);
}

static void
global_cache_copy_thread (GTask *task,
                          gpointer source_object G_GNUC_UNUSED,
                          gpointer task_data,
                          GCancellable *cancellable)
{
  GlobalCacheCopyData *data = task_data;
  g_autoptr (GError) error = NULL;
  g_autofree char *tmp_name = NULL;
  g_autofree char *tmp_path = NULL;
  int parent_fd = -1;
  int tmp_fd = -1;
  gboolean populated = FALSE;

  if (g_mkdir_with_parents (data->cache_dir, 0755) != 0)
    {
      int errsv = errno;
      g_task_return_new_error (task, G_FILE_ERROR, g_file_error_from_errno (errsv),
                               "cannot create cache directory \"%s\": %s",
                               data->cache_dir, g_strerror (errsv));
      return;
    }

  tmp_fd = nuvashalauncher_fs_open_temporary_file_nofollow (
    data->cache_dir, &tmp_name, &tmp_path, &parent_fd, &error);
  if (tmp_fd < 0)
    {
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  {
    int src_fd = open (data->dest_path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (src_fd >= 0)
      {
        populated = nuvashalauncher_fs_try_clone_fd (src_fd, tmp_fd);
        close (src_fd);
      }
  }
  close (tmp_fd);

  if (!populated)
    {
      g_autoptr (GFile) source = g_file_new_for_path (data->dest_path);
      g_autoptr (GFile) destination = g_file_new_for_path (tmp_path);

      if (!g_file_copy (source, destination,
                        G_FILE_COPY_OVERWRITE | G_FILE_COPY_NOFOLLOW_SYMLINKS,
                        cancellable, NULL, NULL, &error))
        {
          if (parent_fd >= 0 && tmp_name != NULL)
            nuvashalauncher_fs_unlink_at (parent_fd, tmp_name, NULL);
          if (parent_fd >= 0)
            close (parent_fd);
          g_task_return_error (task, g_steal_pointer (&error));
          return;
        }
    }

  {
    g_autofree char *destination_name = g_path_get_basename (data->global_cache_path);
    if (!nuvashalauncher_fs_rename_at (parent_fd, tmp_name, destination_name, &error))
      {
        if (parent_fd >= 0 && tmp_name != NULL)
          nuvashalauncher_fs_unlink_at (parent_fd, tmp_name, NULL);
        if (parent_fd >= 0)
          close (parent_fd);
        g_task_return_error (task, g_steal_pointer (&error));
        return;
      }
  }

  if (parent_fd >= 0)
    close (parent_fd);
  g_task_return_boolean (task, TRUE);
}

void
global_cache_copy (DownloadRequest *request)
{
  GlobalCacheCopyData *data = g_new0 (GlobalCacheCopyData, 1);
  g_autoptr (GTask) task = g_task_new (NULL,
                                       g_task_get_cancellable (request->task),
                                       global_cache_copy_thread_ready, request);

  data->dest_path = g_strdup (request->dest_path);
  data->global_cache_path = g_strdup (request->global_cache_path);
  data->cache_dir = nuvashalauncher_cache_get_files_directory ();
  g_task_set_task_data (task, data, (GDestroyNotify) global_cache_copy_data_free);
  g_task_run_in_thread (task, global_cache_copy_thread);
}

static void
global_cache_copy_thread_ready (GObject *source G_GNUC_UNUSED,
                                GAsyncResult *result,
                                gpointer user_data)
{
  DownloadRequest *request = user_data;
  g_autoptr (GError) error = NULL;

  if (!g_task_propagate_boolean (G_TASK (result), &error))
    {
      if (request_was_cancelled (request, error))
        {
          nuvashalauncher_download_request_fail (
            request, nuvashalauncher_download_cancelled_error ());
          return;
        }
      if (error != NULL)
        g_debug ("the global file cache was not written: %s", error->message);
    }

  /* dest_path was already verified by hash and atomically renamed into place
   * before global_cache_copy() ran, so no second disk re-hash is needed. */
  request_succeed (request);
}

typedef struct {
  char *global_cache_path;
  char *dest_path;
} GlobalCacheRestoreData;

static void
global_cache_restore_data_free (GlobalCacheRestoreData *data)
{
  g_free (data->global_cache_path);
  g_free (data->dest_path);
  g_free (data);
}

static void
global_cache_restore_thread (GTask *task,
                             gpointer source_object G_GNUC_UNUSED,
                             gpointer task_data,
                             GCancellable *cancellable)
{
  GlobalCacheRestoreData *data = task_data;
  g_autoptr (GError) error = NULL;
  g_autofree char *dest_dir = g_path_get_dirname (data->dest_path);
  g_autofree char *tmp_name = NULL;
  g_autofree char *tmp_path = NULL;
  int parent_fd = -1;
  int tmp_fd = -1;
  gboolean populated = FALSE;

  /* Refresh cache entry mtime on hit so pruning acts as true LRU. */
  (void) utimensat (AT_FDCWD, data->global_cache_path, NULL, AT_SYMLINK_NOFOLLOW);

  tmp_fd = nuvashalauncher_fs_open_temporary_file_nofollow (
    dest_dir, &tmp_name, &tmp_path, &parent_fd, &error);
  if (tmp_fd < 0)
    {
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  {
    int src_fd = open (data->global_cache_path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (src_fd >= 0)
      {
        populated = nuvashalauncher_fs_try_clone_fd (src_fd, tmp_fd);
        close (src_fd);
      }
  }
  close (tmp_fd);

  if (!populated)
    {
      g_autoptr (GFile) source = g_file_new_for_path (data->global_cache_path);
      g_autoptr (GFile) destination = g_file_new_for_path (tmp_path);

      if (!g_file_copy (source, destination,
                        G_FILE_COPY_OVERWRITE | G_FILE_COPY_NOFOLLOW_SYMLINKS,
                        cancellable, NULL, NULL, &error))
        {
          if (parent_fd >= 0 && tmp_name != NULL)
            nuvashalauncher_fs_unlink_at (parent_fd, tmp_name, NULL);
          if (parent_fd >= 0)
            close (parent_fd);
          g_task_return_error (task, g_steal_pointer (&error));
          return;
        }
    }

  {
    g_autofree char *destination_name = g_path_get_basename (data->dest_path);
    if (!nuvashalauncher_fs_rename_at (parent_fd, tmp_name, destination_name, &error))
      {
        if (parent_fd >= 0 && tmp_name != NULL)
          nuvashalauncher_fs_unlink_at (parent_fd, tmp_name, NULL);
        if (parent_fd >= 0)
          close (parent_fd);
        g_task_return_error (task, g_steal_pointer (&error));
        return;
      }
  }

  if (parent_fd >= 0)
    close (parent_fd);
  g_task_return_boolean (task, TRUE);
}

/* Restore a verified global artifact through the same no-follow temporary
 * file path used by a network download. Never copy directly over an instance
 * destination: it may have been replaced by a symlink since the cache check. */
static void
global_cache_restore (DownloadRequest *request)
{
  GlobalCacheRestoreData *data = g_new0 (GlobalCacheRestoreData, 1);
  g_autoptr (GTask) task = g_task_new (NULL,
                                       g_task_get_cancellable (request->task),
                                       global_cache_restore_thread_ready, request);

  data->global_cache_path = g_strdup (request->global_cache_path);
  data->dest_path = g_strdup (request->dest_path);
  g_task_set_task_data (task, data, (GDestroyNotify) global_cache_restore_data_free);
  g_task_run_in_thread (task, global_cache_restore_thread);
}

static void
global_cache_restore_thread_ready (GObject *source G_GNUC_UNUSED,
                                   GAsyncResult *result,
                                   gpointer user_data)
{
  DownloadRequest *request = user_data;
  g_autoptr (GError) error = NULL;

  if (!g_task_propagate_boolean (G_TASK (result), &error))
    {
      if (request_was_cancelled (request, error))
        {
          nuvashalauncher_download_request_fail (
            request, nuvashalauncher_download_cancelled_error ());
          return;
        }
      start_attempt (request);
      return;
    }

  request_succeed (request);
}

static void
global_cache_hash_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                         gpointer user_data)
{
  DownloadRequest *request = user_data;
  g_autoptr (GError) error = NULL;
  gboolean matched = nuvashalauncher_download_verify_file_hashes_finish (result, &error);

  if (request_was_cancelled (request, error))
    {
      nuvashalauncher_download_request_fail (request, nuvashalauncher_download_cancelled_error ());
      return;
    }

  if (matched && cache_file_too_large (request, request->global_cache_path))
    {
      start_attempt (request);
      return;
    }

  if (matched)
    {
      global_cache_restore (request);
      return;
    }

  /* A corrupt cache entry would otherwise be hashed again by every download
     of this file: drop it so the fresh download can replace it. */
  if (error == NULL && request->global_cache_path != NULL)
    nuvashalauncher_fs_unlink (request->global_cache_path, NULL);

  start_attempt (request);
}

typedef struct {
  char *cache_path;
  gint64 mtime;
  gint64 expiration;
  JsonParser *parser;
  char *response;
  char *etag;
  gboolean fresh;
} CacheParseTask;

static void
cache_parse_task_free (CacheParseTask *state)
{
  if (state == NULL)
    return;

  g_free (state->cache_path);
  g_clear_object (&state->parser);
  g_free (state->response);
  g_free (state->etag);
  g_free (state);
}

static void
cache_parse_worker (GTask *task,
                    gpointer source_object G_GNUC_UNUSED,
                    gpointer task_data,
                    GCancellable *cancellable)
{
  CacheParseTask *state = task_data;
  int fd;
  struct stat st;
  g_autoptr (GByteArray) buf = NULL;

  if (g_task_return_error_if_cancelled (task))
    return;

  fd = open (state->cache_path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
  if (fd < 0)
    {
      g_task_return_boolean (task, TRUE);
      return;
    }

  if (fstat (fd, &st) != 0 || !S_ISREG (st.st_mode) ||
      st.st_size < 0 || st.st_size > NUVASHALAUNCHER_FS_MAX_REMOTE_JSON_SIZE)
    {
      close (fd);
      g_task_return_boolean (task, TRUE);
      return;
    }

  state->mtime = (gint64) st.st_mtim.tv_sec;
  buf = g_byte_array_sized_new ((guint) MIN (st.st_size, 65536) + 1);

  for (;;)
    {
      char chunk[16384];
      ssize_t n;

      if (g_cancellable_is_cancelled (cancellable))
        {
          close (fd);
          g_task_return_error_if_cancelled (task);
          return;
        }

      n = read (fd, chunk, sizeof chunk);
      if (n < 0)
        {
          if (errno == EINTR)
            continue;
          close (fd);
          g_task_return_boolean (task, TRUE);
          return;
        }
      if (n == 0)
        break;
      if ((gsize) buf->len + (gsize) n > (gsize) NUVASHALAUNCHER_FS_MAX_REMOTE_JSON_SIZE)
        {
          close (fd);
          g_task_return_boolean (task, TRUE);
          return;
        }
      g_byte_array_append (buf, (const guint8 *) chunk, (guint) n);
    }

  close (fd);

  {
    guint8 nul = 0;
    g_byte_array_append (buf, &nul, 1);
  }

  state->parser = nuvashalauncher_download_cache_parser (
    (const char *) buf->data, buf->len - 1, state->mtime, state->expiration,
    &state->fresh, &state->response, &state->etag);

  g_task_return_boolean (task, TRUE);
}

static void
cache_parse_ready (GObject *source G_GNUC_UNUSED,
                   GAsyncResult *result,
                   gpointer user_data)
{
  DownloadRequest *request = user_data;
  GTask *task = G_TASK (result);
  g_autoptr (GError) error = NULL;
  CacheParseTask *state = g_task_get_task_data (task);

  g_task_propagate_boolean (task, &error);

  if (request_was_cancelled (request, error))
    {
      nuvashalauncher_download_request_fail (
        request, nuvashalauncher_download_cancelled_error ());
      return;
    }

  if (state == NULL)
    {
      start_attempt (request);
      return;
    }

  request->cache_mtime = state->mtime;
  g_clear_pointer (&request->cache_etag, g_free);
  request->cache_etag = g_steal_pointer (&state->etag);

  if (state->fresh && state->parser != NULL)
    {
      nuvashalauncher_download_request_succeed_json (
        request, g_steal_pointer (&state->parser));
      return;
    }

  if (state->response == NULL)
    {
      start_attempt (request);
      return;
    }

  /* Keep only a valid JSON response. It may still be useful if the
   * refresh cannot reach Modrinth. */
  g_clear_pointer (&request->stale_json, g_free);
  request->stale_json = g_steal_pointer (&state->response);
  start_attempt (request);
}

void
json_cache_start (DownloadRequest *request)
{
  NuvashaLauncherSettings *settings = nuvashalauncher_download_get_cache_settings (request);

  request->api_cache = request->api_cache_always ||
    nuvashalauncher_settings_get_cache_modrinth_api_responses (settings);
  request->cache_expiration = nuvashalauncher_settings_get_cache_expiration (settings);

  if (!request->api_cache)
    {
      start_attempt (request);
      return;
    }

  request->cache_path = nuvashalauncher_download_api_cache_path (request);
  {
    CacheParseTask *state = g_new0 (CacheParseTask, 1);
    g_autoptr (GTask) parse_task = NULL;

    state->cache_path = g_strdup (request->cache_path);
    state->expiration = (gint64) request->cache_expiration;

    parse_task = g_task_new (NULL, g_task_get_cancellable (request->task),
                             cache_parse_ready, request);
    g_task_set_task_data (parse_task, state,
                          (GDestroyNotify) cache_parse_task_free);
    g_task_run_in_thread (parse_task, cache_parse_worker);
  }
}

static void
cache_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
             gpointer user_data)
{
  DownloadRequest *request = user_data;
  g_autoptr (GError) error = NULL;
  gboolean matched = nuvashalauncher_download_verify_file_hashes_finish (result, &error);

  if (request_was_cancelled (request, error))
    {
      nuvashalauncher_download_request_fail (request, nuvashalauncher_download_cancelled_error ());
      return;
    }

  if (matched && !cache_file_too_large (request, request->dest_path))
    {
      /* The file on disk already holds exactly what was asked for. */
      request_succeed (request);
      return;
    }

  g_clear_error (&error);
  if (!nuvashalauncher_download_should_global_cache (request->dest_path))
    {
      start_attempt (request);
      return;
    }
  request->global_cache_path =
    nuvashalauncher_download_global_cache_path (request->hash_type,
                                                request->expected_hash);
  {
    g_autoptr (GFile) global =
      g_file_new_for_path (request->global_cache_path);
    nuvashalauncher_task_scope_release_when_done (
      nuvashalauncher_download_verify_file_hashes_async (
        global, request->expected_hash, request->hash_type,
        request->expected_hash2, request->hash_type2,
        global_cache_hash_ready, request),
      g_task_get_cancellable (request->task));
  }
}
