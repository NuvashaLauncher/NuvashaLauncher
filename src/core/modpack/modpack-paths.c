/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Modpack path validation. */

#include "modpack.h"
#include "util/fs.h"

gboolean
nuvashalauncher_modpack_path_is_safe (const char *path)
{
  return nuvashalauncher_fs_relative_path_is_safe (path);
}
