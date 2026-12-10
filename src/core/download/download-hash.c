/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Asynchronous hashing of an existing local file. Kept separate from the
 * HTTP transfer scheduler because cache validation uses the same operation
 * from several callers without involving a network request. */

#define _POSIX_C_SOURCE 200809L

#include "download-private.h"
#include "util/task-private.h"

#include <errno.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <sys/stat.h>
#include <unistd.h>

#define HASH_CHUNK_SIZE (256 * 1024)

static int
open_regular_nofollow (GFile *file, GCancellable *cancellable, GError **error)
{
  if (g_cancellable_set_error_if_cancelled (cancellable, error))
    return -1;

  g_autofree char *path = g_file_get_path (file);
  if (path == NULL)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                           "cannot hash non-local file");
      return -1;
    }

  int fd = open (path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
  if (fd < 0)
    {
      int saved_errno = errno;
      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (saved_errno),
                   "cannot open \"%s\": %s", path, g_strerror (saved_errno));
      return -1;
    }

  struct stat st;
  if (fstat (fd, &st) != 0 || !S_ISREG (st.st_mode))
    {
      close (fd);
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_REGULAR_FILE,
                   "\"%s\" is not a regular file", path);
      return -1;
    }

  return fd;
}

/* ---------------------------------------------------------- *
 * Hashing a file already on disk
 *
 * GIO has no checksum helper, so the file is read on a worker thread
 * in chunks and fed to a GChecksum. The caller gets the hex digest,
 * or the error of the read; G_IO_ERROR_NOT_FOUND simply means that
 * nothing is cached yet.
 * ---------------------------------------------------------- */

typedef struct
{
  GFile *file;
  GChecksumType type;
  NuvashaLauncherTaskScope *scope;
} HashFile;

static void
hash_file_free (HashFile *hash)
{
  g_clear_object (&hash->file);
  g_clear_pointer (&hash->scope, nuvashalauncher_task_scope_unref);
  g_free (hash);
}

static void
hash_file_thread (GTask *task, gpointer source_object G_GNUC_UNUSED,
                  gpointer task_data, GCancellable *cancellable)
{
  HashFile *hash = task_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GChecksum) checksum = NULL;
  g_autofree guchar *buffer = NULL;

  int fd = open_regular_nofollow (hash->file, cancellable, &error);
  if (fd < 0)
    {
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  checksum = g_checksum_new (hash->type);
  buffer = g_malloc (HASH_CHUNK_SIZE);

  for (;;)
    {
      if (g_cancellable_set_error_if_cancelled (cancellable, &error))
        {
          close (fd);
          g_task_return_error (task, g_steal_pointer (&error));
          return;
        }

      ssize_t read_bytes = read (fd, buffer, HASH_CHUNK_SIZE);
      if (read_bytes < 0)
        {
          if (errno == EINTR)
            continue;
          int saved_errno = errno;
          close (fd);
          g_task_return_new_error (task, G_IO_ERROR, g_io_error_from_errno (saved_errno),
                                   "cannot read file: %s", g_strerror (saved_errno));
          return;
        }

      if (read_bytes == 0)
        break;

      g_checksum_update (checksum, buffer, (gsize) read_bytes);
    }

  close (fd);
  g_task_return_pointer (task, g_strdup (g_checksum_get_string (checksum)),
                         g_free);
}

static void
hash_file_done (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                gpointer user_data)
{
  HashFile *hash = user_data;
  g_autoptr (GError) error = NULL;
  g_autofree char *digest = g_task_propagate_pointer (G_TASK (result), &error);

  if (digest == NULL)
    nuvashalauncher_task_scope_return_error (hash->scope, g_steal_pointer (&error));
  else
    nuvashalauncher_task_scope_return_pointer (hash->scope,
                                               g_steal_pointer (&digest),
                                               g_free);

  hash_file_free (hash);
}

NuvashaLauncherTaskScope *
nuvashalauncher_download_hash_file_async (GFile *file, GChecksumType type,
                              GAsyncReadyCallback callback, gpointer user_data)
{
  g_autoptr (NuvashaLauncherTaskScope) scope =
    nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
  g_autoptr (GTask) worker = NULL;
  HashFile *hash = g_new0 (HashFile, 1);

  hash->file = g_object_ref (file);
  hash->type = type;
  hash->scope = nuvashalauncher_task_scope_ref (scope);

  worker = g_task_new (NULL, nuvashalauncher_task_scope_get_cancellable (scope),
                       hash_file_done, hash);
  g_task_set_task_data (worker, hash, NULL);
  g_task_run_in_thread (worker, hash_file_thread);

  return g_steal_pointer (&scope);
}

char *
nuvashalauncher_download_hash_file_finish (GAsyncResult *result, GError **error)
{
  g_return_val_if_fail (nuvashalauncher_task_result_is_valid (result, "nuvashalauncher-task-scope"), NULL);

  return g_task_propagate_pointer (G_TASK (result), error);
}

typedef struct
{
  GFile *file;
  char *expected1;
  GChecksumType type1;
  char *expected2;
  GChecksumType type2;
  NuvashaLauncherTaskScope *scope;
} VerifyHashes;

static void
verify_hashes_free (VerifyHashes *verify)
{
  g_clear_object (&verify->file);
  g_free (verify->expected1);
  g_free (verify->expected2);
  g_clear_pointer (&verify->scope, nuvashalauncher_task_scope_unref);
  g_free (verify);
}

static void
verify_hashes_thread (GTask *task, gpointer source_object G_GNUC_UNUSED,
                      gpointer task_data, GCancellable *cancellable)
{
  VerifyHashes *verify = task_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GChecksum) checksum1 = NULL;
  g_autoptr (GChecksum) checksum2 = NULL;
  g_autofree guchar *buffer = NULL;

  int fd = open_regular_nofollow (verify->file, cancellable, &error);
  if (fd < 0)
    {
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  checksum1 = g_checksum_new (verify->type1);
  if (verify->expected2 != NULL)
    checksum2 = g_checksum_new (verify->type2);
  buffer = g_malloc (HASH_CHUNK_SIZE);

  for (;;)
    {
      if (g_cancellable_set_error_if_cancelled (cancellable, &error))
        {
          close (fd);
          g_task_return_error (task, g_steal_pointer (&error));
          return;
        }

      ssize_t read_bytes = read (fd, buffer, HASH_CHUNK_SIZE);
      if (read_bytes < 0)
        {
          if (errno == EINTR)
            continue;
          int saved_errno = errno;
          close (fd);
          g_task_return_new_error (task, G_IO_ERROR, g_io_error_from_errno (saved_errno),
                                   "cannot read file: %s", g_strerror (saved_errno));
          return;
        }

      if (read_bytes == 0)
        break;

      g_checksum_update (checksum1, buffer, (gsize) read_bytes);
      if (checksum2 != NULL)
        g_checksum_update (checksum2, buffer, (gsize) read_bytes);
    }

  close (fd);

  gboolean matched =
    verify->expected1 != NULL &&
    g_ascii_strcasecmp (g_checksum_get_string (checksum1), verify->expected1) == 0 &&
    (verify->expected2 == NULL ||
     g_ascii_strcasecmp (g_checksum_get_string (checksum2), verify->expected2) == 0);

  g_task_return_boolean (task, matched);
}

static void
verify_hashes_done (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                    gpointer user_data)
{
  VerifyHashes *verify = user_data;
  g_autoptr (GError) error = NULL;
  gboolean matched = g_task_propagate_boolean (G_TASK (result), &error);

  if (error != NULL)
    nuvashalauncher_task_scope_return_error (verify->scope, g_steal_pointer (&error));
  else
    nuvashalauncher_task_scope_return_boolean (verify->scope, matched);

  verify_hashes_free (verify);
}

NuvashaLauncherTaskScope *
nuvashalauncher_download_verify_file_hashes_async (GFile *file,
                                                   const char *expected_hash,
                                                   GChecksumType type,
                                                   const char *expected_hash2,
                                                   GChecksumType type2,
                                                   GAsyncReadyCallback callback,
                                                   gpointer user_data)
{
  g_autoptr (NuvashaLauncherTaskScope) scope =
    nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
  g_autoptr (GTask) worker = NULL;
  VerifyHashes *verify = g_new0 (VerifyHashes, 1);

  verify->file = g_object_ref (file);
  verify->expected1 = g_strdup (expected_hash);
  verify->type1 = type;
  verify->expected2 = g_strdup (expected_hash2);
  verify->type2 = type2;
  verify->scope = nuvashalauncher_task_scope_ref (scope);

  worker = g_task_new (NULL, nuvashalauncher_task_scope_get_cancellable (scope),
                       verify_hashes_done, verify);
  g_task_set_task_data (worker, verify, NULL);
  g_task_run_in_thread (worker, verify_hashes_thread);

  return g_steal_pointer (&scope);
}

gboolean
nuvashalauncher_download_verify_file_hashes_finish (GAsyncResult *result,
                                                    GError **error)
{
  g_return_val_if_fail (nuvashalauncher_task_result_is_valid (result, "nuvashalauncher-task-scope"), FALSE);

  return g_task_propagate_boolean (G_TASK (result), error);
}
