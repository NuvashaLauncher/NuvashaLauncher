/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* The root VERSION file is the only place the version number is written.
 * The build, the CLI, and the DEB/RPM/Arch packaging all read it from there.
 * Only the two files that hold per-release notes still name a version, so
 * this checks that their newest entry matches VERSION. */

#include <glib.h>
#include <string.h>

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
          if (!g_str_has_prefix (lines[i], expected))
            g_test_fail_printf ("CHANGELOG.md top release is \"%s\", expected prefix \"%s\"",
                                lines[i], expected);
          return;
        }
    }

  g_test_fail_printf ("CHANGELOG.md has no release heading matching \"%s\"", expected);
}

static void
test_metainfo_xml (void)
{
  g_autofree char *version = read_version ();
  g_autofree char *text = read_repo_file (
    "data/com.github.NuvashaLauncher.NuvashaLauncher.metainfo.xml.in");
  g_autofree char *expected = g_strdup_printf ("<release version=\"%s\"", version);
  const char *first = strstr (text, "<release ");

  g_assert_nonnull (first);
  if (!g_str_has_prefix (first, expected))
    g_test_fail_printf ("AppStream metainfo first <release> does not match \"%s\"", expected);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);

  g_test_add_func ("/version-sync/changelog-md", test_changelog_md);
  g_test_add_func ("/version-sync/metainfo-xml", test_metainfo_xml);

  return g_test_run ();
}
