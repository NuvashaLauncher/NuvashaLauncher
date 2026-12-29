/* SPDX-License-Identifier: GPL-3.0-only */
#include "render.h"

#include <gio/gio.h>
#include <libxml/HTMLparser.h>
#include <libxml/HTMLtree.h>
#include <md4c-html.h>

G_DEFINE_AUTOPTR_CLEANUP_FUNC (xmlDoc, xmlFreeDoc)
G_DEFINE_AUTOPTR_CLEANUP_FUNC (xmlBuffer, xmlBufferFree)
G_DEFINE_AUTOPTR_CLEANUP_FUNC (xmlChar, xmlFree)

typedef struct {
  const char *root;
  const char *source;
  const char *prefix;
  GHashTable *doc_links;
  GHashTable *used_ids;
  GPtrArray *headings;
  xmlNode *title;
  gboolean assign_ids;
  gboolean toc_sections_only;
  gboolean changelog_toc;
} Document;

static gboolean
is_element (const xmlNode *node, const char *name)
{
  return node->type == XML_ELEMENT_NODE && xmlStrEqual (node->name, BAD_CAST name);
}

static unsigned
heading_level (const xmlNode *node)
{
  const xmlChar *name = node->name;
  if (node->type == XML_ELEMENT_NODE && name[0] == 'h' &&
      name[1] >= '1' && name[1] <= '6' && name[2] == '\0')
    return (unsigned) (name[1] - '0');
  return 0;
}

char *
website_heading_slug (const char *text)
{
  g_autofree char *normalized = g_utf8_normalize (text, -1, G_NORMALIZE_NFKD);
  g_autoptr (GString) slug = g_string_new (NULL);
  gboolean space = FALSE;

  /* Keep the existing public anchors, including underscores in code names. */
  for (const char *p = normalized; *p != '\0'; p++)
    {
      if (g_ascii_isspace (*p) || *p == '-')
        {
          space = slug->len > 0;
          continue;
        }
      if (!g_ascii_isalnum (*p) && *p != '_')
        continue;
      if (space)
        g_string_append_c (slug, '-');
      g_string_append_c (slug, g_ascii_tolower (*p));
      space = FALSE;
    }

  return slug->len == 0 ? g_strdup ("section") : g_string_free (g_steal_pointer (&slug), FALSE);
}

static void
set_heading_id (Document *document, xmlNode *node)
{
  g_autoptr (xmlChar) label = xmlNodeGetContent (node);
  g_autoptr (xmlChar) explicit_id = xmlGetProp (node, BAD_CAST "id");
  /* Keep bookmarks from the original bracketed release headings. */
  const char *text = (const char *) label;
  if (document->changelog_toc && g_str_has_prefix (text, "Version "))
    text += strlen ("Version ");
  g_autofree char *slug = explicit_id ? g_strdup ((const char *) explicit_id)
                                      : website_heading_slug (text);
  g_autofree char *base = NULL;
  if (document->prefix != NULL)
    {
      g_autofree char *prefix = g_strconcat (document->prefix, "-", NULL);
      if (!g_str_has_prefix (slug, prefix))
        base = g_strconcat (prefix, slug, NULL);
    }
  if (base == NULL)
    base = g_strdup (slug);

  g_autofree char *id = g_strdup (base);
  for (unsigned suffix = 1; g_hash_table_contains (document->used_ids, id); suffix++)
    {
      g_free (id);
      id = g_strdup_printf ("%s_%u", base, suffix);
    }
  g_hash_table_add (document->used_ids, g_strdup (id));
  xmlSetProp (node, BAD_CAST "id", BAD_CAST id);
}

static char *
packaging_anchor (const char *prefix, const char *anchor)
{
  if (anchor == NULL || *anchor == '\0')
    return g_strdup (prefix);

  g_autofree char *start = g_strconcat (prefix, "-", NULL);
  return g_str_has_prefix (anchor, start) ? g_strdup (anchor) : g_strconcat (start, anchor, NULL);
}

static void
rewrite_url (Document *document, xmlNode *node, const char *attribute)
{
  g_autoptr (xmlChar) value = xmlGetProp (node, BAD_CAST attribute);
  const char *url = (const char *) value;
  if (url == NULL || *url == '\0' || *url == '/' || g_uri_peek_scheme (url) != NULL)
    return;

  if (*url == '#')
    {
      if (document->prefix != NULL && url[1] != '\0')
        {
          g_autofree char *anchor = packaging_anchor (document->prefix, url + 1);
          g_autofree char *target = g_strconcat ("#", anchor, NULL);
          xmlSetProp (node, BAD_CAST attribute, BAD_CAST target);
        }
      return;
    }

  const char *suffix = url + strcspn (url, "?#");
  g_autofree char *file = g_strndup (url, (gsize) (suffix - url));
  g_autofree char *decoded_file = g_uri_unescape_string (file, NULL);
  if (decoded_file == NULL || *decoded_file == '\0')
    return;

  g_autofree char *directory = g_path_get_dirname (document->source);
  g_autofree char *absolute = g_canonicalize_filename (decoded_file, directory);
  g_autoptr (GFile) root = g_file_new_for_path (document->root);
  g_autoptr (GFile) target = g_file_new_for_path (absolute);
  g_autofree char *relative = g_file_get_relative_path (root, target);
  if (relative == NULL)
    return;

  gboolean is_link = g_str_equal (attribute, "href");
  const char *doc = is_link ? g_hash_table_lookup (document->doc_links, relative) : NULL;
  g_autofree char *rewritten = NULL;

  if (!is_link &&
      g_str_equal (relative,
                   "data/icons/scalable/apps/io.github.nuvashalauncher.nuvashalauncher.svg"))
    {
      rewritten = g_strconcat ("assets/icon.svg", suffix, NULL);
    }
  else if (doc == NULL)
    {
      g_autofree char *encoded = g_uri_escape_string (relative, "/", TRUE);
      const char *base = is_link ? WEBSITE_REPO_URL "/blob/main/"
                                 : "https://raw.githubusercontent.com/NuvashaLauncher/NuvashaLauncher/main/";
      rewritten = g_strconcat (base, encoded, suffix, NULL);
    }
  else
    {
      const char *prefix = strchr (doc, '#');
      if (prefix == NULL)
        rewritten = g_strconcat (doc, suffix, NULL);
      else
        {
          const char *fragment = strchr (suffix, '#');
          g_autofree char *anchor = packaging_anchor (prefix + 1, fragment ? fragment + 1 : NULL);
          rewritten = g_strdup_printf ("%.*s%.*s#%s", (int) (prefix - doc), doc,
                                       fragment ? (int) (fragment - suffix) : (int) strlen (suffix),
                                       suffix, anchor);
        }
    }

  xmlSetProp (node, BAD_CAST attribute, BAD_CAST rewritten);
}

static void
process_heading (Document *document, xmlNode *node, unsigned level)
{
  if (document->assign_ids && (document->source != NULL || level == 2 || level == 3))
    set_heading_id (document, node);
  if (document->prefix != NULL)
    {
      level = MIN (level + 1, 6);
      char tag[] = { 'h', (char) ('0' + level), '\0' };
      xmlNodeSetName (node, BAD_CAST tag);
    }

  if (level == 1 && document->title == NULL)
    document->title = node;
  if (level == 2 || level == 3)
    g_ptr_array_add (document->headings, node);
}

static void
process_nodes (Document *document, xmlNode *node)
{
  for (; node != NULL; node = node->next)
    {
      unsigned level = heading_level (node);
      if (level != 0)
        process_heading (document, node, level);

      if (document->source != NULL && is_element (node, "a"))
        rewrite_url (document, node, "href");
      if (document->source != NULL && is_element (node, "img"))
        rewrite_url (document, node, "src");

      if (is_element (node, "pre") && node->children != NULL &&
          is_element (node->children, "code"))
        {
          g_autoptr (xmlChar) language = xmlGetProp (node->children, BAD_CAST "class");
          if (xmlStrEqual (language, BAD_CAST "language-mermaid"))
            {
              xmlNode *code = node->children;
              g_autoptr (xmlChar) text = xmlNodeGetContent (code);
              xmlUnlinkNode (code);
              xmlFreeNode (code);
              xmlNodeSetName (node, BAD_CAST "div");
              xmlSetProp (node, BAD_CAST "class", BAD_CAST "mermaid");
              xmlAddChild (node, xmlNewText (text));
            }
        }
      process_nodes (document, node->children);
    }
}

static char *
changelog_version_label (const char *title)
{
  if (title == NULL || !g_str_has_prefix (title, "Version "))
    return NULL;
  const char *version = title + strlen ("Version ");
  return g_strndup (version, strcspn (version, " "));
}

static void
insert_toc (Document *document, xmlNode *body)
{
  if (document->headings->len < 3)
    return;

  xmlNode *nav = xmlNewNode (NULL, BAD_CAST "nav");
  xmlSetProp (nav, BAD_CAST "class", BAD_CAST "toc-bar");
  xmlSetProp (nav, BAD_CAST "aria-label", BAD_CAST "On this page");
  xmlNode *versions = NULL;
  guint recent_versions = 0;
  if (document->changelog_toc)
    xmlSetProp (nav, BAD_CAST "class", BAD_CAST "toc-bar changelog-toc");
  for (guint i = 0; i < document->headings->len; i++)
    {
      xmlNode *heading = g_ptr_array_index (document->headings, i);
      unsigned level = heading_level (heading);
      g_autoptr (xmlChar) id = xmlGetProp (heading, BAD_CAST "id");
      if (id == NULL || (level != 2 &&
                         (document->toc_sections_only || document->headings->len > 20)))
        continue;

      g_autoptr (xmlChar) text = xmlNodeGetContent (heading);
      g_autofree char *href = g_strconcat ("#", (const char *) id, NULL);
      if (document->changelog_toc && recent_versions >= 4)
        {
          if (versions == NULL)
            {
              xmlNode *control = xmlNewChild (nav, NULL, BAD_CAST "div", NULL);
              xmlSetProp (control, BAD_CAST "class", BAD_CAST "changelog-picker");
              versions = xmlNewChild (control, NULL, BAD_CAST "select", NULL);
              xmlSetProp (versions, BAD_CAST "id", BAD_CAST "changelog-version");
              xmlSetProp (versions, BAD_CAST "aria-label", BAD_CAST "Otras Versiones");
              xmlNode *placeholder = xmlNewTextChild (versions, NULL, BAD_CAST "option",
                                                       BAD_CAST "Otras Versiones");
              xmlSetProp (placeholder, BAD_CAST "value", BAD_CAST "");
            }
          xmlNode *option = xmlNewTextChild (versions, NULL, BAD_CAST "option", text);
          xmlSetProp (option, BAD_CAST "value", BAD_CAST href);
          continue;
        }
      g_autofree char *version_label = NULL;
      if (document->changelog_toc)
        {
          version_label = changelog_version_label ((const char *) text);
          recent_versions++;
        }
      xmlNode *link = xmlNewTextChild (nav, NULL, BAD_CAST "a",
                                      version_label != NULL ? BAD_CAST version_label : text);
      xmlSetProp (link, BAD_CAST "href", BAD_CAST href);
      if (level == 3)
        xmlSetProp (link, BAD_CAST "class", BAD_CAST "toc-sub");
    }

  if (nav->children == NULL)
    xmlFreeNode (nav);
  else if (document->title != NULL)
    xmlAddNextSibling (document->title, nav);
  else if (body->children != NULL)
    xmlAddPrevSibling (body->children, nav);
  else
    xmlAddChild (body, nav);
}

static char *
process_html (Document *document, const char *html, gboolean toc, GError **error)
{
  g_autofree char *wrapped = g_strconcat ("<html><body>", html, "</body></html>", NULL);
  g_autoptr (xmlDoc) parsed = htmlReadDoc (BAD_CAST wrapped, NULL, "UTF-8",
                                         HTML_PARSE_NONET | HTML_PARSE_NOERROR | HTML_PARSE_NOWARNING);
  xmlNode *root = parsed != NULL ? xmlDocGetRootElement (parsed) : NULL;
  xmlNode *body = root != NULL ? root->children : NULL;
  while (body != NULL && !is_element (body, "body"))
    body = body->next;
  if (body == NULL)
    {
      g_set_error_literal (error, G_MARKUP_ERROR, G_MARKUP_ERROR_PARSE, "Cannot parse page HTML");
      return NULL;
    }

  g_autoptr (GHashTable) used_ids = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  g_autoptr (GPtrArray) headings = g_ptr_array_new ();
  document->used_ids = used_ids;
  document->headings = headings;

  process_nodes (document, body->children);
  if (toc)
    insert_toc (document, body);

  g_autoptr (xmlBuffer) output = xmlBufferCreate ();
  if (output == NULL)
    {
      g_set_error_literal (error, G_MARKUP_ERROR, G_MARKUP_ERROR_PARSE,
                           "Cannot allocate rendered HTML buffer");
      return NULL;
    }
  for (xmlNode *node = body->children; node != NULL; node = node->next)
    if (htmlNodeDump (output, parsed, node) < 0)
      {
        g_set_error_literal (error, G_MARKUP_ERROR, G_MARKUP_ERROR_PARSE, "Cannot serialize page HTML");
        return NULL;
      }
  const xmlChar *content = xmlBufferContent (output);
  return g_strdup (content != NULL ? (const char *) content : "");
}

static void
append_markdown_output (const MD_CHAR *text, MD_SIZE length, void *output)
{
  g_string_append_len (output, text, length);
}

char *
website_render_markdown (const char *root, const char *source, GHashTable *doc_links,
                         const char *prefix, WebsiteToc toc, GError **error)
{
  g_autofree char *markdown = NULL;
  gsize length;
  if (!g_file_get_contents (source, &markdown, &length, error))
    return NULL;

  g_autoptr (GString) html = g_string_new (NULL);
  if (length > G_MAXUINT || md_html (markdown, (MD_SIZE) length, append_markdown_output,
                                     html, MD_FLAG_TABLES, 0) != 0)
    {
      g_set_error (error, G_MARKUP_ERROR, G_MARKUP_ERROR_PARSE,
                   "Cannot render Markdown in %s", source);
      return NULL;
    }

  Document document = {
    .root = root, .source = source, .prefix = prefix, .doc_links = doc_links, .assign_ids = TRUE,
    .changelog_toc = toc == WEBSITE_TOC_CHANGELOG, .toc_sections_only = toc == WEBSITE_TOC_CHANGELOG
  };
  return process_html (&document, html->str, toc != WEBSITE_TOC_NONE, error);
}

char *
website_add_toc (const char *html, gboolean assign_ids, gboolean sections_only, GError **error)
{
  Document document = { .assign_ids = assign_ids, .toc_sections_only = sections_only };
  return process_html (&document, html, TRUE, error);
}
