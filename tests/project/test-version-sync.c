/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include <glib.h>

static char *
repo_root (void)
{
  return g_path_get_dirname (NUVASHALAUNCHER_SRC_DIR);
}

static char *
read_repo_file (const char *relpath)
{
  g_autofree char *root = repo_root ();
  g_autofree char *path = g_build_filename (root, relpath, NULL);
  g_autoptr (GError) error = NULL;
  char *contents = NULL;

  g_assert_true (g_file_get_contents (path, &contents, NULL, &error));
  g_assert_no_error (error);
  g_assert_nonnull (contents);
  return contents;
}

static char *
read_version (void)
{
  char *text = read_repo_file ("VERSION");
  g_strstrip (text);
  g_assert_cmpstr (text, !=, "");
  return text;
}

static void
test_changelog_md (void)
{
  g_autofree char *version = read_version ();
  g_autofree char *text = read_repo_file ("CHANGELOG.md");
  g_autofree char *expected = g_strdup_printf ("## [%s]", version);
  g_auto (GStrv) lines = g_strsplit (text, "\n", -1);

  for (guint i = 0; lines[i] != NULL; i++)
    {
      if (g_str_has_prefix (lines[i], "## ["))
        {
          /* Allow an unreleased draft section above the current VERSION entry. */
          if (strstr (lines[i], "Unreleased") != NULL)
            continue;
          if (!g_str_has_prefix (lines[i], expected))
            g_test_fail_printf ("CHANGELOG.md top release is \"%s\", expected prefix \"%s\"",
                                lines[i], expected);
          return;
        }
    }

  g_test_fail_printf ("CHANGELOG.md has no release heading matching \"%s\"", expected);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);

  g_test_add_func ("/version-sync/changelog-md", test_changelog_md);

  return g_test_run ();
}
