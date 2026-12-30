/* SPDX-License-Identifier: GPL-3.0-only */
#include "render.h"
#include "util/fs.h"
#include <string.h>

static void
test_page_references (void)
{
  static const struct {
    const char *body;
    const char *problem;
  } cases[] = {
    { "<a id='ok' href='#%6Fk'>Link</a>", NULL },
    { "<source srcset='index.html 1x, index.html?v=1 2x'>", NULL },
    { "<img srcset='index.html 1x, missing.png 2x'>", "missing.png" },
    { "<source srcset='missing-dark.webp'>", "missing-dark.webp" },
    { "<video poster='missing.webp'></video>", "missing.webp" },
    { "<video data-dark-src='dark.mp4'></video>", "dark.mp4" },
    { "<video data-light-src='light.mp4'></video>", "light.mp4" },
    { "<video data-dark-poster='dark.webp'></video>", "dark.webp" },
    { "<video data-light-poster='light.webp'></video>", "light.webp" },
    { "<p id='same'></p><p id='same'></p>", "duplicate HTML id" },
    { "<a href='#%zz'>Link</a>", "invalid URL fragment" },
    { "<a href='#missing'>Link</a>", "missing section" },
  };
  g_autofree char *dir = g_dir_make_tmp ("nuvasha-site-XXXXXX", NULL);
  g_assert_nonnull (dir);
  g_autofree char *page = g_build_filename (dir, "index.html", NULL);

  for (gsize i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      g_autoptr (GError) error = NULL;
      g_autofree char *html = g_strdup_printf ("<!doctype html><html><body>%s</body></html>",
                                              cases[i].body);
      g_test_message ("%s", cases[i].body);
      g_assert_true (g_file_set_contents (page, html, -1, &error));
      gboolean valid = website_validate_site (dir, &error);
      if (cases[i].problem == NULL)
        {
          g_assert_no_error (error);
          g_assert_true (valid);
        }
      else
        {
          g_assert_false (valid);
          g_assert_error (error, G_MARKUP_ERROR, G_MARKUP_ERROR_INVALID_CONTENT);
          g_assert_nonnull (strstr (error->message, cases[i].problem));
        }
    }
  nuvashalauncher_fs_remove_tree (dir);
}

static void
test_missing_schema (void)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *dir = g_dir_make_tmp ("nuvasha-help-XXXXXX", NULL);
  g_assert_nonnull (dir);
  g_autofree char *pages = g_build_filename (dir, "help", "pages", NULL);
  g_autofree char *topics = g_build_filename (dir, "help", "C", NULL);
  g_autofree char *missing = g_build_filename (dir, "missing.rng", NULL);
  g_assert_true (nuvashalauncher_fs_make_directory (topics, 0755, &error));
  g_assert_true (g_file_set_contents (pages, "", -1, &error));
  g_setenv ("MALLARD_SCHEMA", missing, TRUE);
  g_assert_false (website_build_help (dir, dir, NULL, NULL, &error));
  g_assert_error (error, G_MARKUP_ERROR, G_MARKUP_ERROR_INVALID_CONTENT);
  g_assert_nonnull (strstr (error->message, missing));
  nuvashalauncher_fs_remove_tree (dir);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/website/missing-schema", test_missing_schema);
  g_test_add_func ("/website/page-references", test_page_references);
  return g_test_run ();
}
