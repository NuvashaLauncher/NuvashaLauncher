/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#define _POSIX_C_SOURCE 200809L
#include "config.h"
#include "instance-manager-private.h"
#include "instance-private.h"
#include "util/fs.h"

#include <glib/gstdio.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <string.h>

gboolean
instance_icon_has_extension (const char *raw_icon)
{
  static const char *const exts[] = {
    ".png", ".svg", ".jpg", ".jpeg", ".webp", ".ico", ".bmp", ".gif"
  };
  g_autofree char *lower = g_ascii_strdown (raw_icon, -1);
  for (guint i = 0; i < G_N_ELEMENTS (exts); i++)
    {
      if (g_str_has_suffix (lower, exts[i]))
        return TRUE;
    }
  return FALSE;
}

char *
nuvashalauncher_instance_default_icon_path (void)
{
  const char *art = g_getenv ("NUVASHALAUNCHER_ART_DIR");
  g_autofree char *fallback = art ? g_build_filename (art, "resources", "fallback.png", NULL)
                                 : g_strdup (NUVASHALAUNCHER_DATA_DIR "/fallback.png");
  return g_file_test (fallback, G_FILE_TEST_IS_REGULAR) ? g_steal_pointer (&fallback) : NULL;
}

static gboolean
copy_icon (const char *from, const char *to)
{
  g_autoptr (GFile) source = g_file_new_for_path (from);
  g_autoptr (GFile) target = g_file_new_for_path (to);
  return nuvashalauncher_fs_copy_file (source, target, G_FILE_COPY_TARGET_DEFAULT_PERMS,
                                      NULL, NULL);
}

/* An existing directory, even if empty, belongs to the user. */
void
instance_manager_seed_icons (const char *data_dir)
{
  g_autofree char *directory = g_build_filename (data_dir, "icons", NULL);
  if (g_file_test (directory, G_FILE_TEST_EXISTS))
    return;

  const char *art = g_getenv ("NUVASHALAUNCHER_ART_DIR");
  g_autofree char *defaults = art ? g_build_filename (art, "instance-icons", NULL)
                                 : g_strdup (NUVASHALAUNCHER_DATA_DIR "/icons");
  g_autoptr (GDir) dir = g_dir_open (defaults, 0, NULL);
  if (!dir || !nuvashalauncher_fs_make_directory (data_dir, 0700, NULL) ||
      g_mkdir (directory, 0755) != 0)
    return;

  const char *name;
  while ((name = g_dir_read_name (dir)) != NULL)
    {
      if (!g_str_has_suffix (name, ".png"))
        continue;
      g_autofree char *from = g_build_filename (defaults, name, NULL);
      g_autofree char *to = g_build_filename (directory, name, NULL);
      if (!copy_icon (from, to))
        g_warning ("Could not install instance icon %s", name);
    }
}

GPtrArray *
instance_manager_icon_paths (const char *data_dir)
{
  instance_manager_seed_icons (data_dir);
  GPtrArray *paths = g_ptr_array_new_with_free_func (g_free);
  g_autofree char *directory = g_build_filename (data_dir, "icons", NULL);
  g_autoptr (GDir) dir = g_dir_open (directory, 0, NULL);
  if (!dir)
    return paths;

  const char *name;
  while ((name = g_dir_read_name (dir)) != NULL)
    {
      if (name[0] == '.' || !instance_icon_has_extension (name))
        continue;
      g_autofree char *path = g_build_filename (directory, name, NULL);
      GStatBuf st;
      if (g_lstat (path, &st) == 0 && S_ISREG (st.st_mode) && st.st_size > 0)
        g_ptr_array_add (paths, g_steal_pointer (&path));
    }
  return paths;
}

/* Bound the saved dimensions and discard source metadata.
 * A filename extension alone cannot establish that a file is an image. */
GBytes *
instance_icon_png (const char *path, GError **error)
{
  int width = 0, height = 0;
  if (!gdk_pixbuf_get_file_info (path, &width, &height) || width <= 0 || height <= 0)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "Invalid instance icon: %s", path);
      return NULL;
    }
  int size = MIN (512, MAX (width, height));
  g_autoptr (GdkPixbuf) image = gdk_pixbuf_new_from_file_at_scale (path, size, size, TRUE, error);
  if (!image)
    return NULL;

  g_autofree char *buffer = NULL;
  gsize length = 0;
  if (!gdk_pixbuf_save_to_buffer (image, &buffer, &length, "png", error, NULL))
    return NULL;
  return g_bytes_new_take (g_steal_pointer (&buffer), length);
}

/* Only create a missing file. A pack installation can supply its own art
 * while the first background save is waiting to run. */
gboolean
instance_manager_write_icon (const char *data_dir, const char *target)
{
  if (g_file_test (target, G_FILE_TEST_EXISTS))
    return FALSE;

  g_autoptr (GPtrArray) icons = instance_manager_icon_paths (data_dir);
  while (icons->len > 0)
    {
      guint index = g_random_int_range (0, icons->len);
      g_autofree char *source = g_ptr_array_steal_index_fast (icons, index);
      g_autoptr (GBytes) png = instance_icon_png (source, NULL);
      if (!png)
        continue;

      g_autoptr (GFile) file = g_file_new_for_path (target);
      g_autoptr (GFileOutputStream) stream = g_file_create (file, G_FILE_CREATE_NONE, NULL, NULL);
      if (!stream)
        return FALSE;
      gsize size = 0;
      const void *bytes = g_bytes_get_data (png, &size);
      if (g_output_stream_write_all (G_OUTPUT_STREAM (stream), bytes, size, NULL, NULL, NULL) &&
          g_output_stream_close (G_OUTPUT_STREAM (stream), NULL, NULL))
        return TRUE;
      nuvashalauncher_fs_unlink (target, NULL);
      return FALSE;
    }

  g_autofree char *fallback = nuvashalauncher_instance_default_icon_path ();
  return fallback && copy_icon (fallback, target);
}
