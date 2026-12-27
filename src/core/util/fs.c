/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#define _GNU_SOURCE

#include "fs.h"
#include "task.h"

#include <errno.h>
#include <dirent.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <linux/fs.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/syscall.h>
#if defined(SYS_openat2)
#include <linux/openat2.h>
#define HAVE_LINUX_OPENAT2 1
#endif
#endif

int
nuvashalauncher_str_ptr_compare (gconstpointer a, gconstpointer b)
{
  const char *const *sa = a;
  const char *const *sb = b;
  return g_strcmp0 (*sa, *sb);
}

gboolean
nuvashalauncher_fs_write_all_fd (int fd, const void *data, gsize length,
                                 const char *path, GError **error)
{
  const guint8 *bytes = data;
  gsize written = 0;

  while (written < length)
    {
      ssize_t n = write (fd, bytes + written, length - written);
      if (n < 0)
        {
          if (errno == EINTR)
            continue;
          int saved_errno = errno;
          if (path != NULL)
            g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (saved_errno),
                         "cannot write \"%s\": %s", path, g_strerror (saved_errno));
          else
            g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (saved_errno),
                         "write failed: %s", g_strerror (saved_errno));
          return FALSE;
        }
      written += (gsize) n;
    }

  return TRUE;
}

gboolean
nuvashalauncher_fs_archive_path_is_safe (const char *path)
{
  const char *p = path;

  if (path == NULL || *path == '\0' || path[0] == '/' || strchr (path, '\\') != NULL)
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

gboolean
nuvashalauncher_fs_relative_path_is_safe (const char *path)
{
  g_auto (GStrv) parts = NULL;

  if (path == NULL || *path == '\0')
    return FALSE;

  if (path[0] == '/' || path[0] == '~')
    return FALSE;

  for (const char *c = path; *c != '\0'; c++)
    if ((guchar) *c < 0x20 || (guchar) *c == 0x7f)
      return FALSE;

  if (strchr (path, '\\') != NULL)
    return FALSE;

  if (g_path_is_absolute (path))
    return FALSE;

  if (g_ascii_isalpha (path[0]) && path[1] == ':')
    return FALSE;

  parts = g_strsplit (path, "/", -1);
  for (gsize i = 0; parts[i] != NULL; i++)
    {
      if (parts[i][0] == '\0' ||
          g_strcmp0 (parts[i], ".") == 0 ||
          g_strcmp0 (parts[i], "..") == 0)
        return FALSE;
    }

  return TRUE;
}

gboolean
nuvashalauncher_fs_replace_contents (const char *path, const void *contents,
                         gssize length, int mode, GError **error)
{
  g_autofree char *directory = NULL;
  g_autofree char *base_name = NULL;
  g_autofree char *tmp_name = NULL;
  g_autofree char *tmp_path = NULL;
  gsize byte_len = 0;
  int parent_fd = -1;
  int fd = -1;

  if (path == NULL || (contents == NULL && length != 0))
    {
      errno = EINVAL;
      g_set_error (error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                   "cannot replace \"%s\": invalid arguments",
                   path != NULL ? path : "");
      return FALSE;
    }

  byte_len = length < 0 ? strlen ((const char *) contents) : (gsize) length;
  directory = g_path_get_dirname (path);
  base_name = g_path_get_basename (path);
  fd = nuvashalauncher_fs_open_temporary_file_nofollow (
    directory, &tmp_name, &tmp_path, &parent_fd, error);
  if (fd < 0)
    return FALSE;

  if (byte_len > 0 && !nuvashalauncher_fs_write_all_fd (fd, contents, byte_len, path, error))
    {
      close (fd);
      nuvashalauncher_fs_unlink_at (parent_fd, tmp_name, NULL);
      close (parent_fd);
      return FALSE;
    }

  /* Apply the target mode on the open descriptor before renaming so the
   * final path never exists atomically with overly broad permissions. */
  if (fchmod (fd, (mode_t) mode) != 0)
    {
      int saved_errno = errno;
      close (fd);
      nuvashalauncher_fs_unlink_at (parent_fd, tmp_name, NULL);
      close (parent_fd);
      g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (saved_errno),
                   "cannot set permissions on \"%s\": %s", path,
                   g_strerror (saved_errno));
      return FALSE;
    }

  while (fsync (fd) != 0)
    {
      if (errno == EINTR)
        continue;
      if (errno == EINVAL || errno == ENOTSUP || errno == EROFS)
        break;
      {
        int saved_errno = errno;
        close (fd);
        nuvashalauncher_fs_unlink_at (parent_fd, tmp_name, NULL);
        close (parent_fd);
        g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (saved_errno),
                     "cannot flush \"%s\": %s", path, g_strerror (saved_errno));
        return FALSE;
      }
    }

  if (close (fd) != 0)
    {
      int saved_errno = errno;
      nuvashalauncher_fs_unlink_at (parent_fd, tmp_name, NULL);
      close (parent_fd);
      g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (saved_errno),
                   "cannot close \"%s\": %s", path, g_strerror (saved_errno));
      return FALSE;
    }

  if (!nuvashalauncher_fs_rename_at (parent_fd, tmp_name, base_name, error))
    {
      nuvashalauncher_fs_unlink_at (parent_fd, tmp_name, NULL);
      close (parent_fd);
      return FALSE;
    }

  (void) fsync (parent_fd);
  close (parent_fd);
  return TRUE;
}

gboolean
nuvashalauncher_fs_make_directory (const char *path, int mode, GError **error)
{
  if (g_mkdir_with_parents (path, mode) != 0)
    {
      int saved_errno = errno;
      g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (saved_errno),
                   "cannot create \"%s\": %s", path, g_strerror (saved_errno));
      return FALSE;
    }

  return TRUE;
}

gboolean
nuvashalauncher_fs_get_contents_within (const char *path, goffset maximum,
                            char **contents, gsize *length, GError **error)
{
  return nuvashalauncher_fs_get_contents_within_full (
    path, maximum, contents, length, NULL, NULL, error);
}

gboolean
nuvashalauncher_fs_get_contents_within_full (const char *path, goffset maximum,
                                             char **contents, gsize *length,
                                             gint64 *mtime, GCancellable *cancellable,
                                             GError **error)
{
  struct stat info;
  int fd = -1;
  gsize used = 0;
  gsize capacity = 0;
  char *data = NULL;

  g_return_val_if_fail (contents != NULL, FALSE);
  *contents = NULL;
  if (length != NULL)
    *length = 0;

  if (mtime != NULL)
    *mtime = 0;
  if (g_cancellable_set_error_if_cancelled (cancellable, error))
    return FALSE;

  if (path == NULL || maximum < 0)
    {
      errno = EINVAL;
      g_set_error (error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                   "cannot securely read \"%s\"", path != NULL ? path : "");
      return FALSE;
    }

  fd = open (path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
  if (fd < 0 || fstat (fd, &info) != 0)
    {
      int saved_errno = errno;
      if (fd >= 0)
        close (fd);
      g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (saved_errno),
                   "cannot securely read \"%s\": %s", path,
                   g_strerror (saved_errno));
      return FALSE;
    }

  if (!S_ISREG (info.st_mode))
    {
      close (fd);
      g_set_error (error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                   "cannot securely read \"%s\"", path);
      return FALSE;
    }

  if (info.st_size < 0 || info.st_size > maximum)
    {
      close (fd);
      g_set_error (error, G_FILE_ERROR, G_FILE_ERROR_FAILED,
                   "file \"%s\" exceeds the permitted size", path);
      return FALSE;
    }

  capacity = (gsize) info.st_size + 1;
  if (cancellable != NULL)
    capacity = MIN (capacity, 64 * 1024);
  data = g_malloc (capacity);
  while (used <= (gsize) maximum)
    {
      if (used >= capacity)
        {
          gsize next_capacity = MIN ((gsize) maximum + 1, MAX (capacity * 2, 4096));
          if (next_capacity <= used)
            next_capacity = (gsize) maximum + 1;
          capacity = next_capacity;
          data = g_realloc (data, capacity);
        }

      if (g_cancellable_set_error_if_cancelled (cancellable, error))
        {
          close (fd);
          g_free (data);
          return FALSE;
        }
      gsize chunk = capacity - used;
      if (cancellable != NULL)
        chunk = MIN (chunk, 16 * 1024);
      ssize_t got = read (fd, data + used, chunk);
      if (got == 0)
        break;
      if (got < 0 && errno == EINTR)
        continue;
      if (got < 0)
        {
          int saved_errno = errno;
          g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (saved_errno),
                       "cannot read \"%s\": %s", path, g_strerror (saved_errno));
          close (fd);
          g_free (data);
          return FALSE;
        }
      used += (gsize) got;
      if (used > (gsize) maximum)
        {
          g_set_error (error, G_FILE_ERROR, G_FILE_ERROR_FAILED,
                       "file \"%s\" exceeds the permitted size", path);
          close (fd);
          g_free (data);
          return FALSE;
        }
    }
  close (fd);
  if (used >= capacity)
    data = g_realloc (data, used + 1);
  data[used] = '\0';
  *contents = data;
  if (mtime != NULL)
    *mtime = info.st_mtime;
  if (length != NULL)
    *length = used;
  return TRUE;
}

gboolean
nuvashalauncher_fs_unlink (const char *path, GError **error)
{
  if (g_unlink (path) != 0 && errno != ENOENT)
    {
      int saved_errno = errno;
      g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (saved_errno),
                   "cannot remove \"%s\": %s", path, g_strerror (saved_errno));
      return FALSE;
    }
  return TRUE;
}

gboolean
nuvashalauncher_fs_rename (const char *source, const char *destination, GError **error)
{
  if (g_rename (source, destination) != 0)
    {
      int saved_errno = errno;
      g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (saved_errno),
                   "cannot rename \"%s\" to \"%s\": %s", source,
                   destination, g_strerror (saved_errno));
      return FALSE;
    }
  return TRUE;
}

gboolean
nuvashalauncher_fs_rename_new (const char *source, const char *destination, GError **error)
{
  if (renameat2 (AT_FDCWD, source, AT_FDCWD, destination, RENAME_NOREPLACE) == 0)
    return TRUE;

  int saved_errno = errno;
  g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (saved_errno),
               "cannot rename \"%s\" to \"%s\": %s",
               source, destination, g_strerror (saved_errno));
  return FALSE;
}

int
nuvashalauncher_fs_open_temporary_file (const char *directory, const char *prefix,
                            char **path, GError **error)
{
  g_autofree char *template =
    g_build_filename (directory, prefix != NULL ? prefix : ".nuvashalauncher-XXXXXX",
                      NULL);
  int fd = g_mkstemp_full (template, O_RDWR | O_CLOEXEC, 0600);

  if (fd < 0)
    {
      int saved_errno = errno;
      g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (saved_errno),
                   "cannot create temporary file in \"%s\": %s", directory,
                   g_strerror (saved_errno));
      return -1;
    }

  if (path != NULL)
    *path = g_steal_pointer (&template);
  return fd;
}

char *
nuvashalauncher_fs_make_temporary_directory (const char *parent, const char *prefix,
                                 GError **error)
{
  g_autofree char *template =
    g_build_filename (parent, prefix != NULL ? prefix : ".nuvashalauncher-XXXXXX", NULL);
  char *result = g_mkdtemp (template);

  if (result == NULL)
    {
      int saved_errno = errno;
      g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (saved_errno),
                   "cannot create temporary directory in \"%s\": %s",
                   parent, g_strerror (saved_errno));
      return NULL;
    }
  if (g_chmod (result, 0700) != 0)
    {
      int saved_errno = errno;
      g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (saved_errno),
                   "cannot secure temporary directory \"%s\": %s", result,
                   g_strerror (saved_errno));
      g_rmdir (result);
      return NULL;
    }
  return g_steal_pointer (&template);
}

gboolean
nuvashalauncher_fs_move_file (GFile *source, GFile *destination, GFileCopyFlags flags,
                  GCancellable *cancellable, GError **error)
{
  return g_file_move (source, destination, flags, cancellable, NULL, NULL,
                      error);
}

gboolean
nuvashalauncher_fs_copy_file (GFile *source, GFile *destination, GFileCopyFlags flags,
                  GCancellable *cancellable, GError **error)
{
  return g_file_copy (source, destination, flags, cancellable, NULL, NULL,
                      error);
}

gboolean
nuvashalauncher_fs_try_clone_fd (int src_fd, int dst_fd)
{
  if (src_fd < 0 || dst_fd < 0)
    return FALSE;

  return ioctl (dst_fd, FICLONE, src_fd) == 0;
}

static GMutex no_reflink_mutex;
static dev_t no_reflink_devs[16];
static guint no_reflink_count;

static gboolean
dev_has_no_reflink (dev_t dev)
{
  gboolean found = FALSE;

  g_mutex_lock (&no_reflink_mutex);
  for (guint i = 0; i < no_reflink_count; i++)
    {
      if (no_reflink_devs[i] == dev)
        {
          found = TRUE;
          break;
        }
    }
  g_mutex_unlock (&no_reflink_mutex);
  return found;
}

static void
record_no_reflink_dev (dev_t dev)
{
  g_mutex_lock (&no_reflink_mutex);
  for (guint i = 0; i < no_reflink_count; i++)
    {
      if (no_reflink_devs[i] == dev)
        {
          g_mutex_unlock (&no_reflink_mutex);
          return;
        }
    }
  if (no_reflink_count < G_N_ELEMENTS (no_reflink_devs))
    no_reflink_devs[no_reflink_count++] = dev;
  g_mutex_unlock (&no_reflink_mutex);
}

gboolean
nuvashalauncher_fs_try_clone_path (const char *source_path,
                                   const char *target_path,
                                   gboolean    exclusive)
{
  int src_fd = -1;
  int dst_fd = -1;
  g_autofree char *parent = NULL;
  g_autofree char *tmp_path = NULL;
  gboolean cloned = FALSE;

  struct stat st;
  struct stat dst_st;
  mode_t dst_mode = 0644;

  if (source_path == NULL || target_path == NULL)
    return FALSE;

  src_fd = open (source_path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
  if (src_fd < 0)
    return FALSE;

  if (fstat (src_fd, &st) != 0 || !S_ISREG (st.st_mode))
    {
      close (src_fd);
      return FALSE;
    }

  parent = g_path_get_dirname (target_path);
  if (stat (parent, &dst_st) != 0 || st.st_dev != dst_st.st_dev ||
      dev_has_no_reflink (st.st_dev))
    {
      close (src_fd);
      return FALSE;
    }

  if ((st.st_mode & 0777) != 0)
    dst_mode = st.st_mode & 0777;

  if (exclusive)
    {
      dst_fd = open (target_path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, dst_mode);
      if (dst_fd < 0)
        {
          close (src_fd);
          return FALSE;
        }
    }
  else
    {
      tmp_path = g_build_filename (parent, ".nuvasha-clone-XXXXXX", NULL);
      dst_fd = g_mkstemp_full (tmp_path, O_WRONLY | O_CLOEXEC, (int) dst_mode);
      if (dst_fd < 0)
        {
          close (src_fd);
          return FALSE;
        }
    }

  errno = 0;
  cloned = nuvashalauncher_fs_try_clone_fd (src_fd, dst_fd);
  if (!cloned && (errno == EOPNOTSUPP || errno == ENOTTY || errno == EINVAL))
    record_no_reflink_dev (st.st_dev);
  if (close (dst_fd) != 0)
    cloned = FALSE;
  close (src_fd);

  if (tmp_path != NULL)
    {
      if (cloned && rename (tmp_path, target_path) != 0)
        cloned = FALSE;
      if (!cloned)
        g_unlink (tmp_path);
    }
  else if (!cloned)
    {
      g_unlink (target_path);
    }

  return cloned;
}

char *
nuvashalauncher_fs_safe_name (const char *id)
{
  GString *out;

  if (id == NULL || *id == '\0' ||
      g_str_equal (id, ".") || g_str_equal (id, ".."))
    return NULL;

  out = g_string_sized_new (strlen (id));
  for (const char *p = id; *p != '\0'; p++)
    {
      gboolean safe = g_ascii_isalnum (*p) ||
                      *p == '.' || *p == '_' || *p == '-';
      g_string_append_c (out, safe ? *p : '_');
    }

  return g_string_free (out, FALSE);
}

gboolean
nuvashalauncher_fs_file_matches_sha1 (const char *path,
                                      const char *expected_sha1)
{
  int fd;
  struct stat st;
  g_autoptr (GChecksum) checksum = NULL;
  guint8 buf[65536];

  if (path == NULL || expected_sha1 == NULL || *expected_sha1 == '\0')
    return FALSE;

  fd = open (path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
  if (fd < 0)
    return FALSE;

  if (fstat (fd, &st) != 0 || !S_ISREG (st.st_mode))
    {
      close (fd);
      return FALSE;
    }

  checksum = g_checksum_new (G_CHECKSUM_SHA1);
  for (;;)
    {
      ssize_t n = read (fd, buf, sizeof buf);
      if (n > 0)
        g_checksum_update (checksum, buf, (gssize) n);
      else if (n == 0)
        break;
      else if (errno != EINTR)
        {
          close (fd);
          return FALSE;
        }
    }

  close (fd);
  return g_ascii_strcasecmp (g_checksum_get_string (checksum), expected_sha1) == 0;
}

void
nuvashalauncher_fs_replace_contents_async (GFile *file, const char *contents, gsize length,
                               const char *etag, gboolean make_backup,
                               GFileCreateFlags flags, GCancellable *cancellable,
                               GAsyncReadyCallback callback, gpointer user_data)
{
  g_file_replace_contents_async (file, contents, length, etag, make_backup,
                                 flags, cancellable, callback, user_data);
}

gboolean
nuvashalauncher_fs_replace_contents_finish (GFile *file, GAsyncResult *result,
                                char **new_etag, GError **error)
{
  return g_file_replace_contents_finish (file, result, new_etag, error);
}

void
nuvashalauncher_fs_copy_async (GFile *source, GFile *destination, GFileCopyFlags flags,
                   int io_priority, GCancellable *cancellable,
                   GFileProgressCallback progress_callback,
                   gpointer progress_data, GAsyncReadyCallback callback,
                   gpointer user_data)
{
  g_file_copy_async (source, destination, flags, io_priority, cancellable,
                     progress_callback, progress_data, callback, user_data);
}

gboolean
nuvashalauncher_fs_copy_finish (GFile *file, GAsyncResult *result, GError **error)
{
  return g_file_copy_finish (file, result, error);
}

void
nuvashalauncher_fs_delete_async (GFile *file, int io_priority, GCancellable *cancellable,
                     GAsyncReadyCallback callback, gpointer user_data)
{
  g_file_delete_async (file, io_priority, cancellable, callback, user_data);
}

gboolean
nuvashalauncher_fs_delete_finish (GFile *file, GAsyncResult *result, GError **error)
{
  return g_file_delete_finish (file, result, error);
}

#ifdef HAVE_LINUX_OPENAT2
static atomic_bool openat2_unsupported = false;
#endif

static gboolean
absolute_path_has_dot_component (const char *path)
{
  const char *cursor = path + 1;

  while (*cursor != '\0')
    {
      while (*cursor == G_DIR_SEPARATOR)
        cursor++;
      if (*cursor == '\0')
        break;
      const char *end = strchr (cursor, G_DIR_SEPARATOR);
      gsize len = end != NULL ? (gsize) (end - cursor) : strlen (cursor);
      if ((len == 1 && cursor[0] == '.') ||
          (len == 2 && cursor[0] == '.' && cursor[1] == '.'))
        return TRUE;
      cursor += len;
    }
  return FALSE;
}

static gboolean
relative_path_is_valid (const char *relative)
{
  const char *cursor = relative;

  if (relative == NULL || relative[0] == '\0')
    return FALSE;

  while (TRUE)
    {
      const char *slash = strchr (cursor, '/');
      gsize len = slash != NULL ? (gsize) (slash - cursor) : strlen (cursor);
      if (len == 0 ||
          (len == 1 && cursor[0] == '.') ||
          (len == 2 && cursor[0] == '.' && cursor[1] == '.'))
        return FALSE;
      if (slash == NULL)
        break;
      cursor = slash + 1;
    }
  return TRUE;
}

static int
openat2_try (int dirfd, const char *path, int flags, int mode,
             gboolean beneath, int *out_errno)
{
#ifdef HAVE_LINUX_OPENAT2
  if (atomic_load_explicit (&openat2_unsupported, memory_order_relaxed))
    {
      *out_errno = ENOSYS;
      errno = ENOSYS;
      return -1;
    }

  gboolean needs_mode = (flags & O_CREAT) != 0;
#ifdef O_TMPFILE
  if ((flags & O_TMPFILE) == O_TMPFILE)
    needs_mode = TRUE;
#endif

  struct open_how how = {
    .flags = (guint64) (unsigned int) flags,
    .mode = needs_mode ? (guint64) (unsigned int) (mode & 07777) : 0,
    .resolve = RESOLVE_NO_SYMLINKS | (beneath ? RESOLVE_BENEATH : 0),
  };

  int fd = (int) syscall (SYS_openat2, dirfd, path, &how, sizeof (how));
  if (fd >= 0)
    return fd;

  int err = errno;
  if (err == ENOSYS)
    atomic_store_explicit (&openat2_unsupported, true, memory_order_relaxed);
  *out_errno = err;
  errno = err;
  return -1;
#else
  (void) dirfd;
  (void) path;
  (void) flags;
  (void) mode;
  (void) beneath;
  *out_errno = ENOSYS;
  errno = ENOSYS;
  return -1;
#endif
}

gboolean
nuvashalauncher_fs_directory_is_real (const char *path)
{
  g_auto (GStrv) parts = NULL;
  int current = -1;

  if (path == NULL || !g_path_is_absolute (path) ||
      absolute_path_has_dot_component (path))
    {
      errno = EINVAL;
      return FALSE;
    }

  {
    int err = 0;
    int fd = openat2_try (AT_FDCWD, path,
                          O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW,
                          0, FALSE, &err);
    if (fd >= 0)
      {
        close (fd);
        return TRUE;
      }
    if (err == ENOENT)
      return TRUE;
    if (err != ENOSYS && err != EPERM)
      {
        errno = err;
        return FALSE;
      }
  }

  parts = g_strsplit (path + 1, G_DIR_SEPARATOR_S, -1);
  current = open (G_DIR_SEPARATOR_S,
                  O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
  if (current < 0)
    return FALSE;

  for (guint i = 0; parts[i] != NULL; i++)
    {
      if (parts[i][0] == '\0')
        continue;
      if (g_str_equal (parts[i], ".") || g_str_equal (parts[i], ".."))
        {
          close (current);
          errno = EINVAL;
          return FALSE;
        }

      int next = openat (current, parts[i],
                         O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
      if (next < 0)
        {
          if (errno == ENOENT)
            {
              for (guint j = i + 1; parts[j] != NULL; j++)
                {
                  if (parts[j][0] == '\0')
                    continue;
                  if (g_str_equal (parts[j], ".") || g_str_equal (parts[j], ".."))
                    {
                      close (current);
                      errno = EINVAL;
                      return FALSE;
                    }
                }
              close (current);
              return TRUE;
            }
          close (current);
          return FALSE;
        }
      close (current);
      current = next;
    }

  close (current);
  return TRUE;
}

int
nuvashalauncher_fs_open_directory_nofollow (const char *path, GError **error)
{
  g_auto (GStrv) parts = NULL;
  int current = -1;

  if (path == NULL || !g_path_is_absolute (path) ||
      absolute_path_has_dot_component (path))
    {
      errno = EINVAL;
      goto failed;
    }

  {
    int err = 0;
    int fd = openat2_try (AT_FDCWD, path,
                          O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW,
                          0, FALSE, &err);
    if (fd >= 0)
      return fd;
    if (err != ENOSYS && err != EPERM)
      {
        errno = err;
        goto failed;
      }
  }

  parts = g_strsplit (path + 1, G_DIR_SEPARATOR_S, -1);
  current = open (G_DIR_SEPARATOR_S,
                  O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
  if (current < 0)
    goto failed;
  for (guint i = 0; parts[i] != NULL; i++)
    {
      if (parts[i][0] == '\0')
        continue;
      if (g_str_equal (parts[i], ".") || g_str_equal (parts[i], ".."))
        {
          errno = EINVAL;
          goto failed;
        }
      int next = openat (current, parts[i],
                         O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
      if (next < 0)
        goto failed;
      close (current);
      current = next;
    }
  return current;

failed:
  {
    int saved_errno = errno;
    if (current >= 0)
      close (current);
    errno = saved_errno;
    if (error != NULL)
      g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (saved_errno),
                   "cannot securely open directory \"%s\": %s",
                   path != NULL ? path : "",
                   g_strerror (saved_errno));
  }
  return -1;
}

int
nuvashalauncher_fs_open_temporary_file_nofollow (const char *directory, char **name,
                                     char **path, int *parent_fd,
                                     GError **error)
{
  int directory_fd = nuvashalauncher_fs_open_directory_nofollow (directory, error);

  if (directory_fd < 0)
    return -1;

  for (guint attempt = 0; attempt < 100; attempt++)
    {
      g_autofree char *candidate = g_strdup_printf (".nuvashalauncher-%08x%08x",
                                                    g_random_int (),
                                                    g_random_int ());
      int fd = openat (directory_fd, candidate,
                       O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
      if (fd >= 0)
        {
          if (name != NULL)
            *name = g_strdup (candidate);
          if (path != NULL)
            *path = g_build_filename (directory, candidate, NULL);
          if (parent_fd != NULL)
            *parent_fd = directory_fd;
          else
            close (directory_fd);
          return fd;
        }
      if (errno != EEXIST)
        break;
    }

  {
    int saved_errno = errno;
    g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (saved_errno),
                 "cannot create a temporary file in \"%s\": %s", directory,
                 g_strerror (saved_errno));
    close (directory_fd);
    return -1;
  }
}

gboolean
nuvashalauncher_fs_unlink_at (int directory_fd, const char *name, GError **error)
{
  g_return_val_if_fail (name != NULL, FALSE);

  if (unlinkat (directory_fd, name, 0) != 0 && errno != ENOENT)
    {
      int saved_errno = errno;
      g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (saved_errno),
                   "cannot remove \"%s\": %s", name, g_strerror (saved_errno));
      return FALSE;
    }
  return TRUE;
}

gboolean
nuvashalauncher_fs_rename_at (int directory_fd, const char *source, const char *destination,
                  GError **error)
{
  if (renameat (directory_fd, source, directory_fd, destination) != 0)
    {
      int saved_errno = errno;
      g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (saved_errno),
                   "cannot rename \"%s\" to \"%s\": %s", source,
                   destination, g_strerror (saved_errno));
      return FALSE;
    }
  return TRUE;
}

gboolean
nuvashalauncher_fs_make_directory_tree_nofollow (const char *directory, const char *relative,
                                     int mode, GError **error)
{
  g_auto (GStrv) parts = NULL;
  int current = -1;

  if (!relative_path_is_valid (relative))
    {
      errno = EINVAL;
      goto failed;
    }

  current = nuvashalauncher_fs_open_directory_nofollow (directory, error);
  if (current < 0)
    return FALSE;

  {
    int err = 0;
    int fd = openat2_try (current, relative,
                          O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW,
                          0, TRUE, &err);
    if (fd >= 0)
      {
        close (fd);
        close (current);
        return TRUE;
      }
    if (err != ENOSYS && err != EPERM && err != ENOENT)
      {
        errno = err;
        goto failed;
      }
  }

  parts = g_strsplit (relative, "/", -1);
  if (parts[0] == NULL)
    {
      errno = EINVAL;
      goto failed;
    }

  for (guint i = 0; parts[i] != NULL; i++)
    {
      int next;
      if (mkdirat (current, parts[i], mode) != 0 && errno != EEXIST)
        goto failed;
      next = openat (current, parts[i],
                     O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
      if (next < 0)
        goto failed;
      close (current);
      current = next;
    }
  close (current);
  return TRUE;

failed:
  {
    int saved_errno = errno;
    if (current >= 0)
      close (current);
    errno = saved_errno;
    g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (saved_errno),
                 "cannot securely make \"%s\": %s",
                 relative != NULL ? relative : "",
                 g_strerror (saved_errno));
  }
  return FALSE;
}

int
nuvashalauncher_fs_open_file_nofollow (const char *directory, const char *relative,
                           int flags, int directory_mode, int mode,
                           GError **error)
{
  g_auto (GStrv) parts = NULL;
  int current = -1;
  guint last = 0;

  if (!relative_path_is_valid (relative))
    {
      errno = EINVAL;
      goto failed;
    }

  current = nuvashalauncher_fs_open_directory_nofollow (directory, error);
  if (current < 0)
    return -1;

  {
    int err = 0;
    int fd = openat2_try (current, relative, flags | O_CLOEXEC | O_NOFOLLOW,
                          mode, TRUE, &err);
    if (fd >= 0)
      {
        close (current);
        return fd;
      }
    gboolean retry_with_parents =
      err == ENOSYS || err == EPERM ||
      (err == ENOENT && (flags & O_CREAT) != 0 && strchr (relative, '/') != NULL);
    if (!retry_with_parents)
      {
        errno = err;
        goto failed;
      }
  }

  parts = g_strsplit (relative, "/", -1);
  if (parts[0] == NULL)
    {
      errno = EINVAL;
      goto failed;
    }

  while (parts[last + 1] != NULL)
    last++;
  for (guint i = 0; i < last; i++)
    {
      int next;
      if ((flags & O_CREAT) != 0 &&
          mkdirat (current, parts[i], directory_mode) != 0 && errno != EEXIST)
        goto failed;
      next = openat (current, parts[i],
                     O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
      if (next < 0)
        goto failed;
      close (current);
      current = next;
    }

  {
    int fd = openat (current, parts[last], flags | O_CLOEXEC | O_NOFOLLOW,
                     mode);
    int saved_errno = errno;
    close (current);
    current = -1;
    if (fd >= 0)
      return fd;
    errno = saved_errno;
  }
failed:
  {
    int saved_errno = errno;
    if (current >= 0)
      close (current);
    errno = saved_errno;
    g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (saved_errno),
                 "cannot securely open \"%s\": %s",
                 relative != NULL ? relative : "",
                 g_strerror (saved_errno));
  }
  return -1;
}

char *
nuvashalauncher_data_get_root_directory (void)
{
  return g_build_filename (g_get_user_data_dir (), "nuvashalauncher", NULL);
}

char *
nuvashalauncher_data_get_instances_directory (void)
{
  return g_build_filename (g_get_user_data_dir (), "nuvashalauncher", "instances", NULL);
}

char *
nuvashalauncher_data_get_skins_directory (void)
{
  return g_build_filename (g_get_user_data_dir (), "nuvashalauncher", "skins", NULL);
}

char *
nuvashalauncher_data_get_java_directory (void)
{
  return g_build_filename (g_get_user_data_dir (), "nuvashalauncher", "java", NULL);
}

char *
nuvashalauncher_data_get_minecraft_directory (void)
{
  return g_build_filename (g_get_user_data_dir (), "nuvashalauncher", "minecraft", NULL);
}

char *
nuvashalauncher_data_get_portal_shortcuts_file (void)
{
  return g_build_filename (g_get_user_data_dir (), "nuvashalauncher",
                           "portal-shortcuts.json", NULL);
}
