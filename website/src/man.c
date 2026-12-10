/* SPDX-License-Identifier: GPL-3.0-only */
#include "render.h"

static char *
roff_text (const char *text)
{
  g_autoptr (GString) plain = g_string_new (NULL);
  for (const char *p = text; *p != '\0'; p++)
    {
      if (*p == '\\' && p[1] != '\0')
        {
          switch (p[1])
            {
            case '&': p++; continue;
            case 'f':
              if (p[2] != '\0')
                {
                  p += 2;
                  continue;
                }
              break;
            case 'e': case '\\': g_string_append_c (plain, '\\'); p++; continue;
            case ' ': case '~': g_string_append_c (plain, ' '); p++; continue;
            case '-': g_string_append_c (plain, '-'); p++; continue;
            }
        }
      g_string_append_c (plain, *p);
    }
  return g_string_free (g_steal_pointer (&plain), FALSE);
}

static char *
escape_roff_text (const char *text)
{
  g_autofree char *plain = roff_text (text);
  return g_markup_escape_text (plain, -1);
}

static GPtrArray *
roff_arguments (const char *text)
{
  GPtrArray *args = g_ptr_array_new_with_free_func (g_free);
  g_autoptr (GString) token = g_string_new (NULL);
  gboolean quoted = FALSE;
  for (const char *p = text; *p != '\0'; p++)
    {
      if (*p == '\\' && p[1] != '\0')
        {
          g_string_append_len (token, p, 2);
          p++;
        }
      else if (*p == '"')
        quoted = !quoted;
      else if (g_ascii_isspace (*p) && !quoted)
        {
          if (token->len > 0)
            {
              g_ptr_array_add (args, g_strdup (token->str));
              g_string_truncate (token, 0);
            }
        }
      else
        g_string_append_c (token, *p);
    }
  if (token->len > 0)
    g_ptr_array_add (args, g_strdup (token->str));
  return args;
}

static void
append_roff_styled (GString *html, const char *text, char base_style)
{
  char style = base_style;
  gboolean open_strong = FALSE;
  gboolean open_em = FALSE;

  if (style == 'B')
    {
      g_string_append (html, "<strong>");
      open_strong = TRUE;
    }
  else if (style == 'I')
    {
      g_string_append (html, "<em>");
      open_em = TRUE;
    }

  for (const char *p = text; *p != '\0'; p++)
    {
      if (*p == '\\' && p[1] != '\0')
        {
          if (p[1] == '&')
            {
              p++;
              continue;
            }
          if (p[1] == 'f' && p[2] != '\0')
            {
              char next = p[2];
              if (open_strong)
                {
                  g_string_append (html, "</strong>");
                  open_strong = FALSE;
                }
              if (open_em)
                {
                  g_string_append (html, "</em>");
                  open_em = FALSE;
                }
              if (next == 'B')
                {
                  g_string_append (html, "<strong>");
                  open_strong = TRUE;
                }
              else if (next == 'I')
                {
                  g_string_append (html, "<em>");
                  open_em = TRUE;
                }
              p += 2;
              continue;
            }
          if (p[1] == 'e' || p[1] == '\\')
            {
              g_string_append_c (html, '\\');
              p++;
              continue;
            }
          if (p[1] == ' ' || p[1] == '~')
            {
              g_string_append_c (html, ' ');
              p++;
              continue;
            }
          if (p[1] == '-')
            {
              g_string_append_c (html, '-');
              p++;
              continue;
            }
        }
      g_autofree char *escaped = g_markup_escape_text (p, 1);
      g_string_append (html, escaped);
    }

  if (open_strong)
    g_string_append (html, "</strong>");
  if (open_em)
    g_string_append (html, "</em>");
}

static char *
render_inline (const char *macro, const char *text)
{
  g_autoptr (GPtrArray) args = roff_arguments (text);
  g_autoptr (GString) html = g_string_new (NULL);
  gboolean no_space_after = FALSE;
  for (guint i = 0; i < args->len; i++)
    {
      const char *raw = g_ptr_array_index (args, i);
      g_autofree char *plain = roff_text (raw);
      g_strstrip (plain);
      if (*plain == '\0')
        continue;
      char style = macro[i % strlen (macro)];
      if (html->len > 0 && !no_space_after && strchr (",.:=])", *plain) == NULL)
        g_string_append_c (html, ' ');
      append_roff_styled (html, raw, style);
      no_space_after = g_str_has_suffix (plain, "=") ||
                       g_str_has_suffix (plain, "[") ||
                       g_str_has_suffix (plain, "(");
    }
  return g_string_free (g_steal_pointer (&html), FALSE);
}

static void
flush_paragraph (GString *html, GString *paragraph)
{
  if (paragraph->len != 0)
    {
      g_string_append_printf (html, "<p>%s</p>\n", paragraph->str);
      g_string_truncate (paragraph, 0);
    }
}

static const char *
man_section_title (const char *heading)
{
  static const char *const titles[] = {
    "Name", "Synopsis", "Description", "Options",
    "Examples", "Exit status", "Files", "License"
  };
  for (gsize i = 0; i < G_N_ELEMENTS (titles); i++)
    if (g_ascii_strcasecmp (heading, titles[i]) == 0)
      return titles[i];
  return heading;
}

char *
website_render_man (const char *path, GError **error)
{
  g_autofree char *source = NULL;
  if (!g_file_get_contents (path, &source, NULL, error))
    return NULL;

  g_autoptr (GString) html = g_string_new ("<h1>Command-line interface</h1>\n");
  g_autoptr (GString) paragraph = g_string_new (NULL);
  g_auto (GStrv) lines = g_strsplit (source, "\n", -1);
  gboolean preformatted = FALSE;
  gboolean tag_pending = FALSE;
  gboolean first_code_line = TRUE;

  for (guint i = 0; lines[i] != NULL; i++)
    {
      char *line = lines[i];
      if (g_str_has_suffix (line, "\r"))
        line[strlen (line) - 1] = '\0';
      if (preformatted)
        {
          if (g_str_equal (line, ".fi"))
            {
              g_string_append (html, "</code></pre>\n");
              preformatted = FALSE;
            }
          else
            {
              g_autofree char *escaped = escape_roff_text (line);
              if (!first_code_line)
                g_string_append_c (html, '\n');
              g_string_append (html, escaped);
              first_code_line = FALSE;
            }
          continue;
        }

      if (g_str_has_prefix (line, ".\\\"") || g_str_has_prefix (line, ".TH "))
        continue;
      if (g_str_equal (line, ".nf"))
        {
          flush_paragraph (html, paragraph);
          preformatted = first_code_line = TRUE;
          g_string_append (html, "<pre><code>");
          continue;
        }
      if (g_str_has_prefix (line, ".SH ") || g_str_has_prefix (line, ".SS "))
        {
          flush_paragraph (html, paragraph);
          const char *heading = line + 4;
          g_autofree char *title = g_strdup (heading);
          gsize length = strlen (title);
          if (length >= 2 && title[0] == '"' && title[length - 1] == '"')
            {
              title[length - 1] = '\0';
              heading = title + 1;
            }
          int level = line[2] == 'H' ? 2 : 3;
          if (level == 2)
            heading = man_section_title (heading);
          g_autofree char *escaped = escape_roff_text (heading);
          g_string_append_printf (html, "<h%d>%s</h%d>\n", level, escaped, level);
          continue;
        }
      if (g_str_equal (line, ".PP") || g_str_equal (line, ".RS") ||
          g_str_equal (line, ".RE") || g_str_equal (line, ".TP") || *line == '\0')
        {
          flush_paragraph (html, paragraph);
          tag_pending = g_str_equal (line, ".TP");
          continue;
        }

      g_autofree char *inline_html = NULL;
      if (*line == '.')
        {
          gsize length = strcspn (line + 1, " \t");
          g_autofree char *macro = g_strndup (line + 1, length);
          const char *const supported[] = { "B", "I", "BR", "BI", "RI", "IR", "RB", "IB", NULL };
          if (!g_strv_contains (supported, macro))
            {
              g_set_error (error, G_MARKUP_ERROR, G_MARKUP_ERROR_PARSE,
                           "%s:%u: unsupported roff macro %s", path, i + 1, macro);
              return NULL;
            }
          inline_html = render_inline (macro, line + length + 1);
        }
      else
        inline_html = escape_roff_text (line);

      if (tag_pending)
        {
          g_string_append_printf (html, "<p><code>%s</code></p>\n", inline_html);
          tag_pending = FALSE;
        }
      else
        {
          if (paragraph->len > 0)
            g_string_append_c (paragraph, ' ');
          g_string_append (paragraph, inline_html);
        }
    }
  if (preformatted)
    {
      g_set_error (error, G_MARKUP_ERROR, G_MARKUP_ERROR_PARSE, "%s: missing .fi", path);
      return NULL;
    }
  flush_paragraph (html, paragraph);
  return website_add_toc (html->str, TRUE, TRUE, error);
}
