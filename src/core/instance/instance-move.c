/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#define _GNU_SOURCE
#include "instance-manager-private.h"
#include "util/fs.h"
#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <unistd.h>

/* A cross-device move is committed between verification and cleanup.
 * Only remove the exact entries verified before the registry was changed.
 * In particular, do not enumerate the source again to decide what to delete. */
typedef struct
{
  GStatBuf identity;
  char path[];
} MoveEntry;

static gboolean
files_equal (const char *source, const char *copy, GCancellable *cancel, GError **error)
{
  g_autofd int a = open (source, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
  g_autofd int b = open (copy, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
  guint8 left[32768], right[32768];

  if (a < 0 || b < 0)
    return FALSE;
  while (!g_cancellable_set_error_if_cancelled (cancel, error))
    {
      ssize_t n = read (a, left, sizeof left);
      if (n < 0 || read (b, right, sizeof right) != n)
        return FALSE;
      if (n == 0)
        return TRUE;
      if (memcmp (left, right, n) != 0)
        return FALSE;
    }
  return FALSE;
}

static gboolean
verify_entry (const char *source, const char *copy, GPtrArray *entries,
              guint depth, GCancellable *cancel, GError **error)
{
  GStatBuf st, dst;
  if (depth > 128 || g_lstat (source, &st) != 0 || g_lstat (copy, &dst) != 0 ||
      (st.st_mode & S_IFMT) != (dst.st_mode & S_IFMT))
    return FALSE;

  if (S_ISDIR (st.st_mode))
    {
      g_autoptr (GDir) dir = g_dir_open (source, 0, error);
      if (dir == NULL)
        return FALSE;
      const char *name;
      while ((name = g_dir_read_name (dir)) != NULL)
        {
          g_autofree char *from = g_build_filename (source, name, NULL);
          g_autofree char *to = g_build_filename (copy, name, NULL);
          if (!verify_entry (from, to, entries, depth + 1, cancel, error))
            return FALSE;
        }
    }
  else if (S_ISLNK (st.st_mode))
    {
      g_autofree char *from = g_file_read_link (source, error);
      if (from == NULL)
        return FALSE;
      g_autofree char *to = g_file_read_link (copy, error);
      if (g_strcmp0 (from, to) != 0)
        return FALSE;
    }
  else if (!S_ISREG (st.st_mode) || !files_equal (source, copy, cancel, error))
    return FALSE;

  gsize length = strlen (source) + 1;
  MoveEntry *entry = g_malloc (sizeof *entry + length);
  entry->identity = st;
  memcpy (entry->path, source, length);
  g_ptr_array_add (entries, entry);
  return TRUE;
}

GPtrArray *
instance_verify_move (const char *from, const char *to, GCancellable *cancel, GError **error)
{
  g_autoptr (GPtrArray) entries = g_ptr_array_new_with_free_func (g_free);
  if (verify_entry (from, to, entries, 0, cancel, error))
    return g_steal_pointer (&entries);
  if (error != NULL && *error == NULL)
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "Cannot verify the copy of “%s”", from);
  return NULL;
}

static gboolean
remove_verified_entry (MoveEntry *entry, GError **error)
{
  g_autofree char *parent = g_path_get_dirname (entry->path);
  g_autofree char *name = g_path_get_basename (entry->path);
  g_autofd int fd = nuvashalauncher_fs_open_directory_nofollow (parent, error);
  if (fd < 0)
    return FALSE;
  const GStatBuf *old = &entry->identity;
  gboolean directory = S_ISDIR (old->st_mode);
  for (guint attempt = 0; ; attempt++)
    {
      GStatBuf now;
      if (fstatat (fd, name, &now, AT_SYMLINK_NOFOLLOW) != 0)
        {
          if (errno == ENOENT)
            return TRUE;
          break;
        }
      if (old->st_dev != now.st_dev || old->st_ino != now.st_ino ||
          (!directory && (old->st_size != now.st_size ||
                          old->st_mtim.tv_sec != now.st_mtim.tv_sec ||
                          old->st_mtim.tv_nsec != now.st_mtim.tv_nsec ||
                          old->st_ctim.tv_sec != now.st_ctim.tv_sec ||
                          old->st_ctim.tv_nsec != now.st_ctim.tv_nsec)))
        {
          g_set_error (error, G_IO_ERROR, G_IO_ERROR_BUSY, "“%s” changed during the move", entry->path);
          return FALSE;
        }
      if (unlinkat (fd, name, directory ? AT_REMOVEDIR : 0) == 0 || errno == ENOENT)
        return TRUE;
      if (attempt == 2 || (errno != EINTR && errno != EBUSY && errno != EAGAIN))
        break;
      g_usleep (50000 * (attempt + 1));
    }
  g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errno),
               "Cannot remove “%s”: %s", entry->path, g_strerror (errno));
  return FALSE;
}

gboolean
instance_finish_move (GPtrArray *entries, GError **error)
{
  for (guint i = 0; i < entries->len; i++)
    if (!remove_verified_entry (g_ptr_array_index (entries, i), error))
      return FALSE;
  return TRUE;
}
