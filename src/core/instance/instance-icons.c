/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#define _POSIX_C_SOURCE 200809L
#include "config.h"
#include "instance-manager-private.h"
#include "instance-private.h"
#include "util/fs.h"

#include <glib/gstdio.h>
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
instance_manager_seed_icons (NuvashaLauncherInstanceManager *self)
{
  g_autofree char *directory = g_build_filename (self->data_dir, "icons", NULL);
  if (g_file_test (directory, G_FILE_TEST_EXISTS))
    return;

  const char *art = g_getenv ("NUVASHALAUNCHER_ART_DIR");
  g_autofree char *defaults = art ? g_build_filename (art, "instance-icons", NULL)
                                 : g_strdup (NUVASHALAUNCHER_DATA_DIR "/icons");
  g_autoptr (GDir) dir = g_dir_open (defaults, 0, NULL);
  if (!dir || !nuvashalauncher_fs_make_directory (self->data_dir, 0755, NULL) ||
      g_mkdir (directory, 0755) != 0)
    return;

  const char *name;
  while ((name = g_dir_read_name (dir)) != NULL)
    {
      if (!g_str_has_suffix (name, ".png"))
        continue;
      g_autofree char *from = g_build_filename (defaults, name, NULL);
      g_autofree char *to = g_build_filename (directory, name, NULL);
      copy_icon (from, to);
    }
}

GPtrArray *
instance_manager_icon_paths (NuvashaLauncherInstanceManager *self)
{
  GPtrArray *paths = g_ptr_array_new_with_free_func (g_free);
  g_autofree char *directory = g_build_filename (self->data_dir, "icons", NULL);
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

/* Return only a newly created file so registration rollback leaves imported
 * artwork alone. Re-read the pool on each creation to pick up user edits. */
char *
instance_manager_assign_icon (NuvashaLauncherInstanceManager *self,
                              NuvashaLauncherInstance *instance)
{
  g_autofree char *path = g_build_filename (instance->directory, NUVASHALAUNCHER_INSTANCE_ICON_FILE, NULL);
  if (g_file_test (path, G_FILE_TEST_IS_REGULAR))
    {
      nuvashalauncher_instance_set_string (instance, "icon", path, NULL);
      return NULL;
    }

  g_autoptr (GPtrArray) icons = instance_manager_icon_paths (self);
  while (icons->len > 0)
    {
      guint index = g_random_int_range (0, icons->len);
      g_autofree char *source = g_ptr_array_steal_index_fast (icons, index);
      g_autofree char *ext = g_ascii_strdown (strrchr (source, '.'), -1);
      g_autofree char *leaf = g_strconcat ("icon", ext, NULL);
      g_autofree char *target = g_build_filename (instance->directory, leaf, NULL);
      if (copy_icon (source, target))
        {
          nuvashalauncher_instance_set_string (instance, "icon", target, NULL);
          return g_steal_pointer (&target);
        }
    }

  g_autofree char *fallback = nuvashalauncher_instance_default_icon_path ();
  if (!fallback || !copy_icon (fallback, path))
    return NULL;
  nuvashalauncher_instance_set_string (instance, "icon", path, NULL);
  return g_steal_pointer (&path);
}
