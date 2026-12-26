/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Verify that every non-hidden CLI option in src/cli/cli.c is documented in
 * both the man page (data/man/nuvashalauncher.1) and Bash completion
 * (data/completions/nuvashalauncher.bash). */

#include <glib.h>
#include <string.h>

static char *
unescape_roff_hyphens (const char *text)
{
  GString *out = g_string_sized_new (strlen (text));

  for (const char *p = text; *p != '\0'; p++)
    {
      if (p[0] == '\\' && p[1] == '-')
        {
          g_string_append_c (out, '-');
          p++;
        }
      else
        {
          g_string_append_c (out, *p);
        }
    }
  return g_string_free (out, FALSE);
}

static gboolean
contains_long_option (const char *haystack, const char *option_name)
{
  g_autofree char *needle = g_strdup_printf ("--%s", option_name);
  gsize needle_len = strlen (needle);
  const char *p = haystack;

  while ((p = strstr (p, needle)) != NULL)
    {
      char after = p[needle_len];
      gboolean boundary_before = (p == haystack) ||
        !(g_ascii_isalnum (p[-1]) || p[-1] == '-' || p[-1] == '_');
      gboolean boundary_after =
        !(g_ascii_isalnum (after) || after == '-' || after == '_');

      if (boundary_before && boundary_after)
        return TRUE;
      p += needle_len;
    }
  return FALSE;
}

static void
test_cli_options_match_man_and_completion (void)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *cli_path = g_build_filename (NUVASHALAUNCHER_SRC_DIR, "cli", "cli.c", NULL);
  g_autofree char *man_path = g_build_filename (NUVASHALAUNCHER_SOURCE_DATA_DIR, "man", "nuvashalauncher.1", NULL);
  g_autofree char *comp_path = g_build_filename (NUVASHALAUNCHER_SOURCE_DATA_DIR, "completions", "nuvashalauncher.bash", NULL);
  g_autofree char *cli_src = NULL;
  g_autofree char *man_raw = NULL;
  g_autofree char *man_text = NULL;
  g_autofree char *comp_text = NULL;

  g_assert_true (g_file_get_contents (cli_path, &cli_src, NULL, &error));
  g_assert_no_error (error);
  g_assert_true (g_file_get_contents (man_path, &man_raw, NULL, &error));
  g_assert_no_error (error);
  g_assert_true (g_file_get_contents (comp_path, &comp_text, NULL, &error));
  g_assert_no_error (error);

  man_text = unescape_roff_hyphens (man_raw);

  const char *table_start = strstr (cli_src, "cli_option_templates[]");
  g_assert_nonnull (table_start);
  const char *table_end = strstr (table_start, "};");
  g_assert_nonnull (table_end);

  g_autofree char *table = g_strndup (table_start, (gsize) (table_end - table_start));
  g_autoptr (GRegex) entry_re = g_regex_new (
    "\\{\\s*\"([a-z0-9-]+)\"\\s*,[^,]+,\\s*([^,]+),",
    0, 0, &error);
  g_assert_no_error (error);

  g_autoptr (GMatchInfo) match = NULL;
  guint checked = 0;

  g_regex_match (entry_re, table, 0, &match);
  while (g_match_info_matches (match))
    {
      g_autofree char *opt_name = g_match_info_fetch (match, 1);
      g_autofree char *flags = g_match_info_fetch (match, 2);

      if (strstr (flags, "G_OPTION_FLAG_HIDDEN") == NULL)
        {
          if (!contains_long_option (man_text, opt_name))
            g_test_fail_printf ("CLI option --%s is missing from data/man/nuvashalauncher.1",
                                opt_name);
          if (!contains_long_option (comp_text, opt_name))
            g_test_fail_printf ("CLI option --%s is missing from data/completions/nuvashalauncher.bash",
                                opt_name);
          checked++;
        }

      g_match_info_next (match, NULL);
    }

  g_assert_cmpuint (checked, >=, 20);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/project/cli-docs-sync", test_cli_options_match_man_and_completion);
  return g_test_run ();
}
