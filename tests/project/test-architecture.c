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

static gboolean
is_ident_char (char c)
{
  return g_ascii_isalnum (c) || c == '_';
}

static gboolean
is_complexity_keyword (const char *s, gsize len)
{
  return (len == 2 && memcmp (s, "if", 2) == 0) ||
         (len == 3 && memcmp (s, "for", 3) == 0) ||
         (len == 4 && memcmp (s, "case", 4) == 0) ||
         (len == 5 && memcmp (s, "while", 5) == 0);
}

static void
scan_file_complexity (const char *path, guint *warn_count, guint *fail_count)
{
  g_autofree char *src = NULL;
  g_autoptr (GError) error = NULL;
  g_assert_true (g_file_get_contents (path, &src, NULL, &error));
  g_assert_no_error (error);

  guint depth = 0;
  guint line = 1;
  guint func_line = 0;
  guint cc = 0;
  gboolean in_func = FALSE;

  for (const char *p = src; *p != '\0'; )
    {
      if (*p == '\n')
        {
          line++;
          p++;
        }
      else if (p[0] == '/' && p[1] == '/')
        {
          while (*p != '\0' && *p != '\n')
            p++;
        }
      else if (p[0] == '/' && p[1] == '*')
        {
          p += 2;
          while (*p != '\0' && !(p[0] == '*' && p[1] == '/'))
            {
              if (*p == '\n')
                line++;
              p++;
            }
          if (*p != '\0')
            p += 2;
        }
      else if (*p == '"' || *p == '\'')
        {
          char quote = *p++;
          while (*p != '\0' && *p != quote)
            {
              if (*p == '\\' && p[1] != '\0')
                {
                  if (p[1] == '\n')
                    line++;
                  p += 2;
                }
              else
                {
                  if (*p == '\n')
                    line++;
                  p++;
                }
            }
          if (*p == quote)
            p++;
        }
      else if (*p == '{')
        {
          if (depth == 0)
            {
              /* GNU style: opening '{' at column 0 starts a top-level function body. */
              if (p == src || p[-1] == '\n')
                {
                  in_func = TRUE;
                  func_line = line;
                  cc = 1;
                }
            }
          depth++;
          p++;
        }
      else if (*p == '}')
        {
          if (depth > 0)
            depth--;
          if (depth == 0 && in_func)
            {
              if (cc > 20)
                {
                  g_printerr ("%s:%u: cyclomatic complexity %u exceeds limit 20\n",
                              path, func_line, cc);
                  (*fail_count)++;
                }
              else if (cc > 15)
                {
                  g_print ("WARNING: %s:%u: cyclomatic complexity %u (> 15)\n",
                           path, func_line, cc);
                  (*warn_count)++;
                }
              in_func = FALSE;
            }
          p++;
        }
      else if (in_func && ((p[0] == '&' && p[1] == '&') || (p[0] == '|' && p[1] == '|')))
        {
          cc++;
          p += 2;
        }
      else if (in_func && *p == '?')
        {
          cc++;
          p++;
        }
      else if (is_ident_char (*p))
        {
          const char *start = p;
          while (is_ident_char (*p))
            p++;
          if (in_func && is_complexity_keyword (start, (gsize) (p - start)))
            cc++;
        }
      else
        {
          p++;
        }
    }
}

static void
test_cyclomatic_complexity (void)
{
  g_autoptr (GPtrArray) sources = test_source_files (NUVASHALAUNCHER_SRC_DIR);
  guint warnings = 0;
  guint failures = 0;

  for (guint i = 0; i < sources->len; i++)
    scan_file_complexity (g_ptr_array_index (sources, i), &warnings, &failures);

  g_print ("ok - complexity audit: %u warning(s) (> 15), %u failure(s) (> 20)\n",
           warnings, failures);
  g_assert_cmpuint (failures, ==, 0);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/project/architecture", test_layer_boundaries_and_task_helpers);
  g_test_add_func ("/project/complexity", test_cyclomatic_complexity);
  return g_test_run ();
}
