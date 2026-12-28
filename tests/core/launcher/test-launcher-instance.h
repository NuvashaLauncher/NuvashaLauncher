/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#pragma once

#include "instance/instance.h"
#include <glib/gstdio.h>

static inline NuvashaLauncherInstance *
create_launch_instance (const char *root, const char *name, NuvashaLauncherLoader loader)
{
  g_autofree char *dir = g_build_filename (root, name, NULL);
  g_autoptr (GError) error = NULL;
  NuvashaLauncherInstance *instance = NULL;

  g_assert_cmpint (g_mkdir_with_parents (dir, 0755), ==, 0);
  instance = nuvashalauncher_instance_new (NULL, name, dir, "1.20.1",
                                           loader, &error);
  g_assert_no_error (error);
  g_assert_nonnull (instance);
  return instance;
}
