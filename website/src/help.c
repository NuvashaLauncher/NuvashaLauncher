/* SPDX-License-Identifier: GPL-3.0-only */
#include "render.h"
#include "util/fs.h"

#include <gio/gio.h>
#include <libxml/HTMLparser.h>
#include <libxml/parser.h>
#include <libxml/relaxng.h>
#include <stdarg.h>
#include <string.h>

G_DEFINE_AUTOPTR_CLEANUP_FUNC (xmlChar, xmlFree)
G_DEFINE_AUTOPTR_CLEANUP_FUNC (xmlRelaxNGParserCtxt, xmlRelaxNGFreeParserCtxt)
G_DEFINE_AUTOPTR_CLEANUP_FUNC (xmlRelaxNG, xmlRelaxNGFree)
G_DEFINE_AUTOPTR_CLEANUP_FUNC (xmlRelaxNGValidCtxt, xmlRelaxNGFreeValidCtxt)

typedef struct {
  char *id, *title, *desc;
  xmlDoc *doc;
  GPtrArray *guide_refs;
  GHashTable *section_ids;
  gboolean reachable;
} MallardPage;

G_GNUC_PRINTF (2, 3)
static gboolean
fail (GError **error, const char *fmt, ...)
{
  va_list ap;
  va_start (ap, fmt);
  g_autofree char *msg = g_strdup_vprintf (fmt, ap);
  va_end (ap);
  g_set_error_literal (error, G_MARKUP_ERROR, G_MARKUP_ERROR_INVALID_CONTENT, msg);
  return FALSE;
}

static void
mallard_page_free (gpointer data)
{
  MallardPage *p = data;
  g_free (p->id);
  g_free (p->title);
  g_free (p->desc);
  g_clear_pointer (&p->doc, xmlFreeDoc);
  g_clear_pointer (&p->guide_refs, g_ptr_array_unref);
  g_clear_pointer (&p->section_ids, g_hash_table_unref);
  g_free (p);
}

static gboolean
is_elem (const xmlNode *n, const char *name)
{
  return n != NULL && n->type == XML_ELEMENT_NODE && xmlStrEqual (n->name, BAD_CAST name);
}

static char *
get_prop (const xmlNode *n, const char *name)
{
  g_autoptr (xmlChar) raw = xmlGetProp (n, BAD_CAST name);
  return raw != NULL ? g_strdup ((const char *) raw) : NULL;
}

static gint
cmp_str (gconstpointer a, gconstpointer b)
{
  return g_strcmp0 (*(const char *const *) a, *(const char *const *) b);
}

static gint
cmp_page_title (gconstpointer a, gconstpointer b)
{
  const MallardPage *l = *(const MallardPage *const *) a;
  const MallardPage *r = *(const MallardPage *const *) b;
  gint c = g_utf8_collate (l->title, r->title);
  return c != 0 ? c : g_strcmp0 (l->id, r->id);
}

static const MallardPage *
resolve_xref (GHashTable *by_id, const char *from_id, const char *xref,
              char **out_section, GError **error)
{
  const char *hash = xref != NULL ? strchr (xref, '#') : NULL;
  g_autofree char *target_id = hash != NULL ? g_strndup (xref, (gsize) (hash - xref))
                                            : g_strdup (xref ? xref : "");
  const char *sec = hash != NULL ? hash + 1 : NULL;
  const MallardPage *target = *target_id != '\0' ? g_hash_table_lookup (by_id, target_id) : NULL;

  if (target == NULL)
    {
      fail (error, "help/C/%s.page links to missing page '%s'", from_id, xref ? xref : "");
      return NULL;
    }
  if (sec != NULL && !g_hash_table_contains (target->section_ids, sec))
    {
      fail (error, "help/C/%s.page links to missing section '%s'", from_id, xref);
      return NULL;
    }
  if (out_section != NULL)
    *out_section = g_strdup (sec);
  return target;
}

static gboolean
collect_section_ids (const xmlNode *parent, MallardPage *page, GError **error)
{
  for (const xmlNode *c = parent->children; c != NULL; c = c->next)
    {
      if (!is_elem (c, "section"))
        continue;
      g_autofree char *id = get_prop (c, "id");
      if (id == NULL || *id == '\0')
        return fail (error, "help/C/%s.page has a <section> without an id", page->id);
      if (g_hash_table_contains (page->section_ids, id))
        return fail (error, "help/C/%s.page has duplicate section id '%s'", page->id, id);
      g_hash_table_add (page->section_ids, g_steal_pointer (&id));
      if (!collect_section_ids (c, page, error))
        return FALSE;
    }
  return TRUE;
}

static void
mark_reachable (MallardPage *page, GPtrArray *all, GHashTable *by_id)
{
  if (page->reachable)
    return;
  page->reachable = TRUE;
  for (guint i = 0; i < all->len; i++)
    {
      MallardPage *cand = g_ptr_array_index (all, i);
      for (guint j = 0; !cand->reachable && j < cand->guide_refs->len; j++)
        if (resolve_xref (by_id, cand->id, g_ptr_array_index (cand->guide_refs, j), NULL, NULL) == page)
          mark_reachable (cand, all, by_id);
    }
}

static gboolean
render_key_sequence (const xmlNode *sequence, GString *out, const char *page_id, GError **error)
{
  gboolean first = TRUE;
  g_autofree char *type = get_prop (sequence, "type");
  const char *separator = g_strcmp0 (type, "sequence") == 0 ? " → " : "+";

  for (const xmlNode *key = sequence->children; key != NULL; key = key->next)
    {
      if (key->type == XML_COMMENT_NODE || xmlIsBlankNode (key))
        continue;
      if (!is_elem (key, "key"))
        return fail (error, "help/C/%s.page has an invalid key sequence", page_id);

      g_autoptr (xmlChar) label = xmlNodeGetContent (key);
      g_autofree char *escaped = g_markup_escape_text ((const char *) label, -1);
      if (!first)
        g_string_append (out, separator);
      g_string_append_printf (out, "<kbd>%s</kbd>", escaped);
      first = FALSE;
    }
  return !first || fail (error, "help/C/%s.page has an empty key sequence", page_id);
}

static gboolean
render_inline (const xmlNode *parent, GString *out, GHashTable *by_id,
               const char *page_id, GError **error)
{
  for (const xmlNode *c = parent->children; c != NULL; c = c->next)
    {
      if (c->type == XML_TEXT_NODE || c->type == XML_CDATA_SECTION_NODE)
        {
          if (c->content != NULL)
            {
              g_autofree char *esc = g_markup_escape_text ((const char *) c->content, -1);
              g_string_append (out, esc);
            }
        }
      else if (c->type != XML_ELEMENT_NODE)
        continue;
      else if (is_elem (c, "keyseq"))
        {
          if (!render_key_sequence (c, out, page_id, error))
            return FALSE;
        }
      else if (is_elem (c, "gui") || is_elem (c, "file") || is_elem (c, "code") ||
               is_elem (c, "key"))
        {
          const char *tag = is_elem (c, "gui") ? "strong" : is_elem (c, "key") ? "kbd" : "code";
          g_string_append_printf (out, "<%s>", tag);
          if (!render_inline (c, out, by_id, page_id, error))
            return FALSE;
          g_string_append_printf (out, "</%s>", tag);
        }
      else if (is_elem (c, "link"))
        {
          g_autofree char *xref = get_prop (c, "xref");
          g_autofree char *href = get_prop (c, "href");
          g_autofree char *sec = NULL;
          g_autofree char *url = NULL;
          const char *fallback = NULL;

          if (xref != NULL)
            {
              const MallardPage *target = resolve_xref (by_id, page_id, xref, &sec, error);
              if (target == NULL)
                return FALSE;
              fallback = target->title;
              url = sec != NULL ? g_strdup_printf ("%s.html#%s", target->id, sec)
                                : g_strdup_printf ("%s.html", target->id);
            }
          else if (href != NULL)
            {
              url = g_strdup (href);
              fallback = href;
            }
          else
            return fail (error, "help/C/%s.page has a <link> without xref or href", page_id);

          g_autofree char *esc_url = g_markup_escape_text (url, -1);
          g_string_append_printf (out, "<a href=\"%s\">", esc_url);
          if (c->children == NULL)
            {
              g_autofree char *esc_lbl = g_markup_escape_text (fallback, -1);
              g_string_append (out, esc_lbl);
            }
          else if (!render_inline (c, out, by_id, page_id, error))
            return FALSE;
          g_string_append (out, "</a>");
        }
      else
        return fail (error, "help/C/%s.page uses unsupported inline element <%s>",
                     page_id, (const char *) c->name);
    }
  return TRUE;
}

static GPtrArray *
child_pages_for (GPtrArray *all, const char *parent_id, const char *sec_id)
{
  g_autofree char *key = sec_id ? g_strdup_printf ("%s#%s", parent_id, sec_id) : g_strdup (parent_id);
  GPtrArray *out = g_ptr_array_new ();
  for (guint i = 0; i < all->len; i++)
    {
      MallardPage *p = g_ptr_array_index (all, i);
      for (guint j = 0; j < p->guide_refs->len; j++)
        if (g_str_equal (g_ptr_array_index (p->guide_refs, j), key))
          {
            g_ptr_array_add (out, p);
            break;
          }
    }
  g_ptr_array_sort (out, cmp_page_title);
  return out;
}

static void
append_cards (GPtrArray *children, GString *out)
{
  g_string_append (out, "<div class=\"docs-cards\">\n");
  for (guint i = 0; i < children->len; i++)
    {
      const MallardPage *ch = g_ptr_array_index (children, i);
      g_autofree char *t = g_markup_escape_text (ch->title, -1);
      g_autofree char *d = g_markup_escape_text (ch->desc ? ch->desc : "", -1);
      g_string_append_printf (out, "<a class=\"docs-card\" href=\"%s.html\"><h3>%s</h3><p>%s</p></a>\n",
                              ch->id, t, d);
    }
  g_string_append (out, "</div>\n");
}

static gboolean
render_blocks (const xmlNode *parent, GString *out, const MallardPage *page,
               GPtrArray *all, GHashTable *by_id, guint depth, gboolean at_root, GError **error)
{
  for (const xmlNode *c = parent->children; c != NULL; c = c->next)
    {
      if (c->type != XML_ELEMENT_NODE || is_elem (c, "info") || is_elem (c, "title"))
        continue;

      if (is_elem (c, "p"))
        {
          gboolean intro = FALSE;
          if (at_root)
            for (const xmlNode *s = c->next; s != NULL && !intro; s = s->next)
              intro = is_elem (s, "section");
          g_string_append (out, intro ? "<p class=\"docs-intro\">" : "<p>");
          if (!render_inline (c, out, by_id, page->id, error))
            return FALSE;
          g_string_append (out, "</p>\n");
        }
      else if (is_elem (c, "steps"))
        {
          g_string_append (out, "<ol>\n");
          for (const xmlNode *s = c->children; s != NULL; s = s->next)
            {
              if (s->type != XML_ELEMENT_NODE)
                continue;
              if (!is_elem (s, "item"))
                return fail (error, "help/C/%s.page has unexpected <%s> in <steps>",
                             page->id, (const char *) s->name);
              const xmlNode *only = NULL;
              guint count = 0;
              for (const xmlNode *n = s->children; n != NULL; n = n->next)
                if (n->type == XML_ELEMENT_NODE)
                  {
                    only = n;
                    count++;
                  }
              g_string_append (out, "<li>");
              gboolean ok = (count == 1 && is_elem (only, "p"))
                              ? render_inline (only, out, by_id, page->id, error)
                              : render_blocks (s, out, page, all, by_id, depth, FALSE, error);
              if (!ok)
                return FALSE;
              g_string_append (out, "</li>\n");
            }
          g_string_append (out, "</ol>\n");
        }
      else if (is_elem (c, "note"))
        {
          g_string_append (out, "<div class=\"docs-warning\" role=\"note\">\n");
          if (!render_blocks (c, out, page, all, by_id, depth, FALSE, error))
            return FALSE;
          g_string_append (out, "</div>\n");
        }
      else if (is_elem (c, "section"))
        {
          g_autofree char *sec_id = get_prop (c, "id");
          g_autoptr (GPtrArray) children = child_pages_for (all, page->id, sec_id);
          g_autofree char *esc_id = sec_id ? g_markup_escape_text (sec_id, -1) : NULL;
          guint h = MIN (depth + 2, 6);

          if (esc_id != NULL)
            g_string_append_printf (out, "<section id=\"%s\"%s>\n",
                                    esc_id, children->len > 0 ? " class=\"docs-section\"" : "");
          else
            g_string_append (out, children->len > 0 ? "<section class=\"docs-section\">\n" : "<section>\n");

          for (const xmlNode *n = c->children; n != NULL; n = n->next)
            if (is_elem (n, "title"))
              {
                g_string_append_printf (out, "<h%u>", h);
                if (!render_inline (n, out, by_id, page->id, error))
                  return FALSE;
                g_string_append_printf (out, "</h%u>\n", h);
                break;
              }
          if (!render_blocks (c, out, page, all, by_id, depth + 1, FALSE, error))
            return FALSE;
          if (children->len > 0)
            append_cards (children, out);
          g_string_append (out, "</section>\n");
        }
      else
        return fail (error, "help/C/%s.page uses unsupported block element <%s>",
                     page->id, (const char *) c->name);
    }
  return TRUE;
}

static char *
render_article (const MallardPage *page, GPtrArray *all, GHashTable *by_id, GError **error)
{
  g_autoptr (GString) out = g_string_new ("");
  g_autofree char *esc_title = g_markup_escape_text (page->title, -1);
  g_string_append_printf (out, "<h1>%s</h1>\n", esc_title);

  if (!render_blocks (xmlDocGetRootElement (page->doc), out, page, all, by_id, 0, TRUE, error))
    return NULL;

  g_autoptr (GPtrArray) ungrouped = child_pages_for (all, page->id, NULL);
  if (ungrouped->len > 0)
    {
      g_string_append (out, "<section class=\"docs-section\">\n");
      append_cards (ungrouped, out);
      g_string_append (out, "</section>\n");
    }

  if (page->guide_refs->len > 0)
    {
      g_autoptr (GHashTable) seen = g_hash_table_new (g_str_hash, g_str_equal);
      g_string_append (out, "<p class=\"docs-back\">");
      for (guint i = 0; i < page->guide_refs->len; i++)
        {
          const MallardPage *parent =
            resolve_xref (by_id, page->id, g_ptr_array_index (page->guide_refs, i), NULL, NULL);
          if (parent == NULL || g_hash_table_contains (seen, parent->id))
            continue;
          g_autofree char *pt = g_markup_escape_text (parent->title, -1);
          g_string_append_printf (out, "<a href=\"%s.html\">\xe2\x86\x90 %s</a>", parent->id, pt);
          g_hash_table_add (seen, parent->id);
        }
      g_string_append (out, "</p>\n");
    }
  return g_string_free (g_steal_pointer (&out), FALSE);
}

static gboolean
write_redirects (const char *root, const char *out, GError **error)
{
  static const struct { const char *old_name, *target; } help_r[] = {
    { "overview", "help/index" }, { "reference", "help/backups" },
    { "troubleshooting", "help/troubleshooting" },
  };
  for (gsize i = 0; i < G_N_ELEMENTS (help_r); i++)
    {
      g_autofree char *path = g_strdup_printf ("%s/docs-%s.html", out, help_r[i].old_name);
      g_autofree char *html = g_strdup_printf (
        "<!doctype html><html lang=\"en\"><meta charset=\"utf-8\"><title>Nuvasha Help</title>"
        "<body data-target=\"%s.html\"><script src=\"help-redirect.js\"></script>"
        "<p><a href=\"%s.html\">Open Nuvasha Help</a></p>"
        "<p><a href=\"docs-install.html\">Installation</a> \xc2\xb7 "
        "<a href=\"docs-cli.html\">Command line</a></p></body></html>",
        help_r[i].target, help_r[i].target);
      if (!g_file_set_contents (path, html, -1, error))
        return FALSE;
    }

  g_autoptr (GFile) src = g_file_new_build_filename (root, "website", "resources", "help-redirect.js", NULL);
  g_autoptr (GFile) dst = g_file_new_build_filename (out, "help-redirect.js", NULL);
  if (!nuvashalauncher_fs_copy_tree (src, dst, NULL, error))
    return FALSE;

  static const struct { const char *old_name, *url; } guide_r[] = {
    { "security", "docs-contributing.html#security" },
    { "conduct", "docs-contributing.html#code-of-conduct" },
    { "development", "docs-contributing.html" },
    { "development-structure", "docs-architecture.html" },
    { "development-features", "docs-contributing.html#change-a-feature" },
    { "development-core", "docs-architecture.html" },
    { "development-ui", "docs-architecture.html#interface-and-state" },
    { "development-conventions", "docs-contributing.html#change-a-feature" },
    { "development-errors", "docs-architecture.html#background-work" },
  };
  for (gsize i = 0; i < G_N_ELEMENTS (guide_r); i++)
    {
      g_autofree char *path = g_strdup_printf ("%s/docs-%s.html", out, guide_r[i].old_name);
      g_autofree char *html = g_strdup_printf (
        "<!doctype html><html lang=\"en\"><meta charset=\"utf-8\"><title>Nuvasha</title>"
        "<meta http-equiv=\"refresh\" content=\"0; url=%s\">"
        "<a href=\"%s\">Open the updated guide</a></html>", guide_r[i].url, guide_r[i].url);
      if (!g_file_set_contents (path, html, -1, error))
        return FALSE;
    }
  return TRUE;
}

gboolean
website_build_help (const char *root, const char *out,
                    WebsiteHelpPageWrapper wrap_page, gpointer user_data,
                    GError **error)
{
  g_autofree char *help_dir = g_build_filename (root, "help", "C", NULL);
  g_autofree char *list_path = g_build_filename (root, "help", "pages", NULL);
  g_autofree char *list_text = NULL;
  if (!g_file_get_contents (list_path, &list_text, NULL, error))
    return FALSE;

  g_autoptr (GPtrArray) listed = g_ptr_array_new_with_free_func (g_free);
  g_auto (GStrv) lines = g_strsplit (list_text, "\n", -1);
  for (guint i = 0; lines[i] != NULL; i++)
    if (*g_strstrip (lines[i]) != '\0')
      g_ptr_array_add (listed, g_strdup (lines[i]));

  g_autoptr (GDir) dir = g_dir_open (help_dir, 0, error);
  if (dir == NULL)
    return FALSE;
  g_autoptr (GPtrArray) disk = g_ptr_array_new_with_free_func (g_free);
  for (const char *e; (e = g_dir_read_name (dir)) != NULL; )
    if (g_str_has_suffix (e, ".page"))
      g_ptr_array_add (disk, g_strdup (e));

  g_ptr_array_sort (listed, cmp_str);
  g_ptr_array_sort (disk, cmp_str);
  if (listed->len != disk->len)
    return fail (error, "help/pages must list every published .page exactly once");
  for (guint i = 0; i < listed->len; i++)
    if (!g_str_equal (g_ptr_array_index (listed, i), g_ptr_array_index (disk, i)))
      return fail (error, "help/pages must list every published .page exactly once");

  const char *schema_path = g_getenv ("MALLARD_SCHEMA");
  if (schema_path == NULL || *schema_path == '\0')
    schema_path = "/usr/share/xml/mallard/1.0/mallard-1.0.rng";
  else if (!g_file_test (schema_path, G_FILE_TEST_IS_REGULAR))
    return fail (error, "MALLARD_SCHEMA does not point to a file: %s", schema_path);
  g_autoptr (xmlRelaxNG) schema = NULL;
  if (g_file_test (schema_path, G_FILE_TEST_IS_REGULAR))
    {
      g_autoptr (xmlRelaxNGParserCtxt) ctxt = xmlRelaxNGNewParserCtxt (schema_path);
      if (ctxt == NULL || (schema = xmlRelaxNGParse (ctxt)) == NULL)
        return fail (error, "Cannot parse Mallard RelaxNG schema %s", schema_path);
    }

  g_autoptr (GPtrArray) pages = g_ptr_array_new_with_free_func (mallard_page_free);
  g_autoptr (GHashTable) by_id = g_hash_table_new (g_str_hash, g_str_equal);

  for (guint i = 0; i < listed->len; i++)
    {
      const char *fname = g_ptr_array_index (listed, i);
      g_autofree char *path = g_build_filename (help_dir, fname, NULL);
      g_autofree char *stem = g_strndup (fname, strlen (fname) - strlen (".page"));
      xmlDoc *doc = xmlReadFile (path, NULL, XML_PARSE_NONET);
      if (doc == NULL)
        return fail (error, "Cannot parse Mallard page %s", path);
      if (schema != NULL)
        {
          g_autoptr (xmlRelaxNGValidCtxt) valid = xmlRelaxNGNewValidCtxt (schema);
          if (valid == NULL || xmlRelaxNGValidateDoc (valid, doc) != 0)
            {
              xmlFreeDoc (doc);
              return fail (error, "Mallard schema validation failed for %s", path);
            }
        }
      const xmlNode *rn = xmlDocGetRootElement (doc);
      if (!is_elem (rn, "page"))
        {
          xmlFreeDoc (doc);
          return fail (error, "%s root element must be <page>", path);
        }

      MallardPage *p = g_new0 (MallardPage, 1);
      p->doc = doc;
      p->id = get_prop (rn, "id");
      p->guide_refs = g_ptr_array_new_with_free_func (g_free);
      p->section_ids = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
      g_ptr_array_add (pages, p);

      if (g_strcmp0 (p->id, stem) != 0)
        return fail (error, "Page ID must match filename in %s", path);
      if (g_hash_table_contains (by_id, p->id))
        return fail (error, "Duplicate Mallard page id '%s'", p->id);

      for (const xmlNode *c = rn->children; c != NULL; c = c->next)
        {
          if (is_elem (c, "title") && p->title == NULL)
            {
              g_autoptr (xmlChar) raw = xmlNodeGetContent (c);
              p->title = g_strdup (raw ? (const char *) raw : "");
            }
          else if (is_elem (c, "info"))
            {
              for (const xmlNode *n = c->children; n != NULL; n = n->next)
                if (is_elem (n, "desc") && p->desc == NULL)
                  {
                    g_autoptr (xmlChar) raw = xmlNodeGetContent (n);
                    p->desc = g_strdup (raw ? (const char *) raw : "");
                  }
                else if (is_elem (n, "link"))
                  {
                    g_autofree char *lt = get_prop (n, "type");
                    g_autofree char *xref = get_prop (n, "xref");
                    if (g_strcmp0 (lt, "guide") == 0 && xref != NULL)
                      g_ptr_array_add (p->guide_refs, g_steal_pointer (&xref));
                  }
            }
        }

      if (p->title == NULL || *p->title == '\0')
        return fail (error, "%s is missing a <title>", path);
      if (!collect_section_ids (rn, p, error))
        return FALSE;
      g_hash_table_insert (by_id, p->id, p);
    }

  for (guint i = 0; i < pages->len; i++)
    {
      const MallardPage *p = g_ptr_array_index (pages, i);
      for (guint j = 0; j < p->guide_refs->len; j++)
        if (resolve_xref (by_id, p->id, g_ptr_array_index (p->guide_refs, j), NULL, error) == NULL)
          return FALSE;
    }

  MallardPage *index_page = g_hash_table_lookup (by_id, "index");
  if (index_page == NULL)
    return fail (error, "help/C is missing index.page");
  mark_reachable (index_page, pages, by_id);
  for (guint i = 0; i < pages->len; i++)
    {
      const MallardPage *p = g_ptr_array_index (pages, i);
      if (!p->reachable)
        return fail (error, "help/C/%s.page is an orphan page", p->id);
    }

  g_autofree char *help_out = g_build_filename (out, "help", NULL);
  if (!nuvashalauncher_fs_make_directory (help_out, 0755, error))
    return FALSE;
  for (guint i = 0; i < pages->len; i++)
    {
      const MallardPage *p = g_ptr_array_index (pages, i);
      g_autofree char *article = render_article (p, pages, by_id, error);
      if (article == NULL)
        return FALSE;
      g_autofree char *html = wrap_page (p->title, article, user_data, error);
      g_autofree char *dest = g_strdup_printf ("%s/%s.html", help_out, p->id);
      if (html == NULL || !g_file_set_contents (dest, html, -1, error))
        return FALSE;
    }
  return write_redirects (root, out, error);
}

static gboolean
collect_ids (const xmlNode *node, GHashTable *ids, const char *file, GError **error)
{
  for (const xmlNode *c = node; c != NULL; c = c->next)
    {
      if (c->type == XML_ELEMENT_NODE)
        {
          g_autofree char *id = get_prop (c, "id");
          if (id != NULL && *id != '\0')
            {
              if (g_hash_table_contains (ids, id))
                return fail (error, "%s has duplicate HTML id '%s'", file, id);
              g_hash_table_add (ids, g_steal_pointer (&id));
            }
        }
      if (!collect_ids (c->children, ids, file, error))
        return FALSE;
    }
  return TRUE;
}

static gboolean
load_site_html (const char *dir_path, GPtrArray *files, GPtrArray *docs,
                GHashTable *ids_by_file, GError **error)
{
  g_autoptr (GDir) dir = g_dir_open (dir_path, 0, error);
  if (dir == NULL)
    return FALSE;
  for (const char *e; (e = g_dir_read_name (dir)) != NULL; )
    {
      g_autofree char *p = g_build_filename (dir_path, e, NULL);
      if (g_file_test (p, G_FILE_TEST_IS_DIR))
        {
          if (!load_site_html (p, files, docs, ids_by_file, error))
            return FALSE;
        }
      else if (g_str_has_suffix (e, ".html"))
        {
          g_autofree char *canon = g_canonicalize_filename (p, NULL);
          xmlDoc *doc = htmlReadFile (canon, "UTF-8",
                                      HTML_PARSE_RECOVER | HTML_PARSE_NOERROR |
                                      HTML_PARSE_NOWARNING | HTML_PARSE_NONET);
          if (doc == NULL)
            return fail (error, "Cannot parse generated HTML %s", canon);
          GHashTable *ids = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
          g_ptr_array_add (files, g_strdup (canon));
          g_ptr_array_add (docs, doc);
          g_hash_table_insert (ids_by_file, g_steal_pointer (&canon), ids);
          if (!collect_ids (xmlDocGetRootElement (doc), ids, e, error))
            return FALSE;
        }
    }
  return TRUE;
}

static gboolean
check_url (const char *site_prefix, const char *doc_path, const char *url,
           GHashTable *ids_by_file, GError **error)
{
  if (url == NULL || *url == '\0' || g_str_has_prefix (url, "//"))
    return TRUE;
  for (const char *c = url; *c != '\0' && *c != '/' && *c != '?' && *c != '#'; c++)
    if (*c == ':')
      return TRUE;

  const char *hash = strchr (url, '#');
  g_autofree char *path_part = hash ? g_strndup (url, (gsize) (hash - url)) : g_strdup (url);
  g_autofree char *frag = hash ? g_uri_unescape_string (hash + 1, NULL) : NULL;
  if (hash != NULL && (frag == NULL || !g_utf8_validate (frag, -1, NULL)))
    return fail (error, "%s has an invalid URL fragment: %s", doc_path, url);
  char *q = strchr (path_part, '?');
  if (q != NULL)
    *q = '\0';

  g_autofree char *target = NULL;
  if (*path_part == '\0')
    target = g_strdup (doc_path);
  else
    {
      g_autofree char *unesc = g_uri_unescape_string (path_part, NULL);
      if (unesc == NULL)
        return fail (error, "%s has invalid URL: %s", doc_path, url);
      g_autofree char *parent = g_path_get_dirname (doc_path);
      g_autofree char *joined = g_build_filename (parent, unesc, NULL);
      target = g_canonicalize_filename (joined, NULL);
    }

  if (!g_str_has_prefix (target, site_prefix) || !g_file_test (target, G_FILE_TEST_IS_REGULAR))
    {
      g_autofree char *base = g_path_get_basename (doc_path);
      return fail (error, "%s has a missing local target: %s", base, url);
    }
  if (frag != NULL && *frag != '\0')
    {
      GHashTable *ids = g_hash_table_lookup (ids_by_file, target);
      if (ids != NULL && !g_hash_table_contains (ids, frag))
        {
          g_autofree char *base = g_path_get_basename (doc_path);
          return fail (error, "%s has a missing section: %s", base, url);
        }
    }
  return TRUE;
}

/* A srcset candidate starts with a URL, optionally followed by a width
 * or density descriptor. Commas inside the URL are part of it. */
static gboolean
check_srcset (const char *site_prefix, const char *doc_path, const char *srcset,
              GHashTable *ids_by_file, GError **error)
{
  const char *p = srcset;
  while (*p)
    {
      while (g_ascii_isspace (*p) || *p == ',')
        p++;
      const char *start = p;
      while (*p && !g_ascii_isspace (*p))
        p++;
      const char *end = p;
      while (end > start && end[-1] == ',')
        end--;
      g_autofree char *url = g_strndup (start, end - start);
      if (!check_url (site_prefix, doc_path, url, ids_by_file, error))
        return FALSE;
      if (p == end)
        p += strcspn (p, ",");
    }
  return TRUE;
}

static gboolean
check_dom (const xmlNode *node, const char *site_prefix, const char *doc_path,
           GHashTable *ids_by_file, GError **error)
{
  for (const xmlNode *c = node; c != NULL; c = c->next)
    {
      if (c->type == XML_ELEMENT_NODE)
        {
          static const char *const attributes[] = {
            "href", "src", "poster", "data-light-src", "data-dark-src",
            "data-light-poster", "data-dark-poster", "data-target"
          };
          for (gsize i = 0; i < G_N_ELEMENTS (attributes); i++)
            {
              g_autofree char *url = get_prop (c, attributes[i]);
              if (!check_url (site_prefix, doc_path, url, ids_by_file, error))
                return FALSE;
            }
          g_autofree char *srcset = get_prop (c, "srcset");
          if (srcset != NULL && !check_srcset (site_prefix, doc_path, srcset, ids_by_file, error))
            return FALSE;
        }
      if (c->children != NULL && !check_dom (c->children, site_prefix, doc_path, ids_by_file, error))
        return FALSE;
    }
  return TRUE;
}

gboolean
website_validate_site (const char *site_dir, GError **error)
{
  g_autofree char *root = g_canonicalize_filename (site_dir, NULL);
  g_autofree char *prefix = g_strconcat (root, "/", NULL);
  g_autoptr (GPtrArray) files = g_ptr_array_new_with_free_func (g_free);
  g_autoptr (GPtrArray) docs = g_ptr_array_new_with_free_func ((GDestroyNotify) xmlFreeDoc);
  g_autoptr (GHashTable) ids_by_file =
    g_hash_table_new_full (g_str_hash, g_str_equal, g_free, (GDestroyNotify) g_hash_table_unref);

  if (!load_site_html (root, files, docs, ids_by_file, error))
    return FALSE;
  for (guint i = 0; i < files->len; i++)
    if (!check_dom (xmlDocGetRootElement (g_ptr_array_index (docs, i)),
                    prefix, g_ptr_array_index (files, i), ids_by_file, error))
      return FALSE;
  return TRUE;
}
