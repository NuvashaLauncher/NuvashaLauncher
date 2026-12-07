/* SPDX-License-Identifier: GPL-3.0-only */
#include "render.h"

#include <gio/gio.h>
#include <glib/gstdio.h>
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
  g_autofree char *slug = explicit_id ? g_strdup ((const char *) explicit_id)
                                      : website_heading_slug ((const char *) label);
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

  if (doc == NULL)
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

static gboolean
render_mermaid (xmlNode *node, GError **error)
{
  g_autofree char *directory = g_dir_make_tmp ("nuvasha-mermaid-XXXXXX", error);
  if (directory == NULL)
    return FALSE;

  g_autofree char *path = g_build_filename (directory, "diagram.png", NULL);
  g_autoptr (xmlChar) input = xmlNodeGetContent (node->children);
  g_autoptr (GSubprocess) renderer = g_subprocess_new (
    G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_SILENCE, error,
    "mmdc", "--input", "-", "--output", path, "--scale", "2",
    "--backgroundColor", "white", NULL);
  g_autofree char *png = NULL;
  gsize size = 0;
  gboolean rendered = renderer != NULL &&
    g_subprocess_communicate_utf8 (renderer, (const char *) input, NULL, NULL, NULL, error) &&
    g_subprocess_wait_check (renderer, NULL, error) &&
    g_file_get_contents (path, &png, &size, error);
  g_remove (path);
  g_rmdir (directory);
  if (!rendered)
    {
      g_prefix_error (error, "Cannot render Mermaid diagram: ");
      return FALSE;
    }

  g_autofree char *encoded = g_base64_encode ((const guchar *) png, size);
  g_autofree char *uri = g_strconcat ("data:image/png;base64,", encoded, NULL);
  xmlNode *image = xmlNewNode (NULL, BAD_CAST "img");
  xmlSetProp (image, BAD_CAST "src", BAD_CAST uri);
  xmlSetProp (image, BAD_CAST "alt", BAD_CAST "Architecture diagram");
  xmlSetProp (image, BAD_CAST "loading", BAD_CAST "lazy");
  xmlFreeNode (xmlReplaceNode (node->children, image));
  xmlNodeSetName (node, BAD_CAST "figure");
  return TRUE;
}

static gboolean
process_nodes (Document *document, xmlNode *node, GError **error)
{
  for (; node != NULL; node = node->next)
    {
      unsigned level = heading_level (node);
      if (level != 0)
        {
          if (document->assign_ids && (document->source != NULL || level == 2 || level == 3))
            set_heading_id (document, node);
          if (document->prefix != NULL)
            {
              char tag[] = { 'h', (char) ('0' + MIN (level + 1, 6)), '\0' };
              xmlNodeSetName (node, BAD_CAST tag);
              level = MIN (level + 1, 6);
            }

          if (level == 1 && document->title == NULL)
            document->title = node;
          if (level == 2 || level == 3)
            g_ptr_array_add (document->headings, node);
        }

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
              if (!render_mermaid (node, error))
                return FALSE;
              continue;
            }
        }
      if (!process_nodes (document, node->children, error))
        return FALSE;
    }
  return TRUE;
}

static void
insert_toc (Document *document, xmlNode *body)
{
  if (document->headings->len < 3)
    return;

  xmlNode *nav = xmlNewNode (NULL, BAD_CAST "nav");
  xmlSetProp (nav, BAD_CAST "class", BAD_CAST "toc-bar");
  xmlSetProp (nav, BAD_CAST "aria-label", BAD_CAST "On this page");
  xmlNode *older_links = NULL;
  guint releases = 0;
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
      xmlNode *parent = nav;
      if (document->changelog_toc && releases++ >= 3)
        {
          if (older_links == NULL)
            {
              xmlNode *older = xmlNewChild (nav, NULL, BAD_CAST "details", NULL);
              xmlSetProp (older, BAD_CAST "class", BAD_CAST "toc-older");
              xmlNewTextChild (older, NULL, BAD_CAST "summary", BAD_CAST "Older versions");
              older_links = xmlNewChild (older, NULL, BAD_CAST "div", NULL);
              xmlSetProp (older_links, BAD_CAST "class", BAD_CAST "toc-older-links");
            }
          parent = older_links;
        }
      xmlNode *link = xmlNewTextChild (parent, NULL, BAD_CAST "a", text);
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

  if (!process_nodes (document, body->children, error))
    return NULL;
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
  return g_strdup ((const char *) xmlBufferContent (output));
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
