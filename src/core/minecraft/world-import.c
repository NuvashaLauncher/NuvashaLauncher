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

static gboolean
find_world_prefix (const char *zip_path, char **prefix, GError **error)
{
  struct archive *a = open_world_archive (zip_path, error);
  if (a == NULL)
    return FALSE;
  gboolean found_root_level = FALSE;
  struct archive_entry *entry = NULL;

  int status;
  while ((status = archive_read_next_header (a, &entry)) == ARCHIVE_OK)
    {
      const char *p = archive_entry_pathname (entry);
      if (p == NULL || archive_entry_filetype (entry) != AE_IFREG)
        continue;
      if (g_strcmp0 (p, NUVASHALAUNCHER_WORLD_LEVEL_FILE) == 0)
        {
          g_clear_pointer (prefix, g_free);
          found_root_level = TRUE;
          break;
        }
      const char *slash = strchr (p, '/');
      if (slash != NULL && g_strcmp0 (slash + 1, NUVASHALAUNCHER_WORLD_LEVEL_FILE) == 0 && *prefix == NULL)
        *prefix = g_strndup (p, (gsize) (slash - p + 1));
    }
  if (!found_root_level && status != ARCHIVE_EOF)
    {
      set_archive_error (a, error);
      archive_read_free (a);
      return FALSE;
    }
  archive_read_free (a);

  if (!found_root_level && *prefix == NULL)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                           "Archive does not contain a Minecraft world (level.dat missing)");
      return FALSE;
    }
  return TRUE;
}

static gboolean
extract_entries (struct archive *a, const char *prefix, const char *dest_dir, GError **error)
{
  struct archive_entry *entry = NULL;
  guint64 total_bytes = 0;
  int status;
  while ((status = archive_read_next_header (a, &entry)) == ARCHIVE_OK)
    {
      const char *p = archive_entry_pathname (entry);
      if (p == NULL)
        continue;
      if (prefix != NULL)
        {
          if (!g_str_has_prefix (p, prefix))
            continue;
          p += strlen (prefix);
        }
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
  g_autofree char *prefix = NULL;
  if (!find_world_prefix (zip_path, &prefix, error))
    return FALSE;

  g_autofree char *base = g_path_get_basename (zip_path);
  char *dot = strrchr (base, '.');
  if (dot != NULL)
    *dot = '\0';
  g_autofree char *raw_name = prefix != NULL
    ? g_strndup (prefix, strlen (prefix) - 1)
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

  gboolean ok = extract_entries (a, prefix, dest_dir, error);
  archive_read_free (a);
  if (!ok)
    nuvashalauncher_fs_remove_tree (dest_dir);
  return ok;
}
