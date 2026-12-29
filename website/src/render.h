/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef WEBSITE_RENDER_H
#define WEBSITE_RENDER_H

#include <glib.h>

#define WEBSITE_REPO_URL "https://github.com/NuvashaLauncher/NuvashaLauncher"

typedef enum {
  WEBSITE_TOC_NONE,
  WEBSITE_TOC_SECTIONS,
  WEBSITE_TOC_CHANGELOG
} WebsiteToc;

typedef char *(*WebsiteHelpPageWrapper) (const char *title,
                                         const char *article_html,
                                         gpointer user_data,
                                         GError **error);

char *website_heading_slug (const char *text);
char *website_render_markdown (const char *root, const char *source,
                               GHashTable *doc_links, const char *prefix,
                               WebsiteToc toc, GError **error);
char *website_render_man (const char *path, GError **error);
char *website_add_toc (const char *html, gboolean assign_ids,
                       gboolean sections_only, GError **error);
gboolean website_build_help (const char *root, const char *out,
                             WebsiteHelpPageWrapper wrap_page,
                             gpointer user_data,
                             gsize *help_count, GError **error);
gboolean website_validate_site (const char *site_dir, GError **error);

#endif
