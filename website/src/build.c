/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE
#include "util/fs.h"
#include "render.h"

#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>

#define BUILD_MARKER ".nuvasha-website-build"
#define BUILD_MARKER_CONTENT "Nuvasha Launcher website build\n"

typedef enum {
  HOME,
  DOCS_HUB,
  CHANGELOG,
  MARKDOWN,
  MAN_PAGE,
  PACKAGING
} PageType;

typedef struct {
  const char *name;
  const char *title;
  const char *source;
  const char *description;
  PageType type;
} Page;

typedef struct {
  const char *title;
  const Page *pages;
  gsize count;
} DocGroup;

static const Page main_pages[] = {
  { "index", "Nuvasha Launcher - Minecraft launcher for Linux", "website/pages/index.html", NULL, HOME },
  { "docs", "Documentation", NULL, NULL, DOCS_HUB },
  { "changelog", "Changelog", "CHANGELOG.md", NULL, CHANGELOG },
};

static const Page user_docs[] = {
  { "docs-overview", "Getting Started", "docs/user/overview.md", "Install Nuvasha and start your first game.", MARKDOWN },
  { "docs-cli", "Command-line interface", "data/man/nuvashalauncher.1", "Command-line usage, available options, examples and exit codes.", MAN_PAGE },
  { "docs-reference", "Reference", "docs/user/reference.md", "Find your data and run commands from a terminal.", MARKDOWN },
  { "docs-troubleshooting", "Troubleshooting", "docs/user/troubleshooting.md", "Diagnose real launcher errors, find logs, and recover from sign-in, download, Java, instance, modpack and launch failures.", MARKDOWN },
};

static const Page technical_docs[] = {
  { "docs-architecture", "Architecture", "docs/development/architecture.md", "Explore the internal architecture, modules and application design.", MARKDOWN },
  { "docs-releasing", "Releasing", "docs/development/releasing.md", "Prepare, build, and publish a release.", MARKDOWN },
  { "docs-packaging", "Packaging", NULL, "Build and package Nuvasha for supported Linux distributions.", PACKAGING },
};

static const Page development_docs[] = {
  { "docs-development", "Development handbook", "docs/development/index.md", "How to work on the codebase: structure, features, modules, UI, conventions, errors and tests.", MARKDOWN },
  { "docs-development-structure", "Project structure", "docs/development/structure.md", "Where files live and how the source tree is organised.", MARKDOWN },
  { "docs-development-features", "Adding features", "docs/development/adding-features.md", "The end-to-end path from core API to UI, tests and documentation.", MARKDOWN },
  { "docs-development-core", "Core modules", "docs/development/core-modules.md", "Create core modules, error domains, GObjects and async APIs.", MARKDOWN },
  { "docs-development-ui", "UI components", "docs/development/ui-components.md", "Build GTK 4 / libadwaita dialogs, widgets and template resources.", MARKDOWN },
  { "docs-development-conventions", "Coding conventions", "docs/development/conventions.md", "GNOME C style, naming, ownership and memory management.", MARKDOWN },
  { "docs-development-errors", "Errors and async work", "docs/development/errors-async.md", "Map GErrors, show them to users and keep async callbacks safe.", MARKDOWN },
  { "docs-development-tests", "Writing tests", "docs/development/tests.md", "Add test binaries and fixtures and run them with the test runner.", MARKDOWN },
};

static const Page project_docs[] = {
  { "docs-contributing", "Contributing", "CONTRIBUTING.md", "Set up a development environment and learn how to contribute.", MARKDOWN },
  { "docs-security", "Security policy", "SECURITY.md", "Report security vulnerabilities and review supported versions.", MARKDOWN },
  { "docs-conduct", "Code of conduct", "CODE_OF_CONDUCT.md", "Community standards and contribution guidelines.", MARKDOWN },
};

static const DocGroup groups[] = {
  { "User documentation", user_docs, G_N_ELEMENTS (user_docs) },
  { "Technical documentation", technical_docs, G_N_ELEMENTS (technical_docs) },
  { "Development", development_docs, G_N_ELEMENTS (development_docs) },
  { "Project policies and community", project_docs, G_N_ELEMENTS (project_docs) },
};

static const struct {
  const char *source;
  const char *id;
} packaging[] = {
  { "packaging/flatpak/README.md", "flatpak" },
  { "packaging/debian/README.md", "debian" },
  { "packaging/rpm/README.md", "fedora" },
  { "packaging/arch/README.md", "arch" },
};

static const struct {
  const char *source;
  const char *target;
} assets[] = {
  { "website/resources/style.css", "style.css" },
  { "website/resources/site.js", "site.js" },
  { "website/resources/hero-light.webp", "assets/hero-light.webp" },
  { "website/resources/hero-dark.webp", "assets/hero-dark.webp" },
  { "website/resources/showcase-light.mp4", "assets/showcase-light.mp4" },
  { "website/resources/showcase-dark.mp4", "assets/showcase-dark.mp4" },
  { "website/resources/showcase-light.webp", "assets/showcase-light.webp" },
  { "website/resources/showcase-dark.webp", "assets/showcase-dark.webp" },
  { "data/icons/scalable/apps/io.github.nuvashalauncher.nuvashalauncher.svg", "assets/icon.svg" },
  { "data/desktop/screenshots", "assets/screenshots" },
};

static char *
read_source (const char *root, const char *source, GError **error)
{
  g_autofree char *path = g_build_filename (root, source, NULL);
  char *text = NULL;
  return g_file_get_contents (path, &text, NULL, error) ? text : NULL;
}

static gboolean
write_file (const char *out, const char *name, const char *text, GError **error)
{
  g_autofree char *path = g_build_filename (out, name, NULL);
  return g_file_set_contents (path, text, -1, error);
}

static GHashTable *
document_links (void)
{
  GHashTable *links = g_hash_table_new_full (g_str_hash, g_str_equal, NULL, g_free);
  for (gsize i = 0; i < G_N_ELEMENTS (groups); i++)
    for (gsize j = 0; j < groups[i].count; j++)
      {
        const Page *page = &groups[i].pages[j];
        if (page->source != NULL)
          g_hash_table_insert (links, (gpointer) page->source, g_strconcat (page->name, ".html", NULL));
      }
  for (gsize i = 0; i < G_N_ELEMENTS (packaging); i++)
    g_hash_table_insert (links, (gpointer) packaging[i].source,
                         g_strconcat ("docs-packaging.html#", packaging[i].id, NULL));
  g_hash_table_insert (links, (gpointer) "CHANGELOG.md", g_strdup ("changelog.html"));
  return links;
}

typedef struct {
  GHashTable *values;
  char *missing;
} Template;

static gboolean
replace_placeholder (const GMatchInfo *match, GString *out, gpointer data)
{
  Template *template = data;
  g_autofree char *key = g_match_info_fetch (match, 1);
  const char *value = g_hash_table_lookup (template->values, key);
  if (value == NULL)
    {
      template->missing = g_steal_pointer (&key);
      return TRUE;
    }
  g_string_append (out, value);
  return FALSE;
}

static char *
expand_template (const char *source, GHashTable *values, const char *name, GError **error)
{
  g_autoptr (GRegex) placeholder = g_regex_new ("\\{\\{([A-Za-z0-9_]+)\\}\\}", 0, 0, NULL);
  Template template = { .values = values };
  g_autofree char *html = g_regex_replace_eval (placeholder, source, -1, 0, 0,
                                               replace_placeholder, &template, error);
  g_autofree char *missing = template.missing;
  if (missing != NULL)
    {
      g_set_error (error, G_MARKUP_ERROR, G_MARKUP_ERROR_INVALID_CONTENT,
                   "Unreplaced placeholder in %s: %s", name, missing);
      return NULL;
    }
  return g_steal_pointer (&html);
}

static char *
release_notes_url (const char *root, const char *version, GError **error)
{
  g_autofree char *changelog = read_source (root, "CHANGELOG.md", error);
  if (changelog == NULL)
    return NULL;

  g_autofree char *heading_prefix = g_strdup_printf ("## [%s]", version);
  g_auto (GStrv) lines = g_strsplit (changelog, "\n", -1);
  for (guint i = 0; lines[i] != NULL; i++)
    if (g_str_has_prefix (lines[i], heading_prefix))
      {
        g_autofree char *slug = website_heading_slug (lines[i] + 3);
        return g_strconcat ("changelog.html#", slug, NULL);
      }

  return g_strdup ("changelog.html");
}

static char *
render_home (const char *root, const Page *page, const char *version, GError **error)
{
  g_autofree char *overview = read_source (root, "docs/user/overview.md", error);
  if (overview == NULL)
    return NULL;

  g_autoptr (GRegex) section_pattern = g_regex_new (
    "^## Installation[ \\t]*\\R(.*?)(?=^## |\\z)", G_REGEX_MULTILINE | G_REGEX_DOTALL | G_REGEX_NEWLINE_ANYCRLF, 0, NULL);
  g_autoptr (GMatchInfo) section_match = NULL;
  if (!g_regex_match (section_pattern, overview, 0, &section_match))
    {
      g_set_error_literal (error, G_MARKUP_ERROR, G_MARKUP_ERROR_INVALID_CONTENT,
                           "docs/user/overview.md has no Installation section");
      return NULL;
    }

  g_autofree char *section = g_match_info_fetch (section_match, 1);
  g_autoptr (GRegex) commands = g_regex_new (
    "^### ([^\\r\\n]+)\\R(?:[ \\t]*\\R)*^```sh[ \\t]*\\R(.*?)^```[ \\t]*$",
    G_REGEX_MULTILINE | G_REGEX_DOTALL | G_REGEX_NEWLINE_ANYCRLF, 0, NULL);
  g_autoptr (GHashTable) values = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);
  g_autoptr (GMatchInfo) match = NULL;
  g_regex_match (commands, section, 0, &match);
  for (; g_match_info_matches (match); g_match_info_next (match, NULL))
    {
      g_autofree char *name = g_match_info_fetch (match, 1);
      g_autofree char *platform = g_ascii_strup (g_strstrip (name), -1);
      g_autofree char *raw_code = g_match_info_fetch (match, 2);
      g_autoptr (GString) code = g_string_new (raw_code);
      g_string_replace (code, "\r\n", "\n", 0);
      while (code->len > 0 && code->str[code->len - 1] == '\n')
        g_string_truncate (code, code->len - 1);
      if (code->len == 0)
        continue;

      g_autofree char *key = g_strconcat ("INSTALL_", platform, NULL);
      if (g_hash_table_contains (values, key))
        {
          g_set_error (error, G_MARKUP_ERROR, G_MARKUP_ERROR_INVALID_CONTENT,
                       "docs/user/overview.md contains duplicate installation instructions for %s", name);
          return NULL;
        }
      g_hash_table_insert (values, g_steal_pointer (&key), g_markup_escape_text (code->str, -1));
    }

  g_autofree char *notes = release_notes_url (root, version, error);
  if (notes == NULL)
    return NULL;

  g_hash_table_insert (values, g_strdup ("VERSION"), g_markup_escape_text (version, -1));
  g_hash_table_insert (values, g_strdup ("RELEASE_NOTES_URL"), g_steal_pointer (&notes));
  g_autofree char *html = read_source (root, page->source, error);
  return html != NULL ? expand_template (html, values, page->source, error) : NULL;
}

static void
render_doc_groups (GString *out, const Page *active)
{
  for (gsize i = 0; i < G_N_ELEMENTS (groups); i++)
    {
      const DocGroup *group = &groups[i];
      g_autofree char *group_title = g_markup_escape_text (group->title, -1);
      if (active == NULL)
        g_string_append_printf (out, "<section class=\"docs-section\"><h2>%s</h2>"
                                "<div class=\"docs-cards\">\n", group_title);
      else
        g_string_append_printf (out, "<div class=\"docs-group\"><div class=\"docs-group-title\">"
                                "%s</div><ul>\n", group_title);

      for (gsize j = 0; j < group->count; j++)
        {
          const Page *page = &group->pages[j];
          g_autofree char *title = g_markup_escape_text (page->title, -1);
          if (active == NULL)
            {
              g_autofree char *description = g_markup_escape_text (page->description, -1);
              g_string_append_printf (out, "<a class=\"docs-card\" href=\"%s.html\">"
                                      "<h3>%s</h3><p>%s</p></a>\n",
                                      page->name, title, description);
            }
          else
            g_string_append_printf (out, "<li><a href=\"%s.html\"%s>%s</a></li>\n",
                                    page->name, page == active ? " class=\"active\" aria-current=\"page\"" : "",
                                    title);
        }

      g_string_append (out, active == NULL ? "</div></section>\n" : "</ul></div>\n");
    }
}

static char *
render_docs_hub (void)
{
  g_autoptr (GString) html = g_string_new (
    "<section class=\"docs-hub\"><h1>Documentation</h1>"
    "<p class=\"docs-intro\">Practical instructions for using Nuvasha Launcher, "
    "plus the technical documentation behind it.</p>\n");
  render_doc_groups (html, NULL);
  g_string_append (html, "</section>\n");
  return g_string_free (g_steal_pointer (&html), FALSE);
}

static char *
render_packaging (const char *root, GHashTable *links, GError **error)
{
  g_autoptr (GString) html = g_string_new ("<h1 id=\"packaging\">Packaging</h1>\n");
  for (gsize i = 0; i < G_N_ELEMENTS (packaging); i++)
    {
      g_autofree char *path = g_build_filename (root, packaging[i].source, NULL);
      g_autofree char *guide = website_render_markdown (root, path, links,
                                                        packaging[i].id, WEBSITE_TOC_NONE, error);
      if (guide == NULL)
        return NULL;
      g_string_append_printf (html, "<section id=\"%s\">\n%s\n</section>\n",
                              packaging[i].id, guide);
    }
  return website_add_toc (html->str, FALSE, FALSE, error);
}

static char *
render_body (const char *root, const Page *page, const char *version,
             GHashTable *links, GError **error)
{
  if (page->type == HOME)
    return render_home (root, page, version, error);
  if (page->type == DOCS_HUB)
    return render_docs_hub ();

  g_autofree char *path = page->source != NULL ? g_build_filename (root, page->source, NULL) : NULL;
  g_autofree char *content = NULL;
  if (page->type == PACKAGING)
    content = render_packaging (root, links, error);
  else if (page->type == MAN_PAGE)
    content = website_render_man (path, error);
  else
    content = website_render_markdown (root, path, links, NULL,
                                       page->type == CHANGELOG ? WEBSITE_TOC_CHANGELOG
                                                               : WEBSITE_TOC_SECTIONS, error);

  if (content == NULL)
    return NULL;
  if (page->type == CHANGELOG)
    return g_strdup_printf ("<div class=\"prose\">\n%s\n</div>\n", content);

  g_autoptr (GString) html = g_string_new (
    "<div class=\"docs-layout\"><aside class=\"docs-nav\" aria-label=\"Documentation\">\n"
    "<details id=\"docs-navigation\" open><summary>Documentation navigation</summary>\n");
  render_doc_groups (html, page);
  g_string_append_printf (html, "</details></aside><article class=\"docs-body prose\">\n%s\n</article></div>\n",
                          content);
  return g_string_free (g_steal_pointer (&html), FALSE);
}

static gboolean
write_page (const char *root, const char *out, const Page *page, const char *template,
            const char *version, GHashTable *links, GError **error)
{
  g_autofree char *body = render_body (root, page, version, links, error);
  if (body == NULL)
    return FALSE;

  g_autofree char *name = g_strconcat (page->name, ".html", NULL);
  g_autofree char *title = g_markup_escape_text (page->title, -1);
  g_autofree char *full_title = page->type == HOME ? g_strdup (title)
                                                   : g_strconcat (title, " - Nuvasha Launcher", NULL);
  const char *active = " class=\"active\"";
  g_autoptr (GHashTable) values = g_hash_table_new (g_str_hash, g_str_equal);
  g_hash_table_insert (values, "TITLE", full_title);
  g_hash_table_insert (values, "CONTENT", body);
  g_autofree char *escaped_version = g_markup_escape_text (version, -1);
  g_hash_table_insert (values, "VERSION", escaped_version);
  g_hash_table_insert (values, "ACTIVE_index", (gpointer) (page->type == HOME ? active : ""));
  g_hash_table_insert (values, "ACTIVE_changelog", (gpointer) (page->type == CHANGELOG ? active : ""));
  g_hash_table_insert (values, "ACTIVE_docs", (gpointer) (page->type != HOME &&
                                                         page->type != CHANGELOG ? active : ""));
  g_autofree char *html = expand_template (template, values, name, error);
  return html != NULL && write_file (out, name, html, error);
}

static gboolean
build_site (const char *root, const char *out, gsize *count, GError **error)
{
  g_autofree char *template = read_source (root, "website/templates/template.html", error);
  if (template == NULL)
    return FALSE;
  g_autofree char *version = read_source (root, "VERSION", error);
  if (version == NULL)
    return FALSE;
  g_strstrip (version);
  g_autoptr (GHashTable) links = document_links ();

  for (gsize i = 0; i < G_N_ELEMENTS (main_pages); i++)
    {
      if (!write_page (root, out, &main_pages[i], template, version, links, error))
        return FALSE;
      (*count)++;
    }
  for (gsize i = 0; i < G_N_ELEMENTS (groups); i++)
    for (gsize j = 0; j < groups[i].count; j++)
      {
        if (!write_page (root, out, &groups[i].pages[j], template, version, links, error))
          return FALSE;
        (*count)++;
      }

  g_autofree char *asset_dir = g_build_filename (out, "assets", NULL);
  if (!nuvashalauncher_fs_make_directory (asset_dir, 0755, error))
    return FALSE;
  for (gsize i = 0; i < G_N_ELEMENTS (assets); i++)
    {
      g_autoptr (GFile) source = g_file_new_build_filename (root, assets[i].source, NULL);
      g_autoptr (GFile) target = g_file_new_build_filename (out, assets[i].target, NULL);
      if (!nuvashalauncher_fs_copy_tree (source, target, NULL, error))
        return FALSE;
    }

  return write_file (out, ".nojekyll", "", error) &&
         write_file (out, BUILD_MARKER, BUILD_MARKER_CONTENT, error);
}

/* Publish the entire tree at once. A failed render or rename leaves the
 * previous output in place, and cleanup only touches the private stage. */
static gboolean
check_output (const char *out, gboolean *exists, GError **error)
{
  struct stat info;
  if (g_lstat (out, &info) == -1)
    {
      int saved_errno = errno;
      if (saved_errno == ENOENT)
        {
          *exists = FALSE;
          return TRUE;
        }
      g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (saved_errno),
                   "Cannot inspect %s: %s", out, g_strerror (saved_errno));
      return FALSE;
    }

  if (!S_ISDIR (info.st_mode))
    {
      g_set_error (error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                   "Refusing to replace a non-directory or symlink: %s", out);
      return FALSE;
    }

  g_autoptr (GDir) directory = g_dir_open (out, 0, error);
  if (directory == NULL)
    return FALSE;
  *exists = TRUE;
  if (g_dir_read_name (directory) == NULL)
    return TRUE;

  g_autofree char *marker = g_build_filename (out, BUILD_MARKER, NULL);
  g_autofree char *contents = NULL;
  gsize length;
  if (g_lstat (marker, &info) == 0 && S_ISREG (info.st_mode) &&
      info.st_size == sizeof (BUILD_MARKER_CONTENT) - 1 &&
      g_file_get_contents (marker, &contents, &length, NULL) &&
      length == sizeof (BUILD_MARKER_CONTENT) - 1 &&
      memcmp (contents, BUILD_MARKER_CONTENT, length) == 0)
    return TRUE;

  g_set_error (error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
               "Refusing to replace an unrecognized output directory: %s", out);
  return FALSE;
}

static gboolean
run_build (const char *root, const char *destination, GError **error)
{
  g_autofree char *absolute = g_canonicalize_filename (destination, NULL);
  g_autofree char *parent = g_path_get_dirname (absolute);
  g_autofree char *name = g_path_get_basename (absolute);
  if (!nuvashalauncher_fs_make_directory (parent, 0755, error))
    return FALSE;

  g_autofree char *resolved_parent = realpath (parent, NULL);
  if (resolved_parent == NULL)
    {
      int saved_errno = errno;
      g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (saved_errno),
                   "Cannot resolve %s: %s", parent, g_strerror (saved_errno));
      return FALSE;
    }

  g_autofree char *out = g_build_filename (resolved_parent, name, NULL);
  g_autofree char *website = g_build_filename (root, "website", NULL);
  g_autoptr (GFile) root_file = g_file_new_for_path (root);
  g_autoptr (GFile) out_file = g_file_new_for_path (out);
  if (g_file_equal (root_file, out_file) || g_file_has_prefix (root_file, out_file) ||
      g_str_equal (out, website))
    {
      g_set_error (error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                   "Refusing to build over repository sources: %s", out);
      return FALSE;
    }

  gboolean exists;
  if (!check_output (out, &exists, error))
    return FALSE;
  g_autofree char *temporary = nuvashalauncher_fs_make_temporary_directory (
    resolved_parent, ".nuvasha-website-XXXXXX", error);
  if (temporary == NULL)
    return FALSE;
  g_autofree char *stage = g_build_filename (temporary, "site", NULL);
  gsize count = 0;

  gboolean success = nuvashalauncher_fs_make_directory (stage, 0755, error) &&
                     build_site (root, stage, &count, error) &&
                     check_output (out, &exists, error);
  if (success && renameat2 (AT_FDCWD, stage, AT_FDCWD, out,
                            exists ? RENAME_EXCHANGE : RENAME_NOREPLACE) != 0)
    {
      int saved_errno = errno;
      g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (saved_errno),
                   "Cannot publish %s: %s", out, g_strerror (saved_errno));
      success = FALSE;
    }
  nuvashalauncher_fs_remove_tree (temporary);
  if (success)
    g_print ("Built %" G_GSIZE_FORMAT " pages into %s\n", count, out);
  return success;
}

int
main (int argc, char **argv)
{
  if (argc > 2 || (argc == 2 && g_str_has_prefix (argv[1], "-")))
    {
      g_printerr ("Usage: %s [output-directory]\n", argv[0]);
      return argc == 2 && g_str_equal (argv[1], "--help") ? EXIT_SUCCESS : EXIT_FAILURE;
    }

  g_autofree char *root = realpath (WEBSITE_SOURCE_ROOT, NULL);
  if (root == NULL)
    {
      g_printerr ("Cannot resolve repository root %s: %s\n",
                  WEBSITE_SOURCE_ROOT, g_strerror (errno));
      return EXIT_FAILURE;
    }

  g_autofree char *default_out = g_build_filename (root, "website", "build", NULL);
  g_autoptr (GError) error = NULL;
  if (!run_build (root, argc == 2 ? argv[1] : default_out, &error))
    {
      g_printerr ("%s\n", error->message);
      return EXIT_FAILURE;
    }
  return EXIT_SUCCESS;
}
