/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#define _GNU_SOURCE

#include "world-import.h"
#include "instance/instance.h"
#include "util/fs.h"

#define MAX_WORLD_UNPACKED_BYTES (G_GUINT64_CONSTANT (64) * 1024 * 1024 * 1024)

#include <archive.h>
#include <archive_entry.h>
#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

char *
nuvashalauncher_world_unique_folder (const char *parent, const char *base_name)
{
  g_autofree char *candidate = g_build_filename (parent, base_name, NULL);
  if (!g_file_test (candidate, G_FILE_TEST_EXISTS))
    return g_strdup (base_name);

  for (int i = 1; i < 1000; i++)
    {
      g_autofree char *name = g_strdup_printf ("%s (%d)", base_name, i);
      g_autofree char *path = g_build_filename (parent, name, NULL);
      if (!g_file_test (path, G_FILE_TEST_EXISTS))
        return g_steal_pointer (&name);
    }
  return g_strdup_printf ("%s_%ld", base_name, (long) g_get_real_time ());
}

static void
set_archive_error (struct archive *a, GError **error)
{
  const char *message = archive_error_string (a);
  g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED, message ? message : "Archive error");
}

static gboolean
write_archive_entry_to_path (struct archive *a, const char *target,
                             guint64 *total_bytes, GError **error)
{
  int fd = open (target, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0644);
  if (fd < 0)
    {
      int errsv = errno;
      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errsv),
                   "Could not create world file \"%s\": %s",
                   target, g_strerror (errsv));
      return FALSE;
    }

  guint8 chunk[65536];
  la_ssize_t n = 0;
  while ((n = archive_read_data (a, chunk, sizeof chunk)) > 0)
    {
      if ((guint64) n > MAX_WORLD_UNPACKED_BYTES - *total_bytes)
        {
          close (fd);
          g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                               "World archive exceeds maximum unpacked size");
          return FALSE;
        }
      *total_bytes += (guint64) n;

      if (!nuvashalauncher_fs_write_all_fd (fd, chunk, (gsize) n, target, error))
        {
          close (fd);
          return FALSE;
        }
    }

  if (n < 0)
    {
      close (fd);
      set_archive_error (a, error);
      return FALSE;
    }

  if (close (fd) != 0)
    {
      int errsv = errno;
      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errsv),
                   "Could not finalize world file \"%s\": %s",
                   target, g_strerror (errsv));
      return FALSE;
    }

  return TRUE;
}

static struct archive *
open_world_archive (const char *zip_path, GError **error)
{
  struct archive *a = archive_read_new ();
  archive_read_support_format_all (a);
  archive_read_support_filter_all (a);

  if (archive_read_open_filename (a, zip_path, 10240) == ARCHIVE_OK)
    return a;

  set_archive_error (a, error);
  archive_read_free (a);
  return NULL;
}

GPtrArray *
nuvashalauncher_world_folders (const char *zip_path, GError **error)
{
  struct archive *a = open_world_archive (zip_path, error);
  if (a == NULL)
    return NULL;
  g_autoptr (GPtrArray) folders = g_ptr_array_new_with_free_func (g_free);
  struct archive_entry *entry = NULL;
  int status;
  while ((status = archive_read_next_header (a, &entry)) == ARCHIVE_OK)
    {
      const char *name = archive_entry_pathname (entry);
      if (name == NULL || archive_entry_filetype (entry) != AE_IFREG ||
          !nuvashalauncher_fs_archive_path_is_safe (name))
        continue;
      const char *leaf = strrchr (name, '/');
      leaf = leaf != NULL ? leaf + 1 : name;
      if (!g_str_equal (leaf, NUVASHALAUNCHER_WORLD_LEVEL_FILE))
        continue;
      g_autofree char *folder = g_strndup (name, leaf - name);
      if (!g_ptr_array_find_with_equal_func (folders, folder, g_str_equal, NULL))
        g_ptr_array_add (folders, g_steal_pointer (&folder));
    }
  if (status != ARCHIVE_EOF)
    set_archive_error (a, error);
  archive_read_free (a);
  if (status != ARCHIVE_EOF)
    return NULL;
  if (folders->len == 0)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                           "Archive does not contain a Minecraft world (level.dat missing)");
      return NULL;
    }
  return g_steal_pointer (&folders);
}

static gboolean
belongs_to_world (const char *path, const char *prefix, GPtrArray *folders)
{
  if (!g_str_has_prefix (path, prefix))
    return FALSE;
  for (guint i = 0; i < folders->len; i++)
    {
      const char *other = g_ptr_array_index (folders, i);
      if (strlen (other) > strlen (prefix) && g_str_has_prefix (path, other))
        return FALSE;
    }
  return TRUE;
}

static gboolean
extract_entries (struct archive *a, const char *prefix, GPtrArray *folders,
                 const char *dest_dir, GError **error)
{
  struct archive_entry *entry = NULL;
  guint64 total_bytes = 0;
  int status;
  while ((status = archive_read_next_header (a, &entry)) == ARCHIVE_OK)
    {
      const char *p = archive_entry_pathname (entry);
      if (p == NULL || !belongs_to_world (p, prefix, folders))
        continue;
      p += strlen (prefix);
      p += strspn (p, "/");
      gsize plen = strlen (p);
      while (plen > 0 && p[plen - 1] == '/')
        plen--;
      g_autofree char *rel = g_strndup (p, plen);
      if (!nuvashalauncher_fs_archive_path_is_safe (rel))
        continue;

      g_autofree char *target = g_build_filename (dest_dir, rel, NULL);
      mode_t type = archive_entry_filetype (entry);
      if (type != AE_IFDIR && type != AE_IFREG)
        continue;
      g_autofree char *dir = type == AE_IFDIR ? g_strdup (target) : g_path_get_dirname (target);
      if (g_mkdir_with_parents (dir, 0755) != 0)
        {
          g_set_error_literal (error, G_IO_ERROR, g_io_error_from_errno (errno),
                               "Could not create world subdirectory");
          return FALSE;
        }
      if (type == AE_IFDIR)
        continue;
      if (!write_archive_entry_to_path (a, target, &total_bytes, error))
        return FALSE;
    }


  if (status != ARCHIVE_EOF)
    {
      set_archive_error (a, error);
      return FALSE;
    }
  g_autofree char *level = g_build_filename (dest_dir, NUVASHALAUNCHER_WORLD_LEVEL_FILE, NULL);
  if (!g_file_test (level, G_FILE_TEST_IS_REGULAR))
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "Missing world level.dat");
      return FALSE;
    }
  return TRUE;
}

gboolean
nuvashalauncher_world_import (const char *zip_path, const char *saves_dir, GError **error)
{
  g_autoptr (GPtrArray) folders = nuvashalauncher_world_folders (zip_path, error);
  if (folders == NULL)
    return FALSE;
  if (folders->len != 1)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "Choose a world to import");
      return FALSE;
    }
  return nuvashalauncher_world_import_folder (zip_path, saves_dir, folders, 0, error);
}

gboolean
nuvashalauncher_world_import_folder (const char *zip_path, const char *saves_dir,
                                     GPtrArray *folders, guint index, GError **error)
{
  g_return_val_if_fail (index < folders->len, FALSE);
  const char *prefix = g_ptr_array_index (folders, index);
  g_autofree char *base = g_path_get_basename (zip_path);
  char *dot = strrchr (base, '.');
  if (dot != NULL)
    *dot = '\0';
  g_autofree char *raw_name = *prefix
    ? g_path_get_basename (prefix)
    : g_strdup (base);
  g_autofree char *safe_name = nuvashalauncher_instance_sanitize_name (raw_name);
  g_autofree char *dest_folder = nuvashalauncher_world_unique_folder (saves_dir, safe_name);
  g_autofree char *dest_dir = g_build_filename (saves_dir, dest_folder, NULL);

  if (g_mkdir_with_parents (saves_dir, 0755) != 0 || g_mkdir (dest_dir, 0755) != 0)
    {
      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errno),
                   "Could not create world directory");
      return FALSE;
    }

  struct archive *a = open_world_archive (zip_path, error);
  if (a == NULL)
    {
      nuvashalauncher_fs_remove_tree (dest_dir);
      return FALSE;
    }

  gboolean ok = extract_entries (a, prefix, folders, dest_dir, error);
  archive_read_free (a);
  if (!ok)
    nuvashalauncher_fs_remove_tree (dest_dir);
  return ok;
}
