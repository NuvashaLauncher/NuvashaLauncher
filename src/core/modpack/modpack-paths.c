/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Modpack path validation. */

#include "modpack.h"
#include "util/fs.h"
#include <string.h>

gboolean
nuvashalauncher_modpack_path_is_safe (const char *path)
{
  return nuvashalauncher_fs_relative_path_is_safe (path);
}

gboolean
nuvashalauncher_modpack_has_archive_suffix (const char *path)
{
  if (path == NULL)
    return FALSE;
  gsize len = strlen (path);
  return (len >= 7 && g_ascii_strcasecmp (path + len - 7, ".mrpack") == 0) ||
         (len >= 4 && g_ascii_strcasecmp (path + len - 4, ".zip") == 0);
}
