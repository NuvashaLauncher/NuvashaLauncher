/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Objective architecture checks:
 * 1. Core must not import GTK, Adwaita, UI, or CLI headers.
 * 2. CLI must not import GTK, Adwaita, or UI headers.
 * 3. Direct g_task_new() and g_task_run_in_thread() calls must stay centralized
 *    in src/core/util/task*. */

#include "test-sources.h"
#include <glib.h>
#include <string.h>

#ifndef NUVASHALAUNCHER_SRC_DIR
#define NUVASHALAUNCHER_SRC_DIR "../src"
#endif

static gboolean
has_forbidden_include (const char *line, const char *const *prefixes)
{
  const char *p = line;
  while (*p == ' ' || *p == '\t')
    p++;
  if (!g_str_has_prefix (p, "#include"))
    return FALSE;
  p += strlen ("#include");
  while (*p == ' ' || *p == '\t')
    p++;
  if (*p != '<' && *p != '"')
    return FALSE;
  p++;

  for (gsize i = 0; prefixes[i] != NULL; i++)
    if (g_str_has_prefix (p, prefixes[i]))
      return TRUE;
  return FALSE;
}

static void
test_layer_boundaries_and_task_helpers (void)
{
  static const char *const core_forbidden[] = {
    "gtk/", "gdk/", "adwaita.h", "ui/", "cli/", NULL
  };
  static const char *const cli_forbidden[] = {
    "gtk/", "gdk/", "adwaita.h", "ui/", NULL
  };

  g_autoptr (GPtrArray) sources = test_source_files (NUVASHALAUNCHER_SRC_DIR);
  g_assert_cmpuint (sources->len, >, 0);

  guint violations = 0;
  for (guint i = 0; i < sources->len; i++)
    {
      const char *path = g_ptr_array_index (sources, i);
      g_autofree char *contents = NULL;
      g_autoptr (GError) error = NULL;
      g_assert_true (g_file_get_contents (path, &contents, NULL, &error));
      g_assert_no_error (error);

      gboolean in_core = strstr (path, "/core/") != NULL;
      gboolean in_cli = strstr (path, "/cli/") != NULL;
      gboolean is_task_impl = strstr (path, "/core/util/task") != NULL;

      g_auto (GStrv) lines = g_strsplit (contents, "\n", -1);
      for (guint line_no = 0; lines[line_no] != NULL; line_no++)
        {
          const char *line = lines[line_no];

          if (in_core && has_forbidden_include (line, core_forbidden))
            {
              g_printerr ("%s:%u: forbidden core include: %s\n", path, line_no + 1, line);
              violations++;
            }
          if (in_cli && has_forbidden_include (line, cli_forbidden))
            {
              g_printerr ("%s:%u: forbidden cli include: %s\n", path, line_no + 1, line);
              violations++;
            }
          if (!is_task_impl &&
              (strstr (line, "g_task_new (") != NULL ||
               strstr (line, "g_task_new(") != NULL ||
               strstr (line, "g_task_run_in_thread (") != NULL ||
               strstr (line, "g_task_run_in_thread(") != NULL))
            {
              g_printerr ("%s:%u: direct GTask call outside util/task*: %s\n",
                          path, line_no + 1, line);
              violations++;
            }
        }
    }

  g_assert_cmpuint (violations, ==, 0);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/project/architecture", test_layer_boundaries_and_task_helpers);
  return g_test_run ();
}
