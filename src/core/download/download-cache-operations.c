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
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void cache_ready (GObject *, GAsyncResult *, gpointer);
static void cache_info_ready (GObject *, GAsyncResult *, gpointer);
static void cache_load_ready (GObject *, GAsyncResult *, gpointer);
static void global_cache_copy_ready (GObject *, GAsyncResult *, gpointer);
static void global_cache_restore_ready (GObject *, GAsyncResult *, gpointer);
static void global_cache_directory_ready (GObject *, GAsyncResult *, gpointer);
static void global_cache_files_ready (GObject *, GAsyncResult *, gpointer);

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

static void
discard_global_cache_temp (DownloadRequest *request)
{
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
    {
      close (request->global_cache_parent_fd);
      request->global_cache_parent_fd = -1;
    }
}

void
global_cache_copy (DownloadRequest *request)
{
  g_autofree char *cache_dir = nuvashalauncher_cache_get_files_directory ();
  g_autoptr (GError) tmp_error = NULL;
  int tmp_fd = -1;

  discard_global_cache_temp (request);
  tmp_fd = nuvashalauncher_fs_open_temporary_file_nofollow (
    cache_dir, &request->global_cache_tmp_name, &request->global_cache_tmp_path,
    &request->global_cache_parent_fd, &tmp_error);
  if (tmp_fd < 0)
    {
      if (g_error_matches (tmp_error, G_FILE_ERROR, G_FILE_ERROR_NOENT) &&
          !request->global_cache_mkdir_tried)
        {
          g_autoptr (GFile) directory_file = g_file_new_for_path (cache_dir);
          g_autoptr (GFile) parent = g_file_get_parent (directory_file);

          request->global_cache_mkdir_tried = TRUE;
          nuvashalauncher_fs_make_directory_async (
            parent, G_PRIORITY_DEFAULT, g_task_get_cancellable (request->task),
            global_cache_directory_ready, request);
          return;
        }

      if (tmp_error != NULL)
        g_debug ("the global file cache was not written: %s", tmp_error->message);
      request_succeed (request);
      return;
    }

  {
    int src_fd = open (request->dest_path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (src_fd >= 0)
      {
        gboolean cloned = nuvashalauncher_fs_try_clone_fd (src_fd, tmp_fd);
        close (src_fd);
        if (cloned)
          {
            g_autofree char *destination_name = g_path_get_basename (request->global_cache_path);
            g_autoptr (GError) rename_error = NULL;

            close (tmp_fd);
            if (!nuvashalauncher_fs_rename_at (request->global_cache_parent_fd,
                                               request->global_cache_tmp_name,
                                               destination_name, &rename_error))
              {
                g_debug ("the global file cache was not renamed: %s",
                         rename_error->message);
                discard_global_cache_temp (request);
              }
            else
              {
                g_clear_pointer (&request->global_cache_tmp_path, g_free);
                g_clear_pointer (&request->global_cache_tmp_name, g_free);
                if (request->global_cache_parent_fd >= 0)
                  {
                    close (request->global_cache_parent_fd);
                    request->global_cache_parent_fd = -1;
                  }
              }
            request_succeed (request);
            return;
          }
      }
  }

  close (tmp_fd);
  {
    g_autoptr (GFile) source = g_file_new_for_path (request->dest_path);
    g_autoptr (GFile) destination =
      g_file_new_for_path (request->global_cache_tmp_path);

    nuvashalauncher_fs_copy_async (source, destination,
                                   G_FILE_COPY_OVERWRITE | G_FILE_COPY_NOFOLLOW_SYMLINKS,
                                   G_PRIORITY_DEFAULT,
                                   g_task_get_cancellable (request->task),
                                   NULL, NULL, global_cache_copy_ready, request);
  }
}

/* Restore a verified global artifact through the same no-follow temporary
 * file path used by a network download. Never copy directly over an instance
 * destination: it may have been replaced by a symlink since the cache check. */
static void
global_cache_restore (DownloadRequest *request)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GFile) source =
    g_file_new_for_path (request->global_cache_path);
  g_autoptr (GFile) destination = NULL;

  /* Refresh cache entry mtime on hit so pruning acts as true LRU. */
  (void) utimensat (AT_FDCWD, request->global_cache_path, NULL, AT_SYMLINK_NOFOLLOW);

  if (!nuvashalauncher_download_open_temporary (request, &error))
    {
      nuvashalauncher_download_request_fail (request, g_steal_pointer (&error));
      return;
    }

  {
    int src_fd = open (request->global_cache_path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (src_fd >= 0)
      {
        gboolean cloned = nuvashalauncher_fs_try_clone_fd (src_fd, request->fd);
        close (src_fd);
        if (cloned)
          {
            g_autofree char *destination_name = g_path_get_basename (request->dest_path);
            g_autoptr (GError) rename_error = NULL;

            nuvashalauncher_download_close_sink (request);
            if (!nuvashalauncher_fs_rename_at (request->parent_fd, request->tmp_name,
                                               destination_name, &rename_error))
              {
                nuvashalauncher_download_request_fail (
                  request,
                  g_error_new (NUVASHALAUNCHER_DOWNLOAD_ERROR,
                               NUVASHALAUNCHER_DOWNLOAD_ERROR_IO,
                               "cannot restore \"%s\": %s", request->dest_path,
                               rename_error->message));
                return;
              }
            request_succeed (request);
            return;
          }
      }
  }

  destination = g_file_new_for_path (request->tmp_path);
  nuvashalauncher_download_close_sink (request);
  nuvashalauncher_fs_copy_async (source, destination,
                                 G_FILE_COPY_OVERWRITE | G_FILE_COPY_NOFOLLOW_SYMLINKS,
                                 G_PRIORITY_DEFAULT,
                                 g_task_get_cancellable (request->task),
                                 NULL, NULL, global_cache_restore_ready,
                                 request);
}

static void
global_cache_restore_ready (GObject *source, GAsyncResult *result,
                            gpointer user_data)
{
  DownloadRequest *request = user_data;
  g_autoptr (GError) error = NULL;
  GFile *temporary = G_FILE (source);

  if (!nuvashalauncher_fs_copy_finish (temporary, result, &error))
    {
      if (request_was_cancelled (request, error))
        {
          nuvashalauncher_download_request_fail (
            request, nuvashalauncher_download_cancelled_error ());
          return;
        }
      nuvashalauncher_download_discard_temporary (request);
      start_attempt (request);
      return;
    }

  /* global_cache_hash_ready() already verified global_cache_path against
   * expected_hash before copying into the exclusive tmp_path, so publish it
   * directly just like the FICLONE fast path without a third full-file read. */
  {
    g_autofree char *destination_name = g_path_get_basename (request->dest_path);
    g_autoptr (GError) rename_error = NULL;

    if (!nuvashalauncher_fs_rename_at (request->parent_fd, request->tmp_name,
                                       destination_name, &rename_error))
      {
        nuvashalauncher_download_request_fail (
          request,
          g_error_new (NUVASHALAUNCHER_DOWNLOAD_ERROR,
                       NUVASHALAUNCHER_DOWNLOAD_ERROR_IO,
                       "cannot restore \"%s\": %s", request->dest_path,
                       rename_error->message));
        return;
      }
  }

  request_succeed (request);
}

static void
global_cache_directory_ready (GObject *source, GAsyncResult *result,
                               gpointer user_data)
{
  DownloadRequest *request = user_data;
  g_autoptr (GError) error = NULL;
  g_autofree char *directory = nuvashalauncher_cache_get_files_directory ();
  g_autoptr (GFile) files = g_file_new_for_path (directory);

  if (!nuvashalauncher_fs_make_directory_finish (G_FILE (source), result, &error) &&
      !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_EXISTS))
    {
      if (g_cancellable_is_cancelled (g_task_get_cancellable (request->task)))
        {
          nuvashalauncher_download_request_fail (request, nuvashalauncher_download_cancelled_error ());
          return;
        }
      g_debug ("the global file cache directory was not created: %s",
               error->message);
      request_succeed (request);
      return;
    }

  nuvashalauncher_fs_make_directory_async (files, G_PRIORITY_DEFAULT,
                               g_task_get_cancellable (request->task),
                               global_cache_files_ready, request);
}

static void
global_cache_files_ready (GObject *source, GAsyncResult *result,
                           gpointer user_data)
{
  DownloadRequest *request = user_data;
  g_autoptr (GError) error = NULL;

  if (!nuvashalauncher_fs_make_directory_finish (G_FILE (source), result, &error) &&
      !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_EXISTS))
    {
      if (g_cancellable_is_cancelled (g_task_get_cancellable (request->task)))
        {
          nuvashalauncher_download_request_fail (request, nuvashalauncher_download_cancelled_error ());
          return;
        }
      g_debug ("the global file cache directory was not created: %s",
               error->message);
      request_succeed (request);
      return;
    }

  global_cache_copy (request);
}

static void
global_cache_copy_ready (GObject *source, GAsyncResult *result,
                          gpointer user_data)
{
  DownloadRequest *request = user_data;
  g_autoptr (GError) error = NULL;

  if (!nuvashalauncher_fs_copy_finish (G_FILE (source), result, &error))
    {
      discard_global_cache_temp (request);
      if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        g_debug ("the global file cache was not written: %s", error->message);
    }

  if (g_cancellable_is_cancelled (g_task_get_cancellable (request->task)) ||
      g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    {
      discard_global_cache_temp (request);
      nuvashalauncher_download_request_fail (request, nuvashalauncher_download_cancelled_error ());
      return;
    }

  if (error == NULL && request->global_cache_parent_fd >= 0 &&
      request->global_cache_tmp_name != NULL && request->global_cache_path != NULL)
    {
      g_autofree char *destination_name = g_path_get_basename (request->global_cache_path);
      g_autoptr (GError) rename_error = NULL;

      if (!nuvashalauncher_fs_rename_at (request->global_cache_parent_fd,
                                         request->global_cache_tmp_name,
                                         destination_name, &rename_error))
        {
          g_debug ("the global file cache was not renamed: %s",
                   rename_error->message);
          discard_global_cache_temp (request);
        }
      else
        {
          g_clear_pointer (&request->global_cache_tmp_path, g_free);
          g_clear_pointer (&request->global_cache_tmp_name, g_free);
          close (request->global_cache_parent_fd);
          request->global_cache_parent_fd = -1;
        }
    }

  /* dest_path was already verified by hash and atomically renamed into place
   * before global_cache_copy() ran, so no second disk re-hash is needed. */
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
    g_autoptr (GFile) file = g_file_new_for_path (request->cache_path);

    g_file_query_info_async (file,
                             G_FILE_ATTRIBUTE_STANDARD_TYPE ","
                             G_FILE_ATTRIBUTE_STANDARD_SIZE ","
                             G_FILE_ATTRIBUTE_TIME_MODIFIED,
                             G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
                             G_PRIORITY_DEFAULT,
                             g_task_get_cancellable (request->task),
                             cache_info_ready, request);
  }
}

static void
cache_info_ready (GObject *source, GAsyncResult *result, gpointer user_data)
{
  DownloadRequest *request = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GFileInfo) info =
    g_file_query_info_finish (G_FILE (source), result, &error);

  if (info == NULL)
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

  if (g_file_info_get_file_type (info) != G_FILE_TYPE_REGULAR ||
      g_file_info_get_size (info) > NUVASHALAUNCHER_FS_MAX_REMOTE_JSON_SIZE)
    {
      start_attempt (request);
      return;
    }

  request->cache_mtime =
    (gint64) g_file_info_get_attribute_uint64 (info, G_FILE_ATTRIBUTE_TIME_MODIFIED);

  g_file_load_contents_async (G_FILE (source),
                               g_task_get_cancellable (request->task),
                               cache_load_ready, request);
}

typedef struct {
  char *contents;
  gsize length;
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

  g_free (state->contents);
  g_clear_object (&state->parser);
  g_free (state->response);
  g_free (state->etag);
  g_free (state);
}

static void
cache_parse_worker (GTask *task,
                    gpointer source_object G_GNUC_UNUSED,
                    gpointer task_data,
                    GCancellable *cancellable G_GNUC_UNUSED)
{
  CacheParseTask *state = task_data;

  if (g_task_return_error_if_cancelled (task))
    return;

  state->parser = nuvashalauncher_download_cache_parser (
    state->contents, state->length, state->mtime, state->expiration,
    &state->fresh, &state->response, &state->etag);
  g_clear_pointer (&state->contents, g_free);
  state->length = 0;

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

static void
cache_load_ready (GObject *source, GAsyncResult *result, gpointer user_data)
{
  DownloadRequest *request = user_data;
  g_autoptr (GError) error = NULL;
  g_autofree char *contents = NULL;
  gsize length = 0;
  CacheParseTask *state = NULL;
  g_autoptr (GTask) parse_task = NULL;

  if (!g_file_load_contents_finish (G_FILE (source), result, &contents,
                                    &length, NULL, &error))
    {
      if (request_was_cancelled (request, error))
        {
          nuvashalauncher_download_request_fail (request, nuvashalauncher_download_cancelled_error ());
          return;
        }

      start_attempt (request);
      return;
    }

  if (g_cancellable_is_cancelled (g_task_get_cancellable (request->task)))
    {
      nuvashalauncher_download_request_fail (request, nuvashalauncher_download_cancelled_error ());
      return;
    }

  state = g_new0 (CacheParseTask, 1);
  state->contents = g_steal_pointer (&contents);
  state->length = length;
  state->mtime = request->cache_mtime;
  state->expiration = (gint64) request->cache_expiration;

  parse_task = g_task_new (NULL, g_task_get_cancellable (request->task),
                           cache_parse_ready, request);
  g_task_set_task_data (parse_task, state,
                        (GDestroyNotify) cache_parse_task_free);
  g_task_run_in_thread (parse_task, cache_parse_worker);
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
