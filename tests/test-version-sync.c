/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Verifies that every file in the repository naming the current launcher
 * version stays in sync with the root VERSION file. */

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
test_security_md (void)
{
  g_autofree char *version = read_version ();
  g_autofree char *text = read_repo_file ("SECURITY.md");
  g_autofree char *exact = g_strdup_printf ("| `%s` (latest) | Yes |", version);
  g_autofree char *branch = g_strdup_printf ("| `%s.x` (latest) | Yes |", version);

  if (strstr (text, exact) == NULL && strstr (text, branch) == NULL)
    g_test_fail_printf ("SECURITY.md does not list %s (or %s.x) as latest supported version",
                        version, version);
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
    "data/com.github.NuvashaLauncher.NuvashaLauncher.metainfo.xml");
  g_autofree char *expected = g_strdup_printf ("<release version=\"%s\"", version);
  const char *first = strstr (text, "<release ");

  g_assert_nonnull (first);
  if (!g_str_has_prefix (first, expected))
    g_test_fail_printf ("AppStream metainfo first <release> does not match \"%s\"", expected);
}

static void
test_rpm_spec (void)
{
  g_autofree char *version = read_version ();
  g_autofree char *text = read_repo_file ("packaging/rpm/nuvashalauncher.spec");
  g_autofree char *fallback = g_strdup_printf ("%%{!?_version:%s}", version);
  g_autofree char *changelog_ver = g_strdup_printf (" - %s-", version);
  const char *changelog = strstr (text, "\n%changelog\n");

  if (strstr (text, fallback) == NULL)
    g_test_fail_printf ("packaging/rpm/nuvashalauncher.spec fallback version does not contain \"%s\"",
                        fallback);

  g_assert_nonnull (changelog);
  changelog += strlen ("\n%changelog\n");
  const char *line_end = strchr (changelog, '\n');
  g_autofree char *first_entry = line_end != NULL
    ? g_strndup (changelog, (gsize) (line_end - changelog))
    : g_strdup (changelog);

  if (strstr (first_entry, changelog_ver) == NULL)
    g_test_fail_printf ("packaging/rpm/nuvashalauncher.spec top %%changelog entry \"%s\" does not match \"%s\"",
                        first_entry, changelog_ver);
}

static void
test_debian_changelog (void)
{
  g_autofree char *version = read_version ();
  g_autofree char *text = read_repo_file ("packaging/debian/changelog");
  g_autofree char *expected = g_strdup_printf ("nuvashalauncher (%s-", version);

  if (!g_str_has_prefix (text, expected))
    g_test_fail_printf ("packaging/debian/changelog top entry does not start with \"%s\"",
                        expected);
}

static void
test_arch_pkgbuild (void)
{
  g_autofree char *version = read_version ();
  g_autofree char *text = read_repo_file ("packaging/arch/PKGBUILD");
  g_autofree char *expected = g_strdup_printf ("pkgver=${_pkgver:-%s}", version);

  if (strstr (text, expected) == NULL)
    g_test_fail_printf ("packaging/arch/PKGBUILD does not contain \"%s\"", expected);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);

  g_test_add_func ("/version-sync/security-md", test_security_md);
  g_test_add_func ("/version-sync/changelog-md", test_changelog_md);
  g_test_add_func ("/version-sync/metainfo-xml", test_metainfo_xml);
  g_test_add_func ("/version-sync/rpm-spec", test_rpm_spec);
  g_test_add_func ("/version-sync/debian-changelog", test_debian_changelog);
  g_test_add_func ("/version-sync/arch-pkgbuild", test_arch_pkgbuild);

  return g_test_run ();
}
