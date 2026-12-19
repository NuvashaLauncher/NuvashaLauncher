/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Safe .tar.gz extraction and installation for Eclipse Temurin JDKs. */
#define _GNU_SOURCE

#include "java-download-private.h"
#include "util/fs.h"
#include "java.h"
#include "java-private.h"

#include <archive.h>
#include <archive_entry.h>
#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* ---------------------------------------------------------- *
 * Safe .tar.gz extraction and installation
 * ---------------------------------------------------------- */

static gboolean
relative_path_is_safe (const char *path)
{
  const char *p = path;

  if (path == NULL || *path == '\0' || path[0] == '/')
    return FALSE;

  if (strchr (path, '\\') != NULL)
    return FALSE;

  while (*p != '\0')
    {
      const char *slash = strchr (p, '/');
      gsize len = slash != NULL ? (gsize) (slash - p) : strlen (p);

      if (len == 0 ||
          (len == 1 && p[0] == '.') ||
          (len == 2 && p[0] == '.' && p[1] == '.'))
        return FALSE;

      if (slash == NULL)
        break;
      p = slash + 1;
    }

  return TRUE;
}

static gboolean
symlink_target_stays_inside_root (const char *rel_link_path, const char *target)
{
  gint depth = 0;
  g_autofree char *parent = NULL;
  const char *p;

  if (target == NULL || *target == '\0' || target[0] == '/' || strchr (target, '\\') != NULL)
    return FALSE;

  parent = g_path_get_dirname (rel_link_path);
  if (g_strcmp0 (parent, ".") != 0)
    {
      p = parent;
      while (*p != '\0')
        {
          const char *slash = strchr (p, '/');
          depth++;
          if (slash == NULL)
            break;
          p = slash + 1;
        }
    }

  p = target;
  while (*p != '\0')
    {
      const char *slash = strchr (p, '/');
      gsize len = slash != NULL ? (gsize) (slash - p) : strlen (p);

      if (len == 2 && p[0] == '.' && p[1] == '.')
        {
          depth--;
          if (depth < 0)
            return FALSE;
        }
      else if (len > 0 && !(len == 1 && p[0] == '.'))
        {
          depth++;
        }

      if (slash == NULL)
        break;
      p = slash + 1;
    }

  return TRUE;
}

static char *
strip_top_directory (const char *raw_name, char **top_prefix, gboolean *is_root_dir)
{
  const char *p = raw_name;
  const char *slash;
  gsize prefix_len;
  const char *rest;
  gsize rest_len;

  *is_root_dir = FALSE;

  if (p == NULL)
    return NULL;

  while (p[0] == '.' && p[1] == '/')
    p += 2;

  if (*p == '\0' || g_str_equal (p, "."))
    {
      *is_root_dir = TRUE;
      return NULL;
    }

  if (*p == '/')
    return NULL;

  slash = strchr (p, '/');
  if (slash == NULL)
    {
      if (*top_prefix == NULL)
        *top_prefix = g_strdup (p);
      if (g_strcmp0 (*top_prefix, p) == 0)
        {
          *is_root_dir = TRUE;
          return NULL;
        }
      return NULL;
    }

  prefix_len = (gsize) (slash - p);
  if (prefix_len == 0)
    return NULL;

  if (*top_prefix == NULL)
    *top_prefix = g_strndup (p, prefix_len);
  else if (strlen (*top_prefix) != prefix_len || strncmp (*top_prefix, p, prefix_len) != 0)
    return NULL;

  rest = slash + 1;
  rest_len = strlen (rest);
  while (rest_len > 0 && rest[rest_len - 1] == '/')
    rest_len--;

  if (rest_len == 0)
    {
      *is_root_dir = TRUE;
      return NULL;
    }

  return g_strndup (rest, rest_len);
}

static gboolean
write_all_fd (int fd, const void *buffer, gsize size, GError **error)
{
  const guint8 *ptr = buffer;
  gsize remaining = size;

  while (remaining > 0)
    {
      ssize_t written = write (fd, ptr, remaining);

      if (written < 0)
        {
          if (errno == EINTR)
            continue;
          g_set_error (error, NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR,
                       NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_IO,
                       "write failed: %s", g_strerror (errno));
          return FALSE;
        }
      ptr += written;
      remaining -= (gsize) written;
    }

  return TRUE;
}

static gboolean
extract_temurin_tar_gz (const char *archive_path,
                        const char *dest_dir,
                        GCancellable *cancellable,
                        GError **error)
{
  struct archive *archive = NULL;
  struct archive_entry *header = NULL;
  g_autofree char *top_prefix = NULL;
  g_autoptr (GPtrArray) created_symlinks = g_ptr_array_new_with_free_func (g_free);
  guint entries = 0;
  guint64 total_bytes = 0;
  int fd = -1;
  int status;
  gboolean ok = FALSE;

  fd = open (archive_path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
  if (fd < 0)
    {
      g_set_error (error, NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR,
                   NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_ARCHIVE,
                   "cannot open archive: %s", g_strerror (errno));
      return FALSE;
    }

  archive = archive_read_new ();
  archive_read_support_filter_gzip (archive);
  archive_read_support_format_tar (archive);

  if (archive_read_open_fd (archive, fd, 65536) != ARCHIVE_OK)
    {
      g_set_error (error, NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR,
                   NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_ARCHIVE,
                   "cannot read archive: %s", archive_error_string (archive));
      goto out;
    }

  while ((status = archive_read_next_header (archive, &header)) == ARCHIVE_OK ||
         status == ARCHIVE_WARN)
    {
      const char *raw_name;
      mode_t filetype;
      gboolean is_root_dir = FALSE;
      g_autofree char *rel_path = NULL;

      if (g_cancellable_is_cancelled (cancellable))
        {
          g_set_error_literal (error, NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR,
                               NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_CANCELLED,
                               "download cancelled");
          goto out;
        }

      if (++entries > JAVA_DOWNLOAD_MAX_ENTRIES)
        {
          g_set_error_literal (error, NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR,
                               NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_ARCHIVE,
                               "Java archive contains too many entries");
          goto out;
        }

      if (archive_entry_hardlink (header) != NULL)
        {
          g_set_error_literal (error, NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR,
                               NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_ARCHIVE,
                               "Java archive contains an unsupported hard link");
          goto out;
        }

      raw_name = archive_entry_pathname (header);
      filetype = archive_entry_filetype (header);
      rel_path = strip_top_directory (raw_name, &top_prefix, &is_root_dir);

      if (is_root_dir)
        {
          if (archive_read_data_skip (archive) != ARCHIVE_OK)
            {
              g_set_error_literal (error, NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR,
                                   NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_ARCHIVE,
                                   "Java archive is truncated");
              goto out;
            }
          continue;
        }

      if (rel_path == NULL || !relative_path_is_safe (rel_path))
        {
          g_set_error (error, NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR,
                       NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_ARCHIVE,
                       "Java archive contains an unsafe path: %s",
                       raw_name != NULL ? raw_name : "");
          goto out;
        }

      if (filetype == AE_IFDIR)
        {
          if (!nuvashalauncher_fs_make_directory_tree_nofollow (dest_dir, rel_path, 0755, error))
            goto out;
        }
      else if (filetype == AE_IFREG)
        {
          int perm = archive_entry_perm (header);
          int file_mode = (perm & 0111) ? 0755 : 0644;
          int out_fd = nuvashalauncher_fs_open_file_nofollow (
            dest_dir, rel_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC,
            0755, file_mode, error);
          const void *block = NULL;
          size_t block_size = 0;
          la_int64_t offset = 0;
          int data_status;

          if (out_fd < 0)
            goto out;

          while ((data_status = archive_read_data_block (archive, &block,
                                                         &block_size, &offset)) == ARCHIVE_OK ||
                 data_status == ARCHIVE_WARN)
            {
              if (g_cancellable_is_cancelled (cancellable))
                {
                  close (out_fd);
                  g_set_error_literal (error, NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR,
                                       NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_CANCELLED,
                                       "download cancelled");
                  goto out;
                }

              if (block_size > JAVA_DOWNLOAD_MAX_UNPACKED_SIZE - total_bytes)
                {
                  close (out_fd);
                  g_set_error_literal (error, NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR,
                                       NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_ARCHIVE,
                                       "Java archive exceeds maximum unpacked size");
                  goto out;
                }

              total_bytes += block_size;
              if (!write_all_fd (out_fd, block, block_size, error))
                {
                  close (out_fd);
                  goto out;
                }
            }

          if (close (out_fd) != 0)
            {
              g_set_error (error, NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR,
                           NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_IO,
                           "cannot close extracted file: %s", g_strerror (errno));
              goto out;
            }
          if (data_status != ARCHIVE_EOF)
            {
              g_set_error (error, NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR,
                           NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_ARCHIVE,
                           "cannot extract file: %s", archive_error_string (archive));
              goto out;
            }
        }
      else if (filetype == AE_IFLNK)
        {
          const char *link_target = archive_entry_symlink (header);
          g_autofree char *parent_rel = g_path_get_dirname (rel_path);
          g_autofree char *base_name = g_path_get_basename (rel_path);
          g_autofree char *parent_abs = NULL;
          int dir_fd = -1;

          if (!symlink_target_stays_inside_root (rel_path, link_target))
            {
              g_set_error (error, NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR,
                           NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_ARCHIVE,
                           "Java archive contains an unsafe symbolic link: %s",
                           rel_path);
              goto out;
            }

          if (g_strcmp0 (parent_rel, ".") != 0)
            {
              if (!nuvashalauncher_fs_make_directory_tree_nofollow (dest_dir, parent_rel, 0755, error))
                goto out;
              parent_abs = g_build_filename (dest_dir, parent_rel, NULL);
            }
          else
            {
              parent_abs = g_strdup (dest_dir);
            }

          dir_fd = nuvashalauncher_fs_open_directory_nofollow (parent_abs, error);
          if (dir_fd < 0)
            goto out;

          if (symlinkat (link_target, dir_fd, base_name) < 0 && errno != EEXIST)
            {
              int saved = errno;
              close (dir_fd);
              g_set_error (error, NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR,
                           NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_IO,
                           "cannot create symbolic link: %s", g_strerror (saved));
              goto out;
            }
          close (dir_fd);
          g_ptr_array_add (created_symlinks, g_build_filename (parent_abs, base_name, NULL));
        }
      else
        {
          g_set_error_literal (error, NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR,
                               NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_ARCHIVE,
                               "Java archive contains an unsupported entry type");
          goto out;
        }
    }

  if (status != ARCHIVE_EOF)
    {
      g_set_error (error, NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR,
                   NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_ARCHIVE,
                   "archive read error: %s", archive_error_string (archive));
      goto out;
    }

  if (created_symlinks->len > 0)
    {
      g_autofree char *real_root = realpath (dest_dir, NULL);
      gsize root_len = real_root != NULL ? strlen (real_root) : 0;

      if (real_root == NULL)
        {
          g_set_error_literal (error, NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR,
                               NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_IO,
                               "cannot resolve extraction directory");
          goto out;
        }

      for (guint i = 0; i < created_symlinks->len; i++)
        {
          const char *link_path = g_ptr_array_index (created_symlinks, i);
          g_autofree char *resolved = realpath (link_path, NULL);

          if (resolved != NULL)
            {
              gboolean inside = g_strcmp0 (resolved, real_root) == 0 ||
                                (g_str_has_prefix (resolved, real_root) &&
                                 resolved[root_len] == G_DIR_SEPARATOR);
              if (!inside)
                {
                  g_unlink (link_path);
                  g_set_error_literal (error, NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR,
                                       NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_ARCHIVE,
                                       "Java archive contains a symbolic link escaping the target directory");
                  goto out;
                }
            }
          else if (errno != ENOENT)
            {
              g_unlink (link_path);
              g_set_error (error, NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR,
                           NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_ARCHIVE,
                           "Java archive contains an invalid symbolic link: %s",
                           g_strerror (errno));
              goto out;
            }
          else
            {
              /* Dangling symlink: reject it so chained relative links cannot
               * point outside the extraction root to a non-existent path. */
              g_unlink (link_path);
              g_set_error_literal (error, NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR,
                                   NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_ARCHIVE,
                                   "Java archive contains a dangling symbolic link");
              goto out;
            }
        }
    }

  ok = TRUE;

out:
  if (archive != NULL)
    {
      archive_read_close (archive);
      archive_read_free (archive);
    }
  if (fd >= 0)
    close (fd);
  return ok;
}

typedef struct {
  NuvashaLauncherTaskScope *scope;
  NuvashaLauncherDownloadService *service;
  NuvashaLauncherJavaRelease *release;
  char *target_dir;
  char *tmp_dir;
  char *archive_path;
  NuvashaLauncherJavaDownloadProgressFunc progress;
  gpointer progress_data;
  GDestroyNotify progress_destroy;
} InstallState;

static void
install_state_clear_progress (InstallState *state)
{
  gpointer data = state->progress_data;
  GDestroyNotify destroy = state->progress_destroy;

  state->progress = NULL;
  state->progress_data = NULL;
  state->progress_destroy = NULL;

  if (destroy != NULL)
    destroy (data);
}

static void
install_state_free (InstallState *state)
{
  if (state == NULL)
    return;

  install_state_clear_progress (state);

  if (state->archive_path != NULL)
    {
      nuvashalauncher_fs_unlink (state->archive_path, NULL);
      g_free (state->archive_path);
    }
  if (state->tmp_dir != NULL)
    {
      nuvashalauncher_fs_remove_tree (state->tmp_dir);
      g_free (state->tmp_dir);
    }

  g_clear_pointer (&state->scope, nuvashalauncher_task_scope_unref);
  g_clear_pointer (&state->service, nuvashalauncher_download_service_unref);
  g_clear_pointer (&state->release, nuvashalauncher_java_release_free);
  g_free (state->target_dir);
  g_free (state);
}

typedef struct {
  char *tmp_dir;
  char *archive_path;
  char *target_dir;
  char *dir_name;
} ExtractJob;

static void
extract_job_free (gpointer data)
{
  ExtractJob *job = data;

  if (job == NULL)
    return;

  if (job->archive_path != NULL)
    {
      nuvashalauncher_fs_unlink (job->archive_path, NULL);
      g_free (job->archive_path);
    }
  if (job->tmp_dir != NULL)
    {
      nuvashalauncher_fs_remove_tree (job->tmp_dir);
      g_free (job->tmp_dir);
    }
  g_free (job->target_dir);
  g_free (job->dir_name);
  g_free (job);
}

static void
extract_worker (GTask *task,
                gpointer source_object G_GNUC_UNUSED,
                gpointer task_data,
                GCancellable *cancellable)
{
  ExtractJob *job = task_data;
  g_autoptr (GError) error = NULL;
  g_autofree char *temp_dir = NULL;
  g_autofree char *final_dir = NULL;
  g_autofree char *temp_java = NULL;
  g_autofree char *final_java = NULL;
  g_autofree char *backup_dir = NULL;

  /* Mojang downloads a complete tree. Both providers share the atomic swap. */
  temp_dir = job->archive_path
    ? nuvashalauncher_fs_make_temporary_directory (job->target_dir, ".temurin-extract-XXXXXX", &error)
    : g_build_filename (job->tmp_dir, "runtime", NULL);
  if (temp_dir == NULL)
    {
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  if (g_cancellable_set_error_if_cancelled (cancellable, &error) ||
      (job->archive_path && !extract_temurin_tar_gz (job->archive_path, temp_dir, cancellable, &error)))
    {
      nuvashalauncher_fs_remove_tree (temp_dir);
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  temp_java = java_download_find_executable_in_dir (temp_dir);
  if (temp_java == NULL)
    {
      nuvashalauncher_fs_remove_tree (temp_dir);
      g_task_return_new_error (task, NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR,
                               NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_ARCHIVE,
                               "downloaded archive did not contain a Java executable");
      return;
    }

  final_dir = g_build_filename (job->target_dir, job->dir_name, NULL);

  {
    GStatBuf final_st;

    if (g_lstat (final_dir, &final_st) == 0)
      {
        backup_dir = g_strdup_printf ("%s.old-%" G_GINT64_FORMAT,
                                      final_dir, g_get_monotonic_time ());
        if (!nuvashalauncher_fs_rename (final_dir, backup_dir, &error))
          {
            nuvashalauncher_fs_remove_tree (temp_dir);
            g_task_return_error (task, g_steal_pointer (&error));
            return;
          }
      }
  }

  if (!nuvashalauncher_fs_rename (temp_dir, final_dir, &error))
    {
      if (backup_dir != NULL)
        nuvashalauncher_fs_rename (backup_dir, final_dir, NULL);
      nuvashalauncher_fs_remove_tree (temp_dir);
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  if (backup_dir != NULL)
    nuvashalauncher_fs_remove_tree (backup_dir);

  final_java = java_download_find_executable_in_dir (final_dir);
  if (final_java == NULL)
    {
      g_task_return_new_error (task, NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR,
                               NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_IO,
                               "installed Java executable could not be found");
      return;
    }

  g_task_return_pointer (task, g_steal_pointer (&final_java), g_free);
}

static void
on_extract_done (GObject *source G_GNUC_UNUSED,
                 GAsyncResult *result,
                 gpointer user_data)
{
  InstallState *state = user_data;
  g_autoptr (GError) error = NULL;
  g_autofree char *java_exe = g_task_propagate_pointer (G_TASK (result), &error);

  if (java_exe != NULL)
    nuvashalauncher_task_scope_return_pointer (state->scope,
                                               g_steal_pointer (&java_exe),
                                               g_free);
  else
    nuvashalauncher_task_scope_return_error (state->scope, g_steal_pointer (&error));

  install_state_free (state);
}

static void
on_archive_progress (goffset bytes_done, goffset total, gpointer user_data)
{
  InstallState *state = user_data;

  if (state->scope == NULL ||
      g_cancellable_is_cancelled (nuvashalauncher_task_scope_get_cancellable (state->scope)))
    return;

  if (state->progress != NULL)
    {
      goffset effective_total = total > 0 ? total : (goffset) state->release->size;
      state->progress (NUVASHALAUNCHER_JAVA_DOWNLOAD_STAGE_DOWNLOADING,
                       bytes_done, effective_total, state->progress_data);
    }
}

static void
on_archive_downloaded (GObject *source G_GNUC_UNUSED,
                       GAsyncResult *result,
                       gpointer user_data)
{
  InstallState *state = user_data;
  g_autoptr (GError) error = NULL;
  ExtractJob *job;
  g_autoptr (GTask) worker_task = NULL;

  if (!nuvashalauncher_download_file_finish (result, &error))
    {
      nuvashalauncher_task_scope_return_error (state->scope, g_steal_pointer (&error));
      install_state_free (state);
      return;
    }

  if (nuvashalauncher_task_scope_return_error_if_cancelled (state->scope))
    {
      install_state_free (state);
      return;
    }

  if (state->progress != NULL)
    state->progress (NUVASHALAUNCHER_JAVA_DOWNLOAD_STAGE_EXTRACTING, 0, 0,
                     state->progress_data);
  install_state_clear_progress (state);

  job = g_new0 (ExtractJob, 1);
  job->tmp_dir = g_steal_pointer (&state->tmp_dir);
  job->archive_path = g_steal_pointer (&state->archive_path);
  job->target_dir = g_strdup (state->target_dir);
  job->dir_name = nuvashalauncher_java_download_install_dir_name (state->release);

  worker_task = g_task_new (NULL,
                            nuvashalauncher_task_scope_get_cancellable (state->scope),
                            on_extract_done, state);
  g_task_set_task_data (worker_task, job, extract_job_free);
  g_task_run_in_thread (worker_task, extract_worker);
}

NuvashaLauncherTaskScope *
nuvashalauncher_java_download_install_async (
  NuvashaLauncherDownloadService *service,
  const NuvashaLauncherJavaRelease *release,
  const char *target_dir,
  NuvashaLauncherJavaDownloadProgressFunc progress,
  gpointer progress_data,
  GDestroyNotify progress_destroy,
  GAsyncReadyCallback callback,
  gpointer user_data)
{
  NuvashaLauncherTaskScope *scope =
    nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
  g_autoptr (GError) error = NULL;
  g_autofree char *resolved_dir = NULL;
  g_autofree char *tmp_dir = NULL;
  g_autofree char *tmp_archive = NULL;
  InstallState *state;
  NuvashaLauncherTaskScope *child;

  if (release == NULL ||
      release->download_url == NULL || *release->download_url == '\0' ||
      !(release->manifest_sha1 ? java_mojang_valid_sha1 (release->manifest_sha1)
                               : java_download_is_valid_sha256_hex (release->sha256)))
    {
      if (progress_destroy != NULL)
        progress_destroy (progress_data);
      nuvashalauncher_task_scope_return_error_deferred (
        scope,
        g_error_new_literal (NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR,
                             NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_FORMAT,
                             "invalid Java release metadata"));
      return scope;
    }

  resolved_dir = (target_dir != NULL && *target_dir != '\0')
                   ? g_strdup (target_dir)
                   : nuvashalauncher_java_default_dir_path ();
  if (resolved_dir == NULL ||
      !nuvashalauncher_fs_make_directory (resolved_dir, 0755, &error))
    {
      if (progress_destroy != NULL)
        progress_destroy (progress_data);
      nuvashalauncher_task_scope_return_error_deferred (
        scope,
        error != NULL
          ? g_steal_pointer (&error)
          : g_error_new_literal (NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR,
                                 NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_IO,
                                 "could not create Java directory"));
      return scope;
    }

  tmp_dir = nuvashalauncher_fs_make_temporary_directory (
    resolved_dir, release->manifest_sha1 ? ".mojang-dl-XXXXXX" : ".temurin-dl-XXXXXX", &error);
  if (tmp_dir == NULL)
    {
      if (progress_destroy != NULL)
        progress_destroy (progress_data);
      nuvashalauncher_task_scope_return_error_deferred (scope, g_steal_pointer (&error));
      return scope;
    }
  if (!release->manifest_sha1)
    tmp_archive = g_build_filename (tmp_dir, "archive", NULL);

  state = g_new0 (InstallState, 1);
  state->scope = nuvashalauncher_task_scope_ref (scope);
  state->service = nuvashalauncher_download_service_ref (service);
  state->release = nuvashalauncher_java_release_copy (release);
  state->target_dir = g_steal_pointer (&resolved_dir);
  state->tmp_dir = g_steal_pointer (&tmp_dir);
  state->archive_path = g_steal_pointer (&tmp_archive);
  state->progress = progress;
  state->progress_data = progress_data;
  state->progress_destroy = progress_destroy;

  if (release->manifest_sha1)
    child = java_mojang_download_async (service, release, state->tmp_dir, on_archive_progress,
                                        on_archive_downloaded, state);
  else
    child = nuvashalauncher_download_file_limited_async (
      service,
      state->release->download_url,
      state->archive_path,
      state->release->sha256,
      G_CHECKSUM_SHA256,
      JAVA_DOWNLOAD_MAX_ARCHIVE_SIZE,
      on_archive_progress,
      on_archive_downloaded,
      state);
  nuvashalauncher_task_scope_release_when_done (
    child, nuvashalauncher_task_scope_get_cancellable (scope));

  return scope;
}

char *
nuvashalauncher_java_download_install_finish (GAsyncResult *result, GError **error)
{
  g_return_val_if_fail (
    nuvashalauncher_task_result_is_valid (result, "nuvashalauncher-task-scope"),
    NULL);

  return g_task_propagate_pointer (G_TASK (result), error);
}
