/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Tests for NuvashaLauncherInstanceManager: persistence, atomic saves, duplication,
 * deletion and path validation. Only temporary directories are used
 * (never the real data directory) and everything runs headless: no
 * application is ever launched. */

#include "test-instance-fixtures.h"

#include "util/fs.h"

#include <glib.h>
#include <glib/gstdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ---------------------------------------------------------- *
 * Helpers
 * ---------------------------------------------------------- */

typedef struct
{
  GMainLoop *loop;
  GError *error;
  gpointer result;
  gboolean success;
  gboolean timed_out;
  guint watchdog;
  NuvashaLauncherTaskScope *operation;
} AsyncCall;

static inline void
write_file (const char *path, const char *contents)
{
  g_autofree char *parent = g_path_get_dirname (path);
  g_autoptr (GError) error = NULL;

  g_assert_cmpint (g_mkdir_with_parents (parent, 0755), ==, 0);

  if (!g_file_set_contents (path, contents, -1, &error))
    g_error ("cannot write %s: %s", path, error->message);
}

static inline guint
count_entries (const char *path)
{
  GDir *dir = g_dir_open (path, 0, NULL);
  guint count = 0;

  if (dir == NULL)
    return 0;

  while (g_dir_read_name (dir) != NULL)
    count++;

  g_dir_close (dir);
  return count;
}

static inline char *
prop_string (NuvashaLauncherInstance *instance, const char *property)
{
  char *value = NULL;

  g_object_get (instance, property, &value, NULL);
  return value;
}

/* ---------------------------------------------------------- *
 * Shared test helpers end here.
 */

static inline NuvashaLauncherInstance *
create_test_instance (NuvashaLauncherInstanceManager *manager, const char *name)
{
  g_autoptr (GError) error = NULL;
  NuvashaLauncherInstance *instance = nuvashalauncher_instance_manager_create (
    manager, name, NULL, "1.21.1", NUVASHALAUNCHER_LOADER_VANILLA, NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (instance);
  return instance;
}
