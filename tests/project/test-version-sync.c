/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "config.h"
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
  char *text = g_strdup (NUVASHALAUNCHER_VERSION);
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
          /* Allow an unreleased draft section above the current meson.build version entry. */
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

static void
test_metainfo_xml (void)
{
  g_autofree char *version = read_version ();
  g_autofree char *changelog = read_repo_file ("CHANGELOG.md");
  g_autofree char *metainfo = read_repo_file (
    "data/desktop/io.github.nuvashalauncher.nuvashalauncher.metainfo.xml.in");
  g_autofree char *heading = g_strdup_printf ("## [%s] - ", version);
  const char *pos = strstr (changelog, heading);

  g_assert_nonnull (pos);
  pos += strlen (heading);
  g_assert_cmpuint (strlen (pos), >=, 10);
  g_autofree char *date = g_strndup (pos, 10);

  g_autofree char *expected_release =
    g_strdup_printf ("<release version=\"@VERSION@\" date=\"%s\">", date);
  if (strstr (metainfo, expected_release) == NULL)
    g_test_fail_printf ("metainfo.xml.in is missing %s", expected_release);

  if (strstr (metainfo, "<developer id=\"io.github.nuvashalauncher\">") == NULL)
    g_test_fail_printf ("metainfo.xml.in developer id does not match io.github.nuvashalauncher");
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);

  g_test_add_func ("/version-sync/changelog-md", test_changelog_md);
  g_test_add_func ("/version-sync/metainfo-xml", test_metainfo_xml);

  return g_test_run ();
}
