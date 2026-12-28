#define _POSIX_C_SOURCE 200809L

/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Safe asynchronous extraction of native libraries from Minecraft JARs. */

#include "minecraft-resolve-private.h"
#include "util/task.h"
#include "util/fs.h"

#include "util/archive-reader.h"
#include <archive_entry.h>
#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_NATIVE_ENTRY_SIZE (64 * 1024 * 1024)
#define MAX_NATIVE_TOTAL_SIZE (256 * 1024 * 1024)
#define NATIVES_STAMP_FILENAME ".nuvashalauncher-natives-stamp"
#define NATIVES_STAMP_PREFIX "NLNS1 "

/* ---------------------------------------------------------- *
 * Unpacking the natives
 * ---------------------------------------------------------- */

/* TRUE when @name is @prefix, or lies below it when that is a
   directory. Mojang writes the prefixes with a trailing slash, which the
   directory entry of the jar itself does not have, so both spellings are
   tried. */
static gboolean
excluded_by (const char *prefix, const char *name)
{
  gsize length = strlen (prefix);

  if (g_str_has_prefix (name, prefix))
    return TRUE;

  return length > 1 && prefix[length - 1] == '/' &&
         strlen (name) == length - 1 &&
         strncmp (name, prefix, length - 1) == 0;
}

/* An entry is dropped when one of the exclude prefixes of its jar covers
   it. A jar whose document lists nothing is taken to exclude META-INF:
   no launcher wants the signatures and the metadata of a jar inside the
   natives the game loads. */
static gboolean
entry_excluded (GPtrArray *exclude, const char *name)
{
  if (exclude == NULL || exclude->len == 0)
    return excluded_by ("META-INF/", name);

  for (guint i = 0; i < exclude->len; i++)
    {
      if (excluded_by (g_ptr_array_index (exclude, i), name))
        return TRUE;
    }

  return FALSE;
}

/* TRUE when @file is a directory and not something that only looks like
   one. A symlink is refused: an entry of a jar must never be able to
   make the next entry land outside the directory it is written to. */
static gboolean
is_plain_directory (GFile *file, GError **error)
{
  g_autoptr (GFileInfo) info = g_file_query_info (
      file, G_FILE_ATTRIBUTE_STANDARD_TYPE, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
      NULL, error);

  if (info == NULL)
    return FALSE;

  if (g_file_info_get_file_type (info) != G_FILE_TYPE_DIRECTORY)
    {
      g_set_error (error, NUVASHALAUNCHER_RESOLVE_ERROR, NUVASHALAUNCHER_RESOLVE_ERROR_UNSAFE_PATH,
                   "\"%s\" is not a directory", g_file_peek_path (file));
      return FALSE;
    }

  return TRUE;
}

/* Creates every directory of @relative below @root, refusing anything
   that is not a plain directory on the way. */
static gboolean
make_parents (const char *root, const char *relative, GError **error)
{
  GStrv parts = g_strsplit (relative, "/", -1);
  g_autofree char *path = g_strdup (root);
  g_autoptr (GFile) child = NULL;

  /* The last part is the file itself. */
  for (guint i = 0; parts[i + 1] != NULL; i++)
    {
      g_autofree char *next = g_build_filename (path, parts[i], NULL);
      g_autoptr (GError) local = NULL;

      g_free (path);
      path = g_steal_pointer (&next);

      g_clear_object (&child);
      child = g_file_new_for_path (path);

      if (g_file_query_file_type (child, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
                                  NULL) != G_FILE_TYPE_UNKNOWN)
        {
          if (!is_plain_directory (child, &local))
            {
              g_propagate_error (error, g_steal_pointer (&local));
              g_strfreev (parts);
              return FALSE;
            }

          continue;
        }

      if (!nuvashalauncher_fs_make_directory (path, 0755, &local))
        {
          g_propagate_error (error, g_steal_pointer (&local));
          g_strfreev (parts);
          return FALSE;
        }
    }

  g_strfreev (parts);
  return TRUE;
}

typedef struct
{
  NuvashaLauncherTaskScope *scope;
  GPtrArray *jars; /* NuvashaLauncherResolveFile*, a reference */
  char *directory;
  guint64 extracted_bytes;
} ExtractRequest;

static void
extract_request_free (ExtractRequest *request)
{
  nuvashalauncher_task_scope_unref (request->scope);
  g_clear_pointer (&request->jars, g_ptr_array_unref);
  g_free (request->directory);
  g_free (request);
}

static gboolean
write_all_bytes (int fd, const guint8 *data, gsize length, const char *relative,
                 GError **error)
{
  for (gsize written = 0; written < length;)
    {
      ssize_t count = write (fd, data + written, length - written);

      if (count < 0 && errno == EINTR)
        continue;
      if (count < 0)
        {
          g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errno),
                       "cannot write native file \"%s\": %s",
                       relative, g_strerror (errno));
          return FALSE;
        }
      written += (gsize) count;
    }

  return TRUE;
}

static gboolean
extract_single_entry (ExtractRequest *request, struct archive *archive,
                      const char *relative, GError **error)
{
  g_autoptr (GError) local_error = NULL;
  const void *block = NULL;
  size_t size = 0;
  la_int64_t offset = 0;
  guint64 entry_bytes = 0;
  int status;
  int fd;

  fd = nuvashalauncher_fs_open_file_nofollow (
    request->directory, relative,
    O_WRONLY | O_CREAT | O_TRUNC, 0755, 0644, error);
  if (fd < 0)
    return FALSE;

  for (;;)
    {
      block = NULL;
      size = 0;
      offset = 0;

      status = archive_read_data_block (archive, &block, &size, &offset);
      if (status == ARCHIVE_EOF)
        break;

      if (status < ARCHIVE_WARN)
        {
          g_set_error (error, NUVASHALAUNCHER_RESOLVE_ERROR, NUVASHALAUNCHER_RESOLVE_ERROR_INVALID,
                       "cannot read an entry of the jar: %s",
                       archive_error_string (archive));
          close (fd);
          return FALSE;
        }

      if (size > MAX_NATIVE_ENTRY_SIZE - entry_bytes)
        {
          g_set_error (error, NUVASHALAUNCHER_RESOLVE_ERROR,
                       NUVASHALAUNCHER_RESOLVE_ERROR_INVALID,
                       "a native entry is larger than %u MiB",
                       MAX_NATIVE_ENTRY_SIZE / (1024 * 1024));
          close (fd);
          return FALSE;
        }

      if (size > MAX_NATIVE_TOTAL_SIZE - request->extracted_bytes)
        {
          g_set_error (error, NUVASHALAUNCHER_RESOLVE_ERROR,
                       NUVASHALAUNCHER_RESOLVE_ERROR_INVALID,
                       "native libraries are larger than %u MiB",
                       MAX_NATIVE_TOTAL_SIZE / (1024 * 1024));
          close (fd);
          return FALSE;
        }

      if (size > 0 &&
          !write_all_bytes (fd, block, size, relative, &local_error))
        {
          g_propagate_error (error, g_steal_pointer (&local_error));
          close (fd);
          return FALSE;
        }

      entry_bytes += size;
      request->extracted_bytes += size;
    }

  if (close (fd) != 0)
    {
      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errno),
                   "cannot close native file \"%s\": %s",
                   relative, g_strerror (errno));
      return FALSE;
    }

  return TRUE;
}

static gboolean
extract_native_entries (struct archive *archive, ExtractRequest *request,
                        const NuvashaLauncherResolveFile *jar, GPtrArray *extracted_files,
                        GHashTable *seen_files, GCancellable *cancellable, GError **error)
{
  struct archive_entry *entry = NULL;
  int status;
  while ((status = archive_read_next_header (archive, &entry)) == ARCHIVE_OK)
    {
      const char *name = archive_entry_pathname (entry);
      g_autofree char *relative = NULL;
      gsize length = 0;
      mode_t filetype = archive_entry_filetype (entry);

      if (g_cancellable_is_cancelled (cancellable))
        {
          g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_CANCELLED,
                               "native extraction was cancelled");
          return FALSE;
        }

      if (name == NULL || entry_excluded (jar->exclude, name))
        {
          archive_read_data_skip (archive);
          continue;
        }

      /* A directory entry ends in a slash, which is not a component of
         its own to test. */
      length = strlen (name);
      while (length > 0 && name[length - 1] == '/')
        length--;

      relative = g_strndup (name, length);
      if (!nuvashalauncher_resolve_entry_name_is_safe (relative))
        {
          g_set_error (error, NUVASHALAUNCHER_RESOLVE_ERROR,
                       NUVASHALAUNCHER_RESOLVE_ERROR_UNSAFE_PATH,
                       "\"%s\" holds an entry that would be written "
                       "outside the natives directory: \"%s\"",
                       jar->path, name);
          return FALSE;
        }

      if (filetype == AE_IFDIR)
        {
          if (!nuvashalauncher_fs_make_directory_tree_nofollow (
                request->directory, relative, 0755, error))
            {
              return FALSE;
            }
          continue;
        }

      /* Only regular files are written. A symlink, a hard link or a
         device inside a jar is skipped: honouring one would let a jar
         put a name of the natives directory somewhere else on the
         disk, or run something that was never meant to be run. */
      if (filetype != AE_IFREG)
        {
          archive_read_data_skip (archive);
          continue;
        }

      if (!make_parents (request->directory, relative, error) ||
          !extract_single_entry (request, archive, relative, error))
        {
          return FALSE;
        }
      if (extracted_files != NULL && seen_files != NULL &&
          g_hash_table_add (seen_files, g_strdup (relative)))
        g_ptr_array_add (extracted_files, g_strdup (relative));
    }

  if (status != ARCHIVE_EOF)
    {
      g_set_error (error, NUVASHALAUNCHER_RESOLVE_ERROR, NUVASHALAUNCHER_RESOLVE_ERROR_INVALID,
                   "cannot read native archive \"%s\": %s",
                   jar->path, archive_error_string (archive));
      return FALSE;
    }
  return TRUE;
}

static gboolean
extract_single_jar (ExtractRequest *request, const NuvashaLauncherResolveFile *jar,
                    GPtrArray *extracted_files, GHashTable *seen_files,
                    GCancellable *cancellable, GError **error)
{
  g_autoptr (GFile) file = g_file_new_for_path (jar->path);
  g_autoptr (GFileInfo) info = NULL;
  struct archive *archive = NULL;

  if (g_cancellable_is_cancelled (cancellable))
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_CANCELLED,
                           "native extraction was cancelled");
      return FALSE;
    }

  info = g_file_query_info (file,
                            G_FILE_ATTRIBUTE_STANDARD_TYPE ","
                            G_FILE_ATTRIBUTE_STANDARD_SIZE,
                            G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
                            cancellable, error);
  if (info == NULL)
    return FALSE;

  if (g_file_info_get_file_type (info) != G_FILE_TYPE_REGULAR ||
      g_file_info_get_size (info) > MAX_NATIVE_TOTAL_SIZE)
    {
      g_set_error_literal (error, NUVASHALAUNCHER_RESOLVE_ERROR,
                           NUVASHALAUNCHER_RESOLVE_ERROR_INVALID,
                           "a native archive is too large or is not a regular file");
      return FALSE;
    }

  int fd = open (jar->path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
  if (fd < 0)
    {
      g_set_error (error, NUVASHALAUNCHER_RESOLVE_ERROR, NUVASHALAUNCHER_RESOLVE_ERROR_INVALID,
                   "cannot open \"%s\": %s", jar->path, g_strerror (errno));
      return FALSE;
    }

  archive = archive_read_new ();
  if (!nuvashalauncher_archive_open_zip_fd (archive, fd))
    {
      g_set_error (error, NUVASHALAUNCHER_RESOLVE_ERROR, NUVASHALAUNCHER_RESOLVE_ERROR_INVALID,
                   "\"%s\" is not a jar nuvashalauncher can read: %s",
                   jar->path, archive_error_string (archive));
      archive_read_free (archive);
      close (fd);
      return FALSE;
    }

  gboolean ok = extract_native_entries (archive, request, jar, extracted_files, seen_files,
                                        cancellable, error);
  archive_read_free (archive);
  close (fd);
  return ok;
}

static char *
build_natives_stamp_key (const GPtrArray *jars)
{
  if (jars == NULL || jars->len == 0)
    return NULL;

  g_autoptr (GString) desc = g_string_new (NULL);
  for (guint i = 0; i < jars->len; i++)
    {
      const NuvashaLauncherResolveFile *jar = g_ptr_array_index (jars, i);
      GStatBuf st;

      if (jar == NULL || jar->path == NULL ||
          g_lstat (jar->path, &st) != 0 || !S_ISREG (st.st_mode))
        return NULL;

      g_string_append_printf (desc, "%u\n%s\n%s\n%" G_GUINT64_FORMAT ":%" G_GUINT64_FORMAT
                              ":%" G_GINT64_FORMAT ":%" G_GINT64_FORMAT ":%ld\n",
                              i, jar->path,
                              (jar->sha1 != NULL && *jar->sha1 != '\0') ? jar->sha1 : "-",
                              (guint64) st.st_dev,
                              (guint64) st.st_ino,
                              (gint64) st.st_size,
                              (gint64) st.st_mtim.tv_sec,
                              st.st_mtim.tv_nsec);
      if (jar->exclude == NULL)
        {
          g_string_append (desc, "D\n");
        }
      else
        {
          g_string_append_printf (desc, "E:%u\n", jar->exclude->len);
          for (guint j = 0; j < jar->exclude->len; j++)
            g_string_append_printf (desc, "X:%s\n",
                                    (const char *) g_ptr_array_index (jar->exclude, j));
        }
    }

  return g_compute_checksum_for_string (G_CHECKSUM_SHA256, desc->str, (gssize) desc->len);
}

static gboolean
natives_stamp_matches (const char *directory, const char *stamp_key)
{
  if (directory == NULL || stamp_key == NULL)
    return FALSE;

  int dir_fd = nuvashalauncher_fs_open_directory_nofollow (directory, NULL);
  if (dir_fd < 0)
    return FALSE;

  int fd = openat (dir_fd, NATIVES_STAMP_FILENAME, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
  if (fd < 0)
    {
      close (dir_fd);
      return FALSE;
    }

  g_autoptr (GByteArray) raw = g_byte_array_new ();
  guint8 buf[8192];
  gboolean read_ok = TRUE;
  for (;;)
    {
      ssize_t n = read (fd, buf, sizeof (buf));
      if (n < 0)
        {
          if (errno == EINTR)
            continue;
          read_ok = FALSE;
          break;
        }
      if (n == 0)
        break;
      if (raw->len + (gsize) n > 4u * 1024u * 1024u)
        {
          read_ok = FALSE;
          break;
        }
      g_byte_array_append (raw, buf, (guint) n);
    }
  close (fd);

  if (!read_ok || raw->len == 0)
    {
      close (dir_fd);
      return FALSE;
    }
  g_byte_array_append (raw, (const guint8 *) "", 1);

  const char *text = (const char *) raw->data;
  const char *newline = strchr (text, '\n');
  if (newline == NULL)
    {
      close (dir_fd);
      return FALSE;
    }

  g_autofree char *expected_header = g_strconcat (NATIVES_STAMP_PREFIX, stamp_key, NULL);
  if ((gsize) (newline - text) != strlen (expected_header) ||
      memcmp (text, expected_header, (gsize) (newline - text)) != 0)
    {
      close (dir_fd);
      return FALSE;
    }

  const char *cursor = newline + 1;
  while (*cursor != '\0')
    {
      const char *end = strchr (cursor, '\n');
      gsize line_len = end != NULL ? (gsize) (end - cursor) : strlen (cursor);
      if (line_len > 0)
        {
          g_autofree char *rel = g_strndup (cursor, line_len);
          struct stat st;
          if (!nuvashalauncher_resolve_entry_name_is_safe (rel) ||
              fstatat (dir_fd, rel, &st, AT_SYMLINK_NOFOLLOW) != 0 ||
              !S_ISREG (st.st_mode))
            {
              close (dir_fd);
              return FALSE;
            }
        }
      if (end == NULL)
        break;
      cursor = end + 1;
    }

  close (dir_fd);
  return TRUE;
}

static void
remove_natives_stamp (const char *directory)
{
  int dir_fd = nuvashalauncher_fs_open_directory_nofollow (directory, NULL);
  if (dir_fd >= 0)
    {
      (void) unlinkat (dir_fd, NATIVES_STAMP_FILENAME, 0);
      close (dir_fd);
    }
}

static void
write_natives_stamp (const char *directory, const char *stamp_key,
                     const GPtrArray *extracted_files)
{
  if (directory == NULL || stamp_key == NULL)
    return;

  g_autofree char *tmp_name = NULL;
  g_autofree char *tmp_path = NULL;
  int parent_fd = -1;
  int fd = nuvashalauncher_fs_open_temporary_file_nofollow (
    directory, &tmp_name, &tmp_path, &parent_fd, NULL);
  if (fd < 0)
    return;

  g_autoptr (GString) out = g_string_new (NATIVES_STAMP_PREFIX);
  g_string_append (out, stamp_key);
  g_string_append_c (out, '\n');
  if (extracted_files != NULL)
    {
      for (guint i = 0; i < extracted_files->len; i++)
        {
          g_string_append (out, g_ptr_array_index (extracted_files, i));
          g_string_append_c (out, '\n');
        }
    }

  gboolean ok = write_all_bytes (fd, (const guint8 *) out->str, out->len,
                                 NATIVES_STAMP_FILENAME, NULL);
  if (close (fd) != 0)
    ok = FALSE;
  if (ok)
    ok = nuvashalauncher_fs_rename_at (parent_fd, tmp_name, NATIVES_STAMP_FILENAME, NULL);
  if (!ok)
    nuvashalauncher_fs_unlink_at (parent_fd, tmp_name, NULL);
  close (parent_fd);
}

static void
extract_natives_worker_thread (GTask *task,
                               gpointer source_object G_GNUC_UNUSED,
                               gpointer task_data,
                               GCancellable *cancellable)
{
  ExtractRequest *request = task_data;
  g_autoptr (GError) error = NULL;
  g_autofree char *stamp_key = build_natives_stamp_key (request->jars);

  if (stamp_key != NULL && !g_cancellable_is_cancelled (cancellable) &&
      natives_stamp_matches (request->directory, stamp_key))
    {
      g_task_return_boolean (task, TRUE);
      return;
    }

  remove_natives_stamp (request->directory);

  g_autoptr (GPtrArray) extracted_files = g_ptr_array_new_with_free_func (g_free);
  g_autoptr (GHashTable) seen_files =
    g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);

  for (guint i = 0; i < request->jars->len; i++)
    {
      const NuvashaLauncherResolveFile *jar = g_ptr_array_index (request->jars, i);

      if (!extract_single_jar (request, jar, extracted_files, seen_files,
                               cancellable, &error))
        {
          g_task_return_error (task, g_steal_pointer (&error));
          return;
        }
    }

  if (stamp_key != NULL)
    write_natives_stamp (request->directory, stamp_key, extracted_files);

  g_task_return_boolean (task, TRUE);
}

static void
extract_natives_worker_done (GObject *source G_GNUC_UNUSED,
                             GAsyncResult *result,
                             gpointer user_data)
{
  ExtractRequest *request = user_data;
  g_autoptr (GError) error = NULL;

  if (g_task_propagate_boolean (G_TASK (result), &error))
    nuvashalauncher_task_scope_return_boolean (request->scope, TRUE);
  else
    nuvashalauncher_task_scope_return_error (request->scope,
                                             g_steal_pointer (&error));
}

NuvashaLauncherTaskScope *
nuvashalauncher_resolve_extract_natives_async (GPtrArray         *jars,
                                   const char        *natives_directory,
                                   GAsyncReadyCallback callback,
                                   gpointer            user_data)
{
  g_autoptr (NuvashaLauncherTaskScope) scope =
    nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
  ExtractRequest *request;
  GTask *worker;

  g_return_val_if_fail (jars != NULL, NULL);
  g_return_val_if_fail (natives_directory != NULL, NULL);

  if (!g_path_is_absolute (natives_directory))
    {
      nuvashalauncher_task_scope_return_error_deferred (
        scope,
        g_error_new (NUVASHALAUNCHER_RESOLVE_ERROR,
                     NUVASHALAUNCHER_RESOLVE_ERROR_INVALID,
                     "natives directory \"%s\" is not an absolute path",
                     natives_directory));
      return g_steal_pointer (&scope);
    }

  request = g_new0 (ExtractRequest, 1);
  request->scope = nuvashalauncher_task_scope_ref (scope);
  request->jars = g_ptr_array_ref (jars);
  request->directory = g_strdup (natives_directory);

  g_task_set_check_cancellable (nuvashalauncher_task_scope_task (scope), FALSE);
  worker = g_task_new (NULL, nuvashalauncher_task_scope_get_cancellable (scope),
                       extract_natives_worker_done, request);
  g_task_set_task_data (worker, request, (GDestroyNotify) extract_request_free);
  g_task_run_in_thread (worker, extract_natives_worker_thread);
  g_object_unref (worker);

  return g_steal_pointer (&scope);
}

gboolean
nuvashalauncher_resolve_extract_natives_finish (GAsyncResult *result, GError **error)
{
  g_return_val_if_fail (nuvashalauncher_task_result_is_valid (result, NULL), FALSE);

  return g_task_propagate_boolean (G_TASK (result), error);
}
