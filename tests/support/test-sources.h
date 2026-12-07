/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Lists every .c file under src/, including the module subdirectories
 * (src/core, src/ui, src/cli). The caller owns the returned array of paths. */
#pragma once

#include <glib.h>

static inline void
test_collect_sources_in (const char *dir, GPtrArray *paths)
{
  g_autoptr (GDir) handle = g_dir_open (dir, 0, NULL);
  const char *entry;

  g_assert_nonnull (handle);

  while ((entry = g_dir_read_name (handle)) != NULL)
    {
      char *path = g_build_filename (dir, entry, NULL);

      if (g_file_test (path, G_FILE_TEST_IS_DIR))
        test_collect_sources_in (path, paths);
      if (g_str_has_suffix (entry, ".c"))
        g_ptr_array_add (paths, path);
      else
        g_free (path);
    }
}

static inline GPtrArray *
test_source_files (const char *src_dir)
{
  GPtrArray *paths = g_ptr_array_new_with_free_func (g_free);

  test_collect_sources_in (src_dir, paths);
  return paths;
}
