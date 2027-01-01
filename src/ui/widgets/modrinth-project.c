/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "config.h"
#include "modrinth-project.h"
#include "curseforge/curseforge.h"
#include "icons.h"
#include "ui-feedback.h"
#include "texture-lru.h"
#include "util/i18n.h"

#include <libxml/HTMLparser.h>
#include <md4c-html.h>
#include <string.h>

#define NUVASHALAUNCHER_TYPE_PROJECT_PAGE (nuvashalauncher_project_page_get_type ())
G_DECLARE_FINAL_TYPE (NuvashaLauncherProjectPage,
                      nuvashalauncher_project_page,
                      NUVASHALAUNCHER, PROJECT_PAGE,
                      AdwNavigationPage)

struct _NuvashaLauncherProjectPage
{
  AdwNavigationPage parent_instance;

  char *id;
  gboolean is_curseforge;
  gboolean links_added;
  GtkStack *stack;
  GtkLabel *summary_label;
  GtkBox *body;
  GtkBox *links_bar;
  GCancellable *cancel;
  guint pending_images;
};

typedef NuvashaLauncherProjectPage ProjectView;

G_DEFINE_FINAL_TYPE (NuvashaLauncherProjectPage,
                     nuvashalauncher_project_page,
                     ADW_TYPE_NAVIGATION_PAGE)

static void
nuvashalauncher_project_page_dispose (GObject *object)
{
  NuvashaLauncherProjectPage *self = NUVASHALAUNCHER_PROJECT_PAGE (object);

  if (self->cancel != NULL)
    g_cancellable_cancel (self->cancel);
  g_clear_object (&self->cancel);
  g_clear_pointer (&self->id, g_free);
  gtk_widget_dispose_template (GTK_WIDGET (self), NUVASHALAUNCHER_TYPE_PROJECT_PAGE);

  G_OBJECT_CLASS (nuvashalauncher_project_page_parent_class)->dispose (object);
}

static void
nuvashalauncher_project_page_class_init (NuvashaLauncherProjectPageClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  object_class->dispose = nuvashalauncher_project_page_dispose;

  gtk_widget_class_set_template_from_resource (
    widget_class, NUVASHALAUNCHER_RESOURCE_PATH "/ui/project-details-page.ui");
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherProjectPage, stack);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherProjectPage, summary_label);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherProjectPage, body);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherProjectPage, links_bar);
}

#define LINKS_BAR_SPACING 6

static GtkSizeRequestMode
links_bar_request_mode (GtkWidget *widget G_GNUC_UNUSED)
{
  return GTK_SIZE_REQUEST_CONSTANT_SIZE;
}

static void
links_bar_measure (GtkWidget      *widget,
                   GtkOrientation  orientation,
                   int             for_size G_GNUC_UNUSED,
                   int            *minimum,
                   int            *natural,
                   int            *minimum_baseline,
                   int            *natural_baseline)
{
  int min_size = 0;
  int nat_size = 0;
  int min_base = -1;
  int nat_base = -1;
  int count = 0;

  for (GtkWidget *child = gtk_widget_get_first_child (widget);
       child != NULL;
       child = gtk_widget_get_next_sibling (child))
    {
      if (!gtk_widget_get_visible (child))
        continue;
      int cmin = 0, cnat = 0, cmin_base = -1, cnat_base = -1;
      gtk_widget_measure (child, orientation, -1, &cmin, &cnat, &cmin_base, &cnat_base);
      if (orientation == GTK_ORIENTATION_HORIZONTAL)
        {
          if (count == 0)
            min_size = cmin;
          nat_size += (count > 0 ? LINKS_BAR_SPACING : 0) + cnat;
          count++;
        }
      else
        {
          min_size = MAX (min_size, cmin);
          nat_size = MAX (nat_size, cnat);
          if (cmin_base >= 0)
            min_base = MAX (min_base, cmin_base);
          if (cnat_base >= 0)
            nat_base = MAX (nat_base, cnat_base);
        }
    }

  *minimum = min_size;
  *natural = nat_size;
  *minimum_baseline = min_base;
  *natural_baseline = nat_base;
}

static void
links_bar_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  int used = 0;
  int fit_count = 0;

  for (GtkWidget *child = gtk_widget_get_first_child (widget);
       child != NULL;
       child = gtk_widget_get_next_sibling (child))
    {
      if (!gtk_widget_get_visible (child))
        continue;
      int cmin = 0, cnat = 0;
      gtk_widget_measure (child, GTK_ORIENTATION_HORIZONTAL, -1, &cmin, &cnat, NULL, NULL);
      int cw = fit_count == 0 ? MAX (cmin, MIN (cnat, width)) : cnat;
      int needed = (fit_count > 0 ? LINKS_BAR_SPACING : 0) + cw;
      if (fit_count == 0 || used + needed <= width)
        {
          used += needed;
          fit_count++;
        }
      else
        break;
    }

  int x = MAX (0, (width - used) / 2);
  int index = 0;
  for (GtkWidget *child = gtk_widget_get_first_child (widget);
       child != NULL;
       child = gtk_widget_get_next_sibling (child))
    {
      if (!gtk_widget_get_visible (child))
        continue;
      if (index < fit_count)
        {
          int cmin = 0, cnat = 0;
          gtk_widget_measure (child, GTK_ORIENTATION_HORIZONTAL, -1, &cmin, &cnat, NULL, NULL);
          int cw = index == 0 ? MAX (cmin, MIN (cnat, width)) : cnat;
          gtk_widget_set_child_visible (child, TRUE);
          gtk_widget_allocate (child, cw, height, baseline,
                               gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT ((float) x, 0.0f)));
          x += cw + LINKS_BAR_SPACING;
        }
      else
        {
          gtk_widget_set_child_visible (child, FALSE);
        }
      index++;
    }
}

static void
nuvashalauncher_project_page_init (NuvashaLauncherProjectPage *self)
{
  gtk_widget_init_template (GTK_WIDGET (self));
  gtk_widget_set_layout_manager (GTK_WIDGET (self->links_bar),
                                 gtk_custom_layout_new (links_bar_request_mode,
                                                        links_bar_measure,
                                                        links_bar_allocate));
  self->cancel = g_cancellable_new ();
  gtk_stack_add_named (self->stack, nuvashalauncher_ui_loading_child (), "loading");
  g_signal_connect_object (self, "hidden", G_CALLBACK (g_cancellable_cancel),
                           self->cancel, G_CONNECT_SWAPPED);
}

static gboolean
web_url (const char *url)
{
  if (url == NULL)
    return FALSE;
  g_autoptr (GUri) uri = g_uri_parse (url, G_URI_FLAGS_NONE, NULL);
  return uri && g_uri_get_host (uri) && *g_uri_get_host (uri) &&
         !g_uri_get_userinfo (uri) &&
         (g_str_equal (g_uri_get_scheme (uri), "https") ||
          g_str_equal (g_uri_get_scheme (uri), "http"));
}

static GtkWidget *
wrapped_label (const char *text)
{
  GtkWidget *label = gtk_label_new (text);
  gtk_label_set_wrap (GTK_LABEL (label), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (label), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_xalign (GTK_LABEL (label), 0);
  gtk_label_set_selectable (GTK_LABEL (label), TRUE);
  return label;
}

/* A scrolled column can compress a shrinkable GtkPicture down to its
 * minimum height. Reserve the height that fits its allocated width. */
static GtkSizeRequestMode
image_request_mode (GtkWidget *widget G_GNUC_UNUSED)
{
  return GTK_SIZE_REQUEST_HEIGHT_FOR_WIDTH;
}

static void
measure_image (GtkWidget *button, GtkOrientation orientation, int for_size,
               int *minimum, int *natural, int *min_baseline, int *nat_baseline)
{
  GtkWidget *picture = gtk_button_get_child (GTK_BUTTON (button));
  if (GTK_IS_OVERLAY (picture))
    picture = gtk_overlay_get_child (GTK_OVERLAY (picture));
  GdkPaintable *image = gtk_picture_get_paintable (GTK_PICTURE (picture));
  *min_baseline = *nat_baseline = -1;
  if (image == NULL)
    {
      *minimum = *natural = 1;
      return;
    }
  int width = gdk_paintable_get_intrinsic_width (image);
  int height = gdk_paintable_get_intrinsic_height (image);
  if (width <= 0 || height <= 0)
    {
      *minimum = *natural = 1;
      return;
    }

  int requested_width = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (button), "image-width"));
  int requested_height = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (button), "image-height"));
  if (requested_width || requested_height)
    {
      double scale = requested_width ? (double) requested_width / width :
                                       (double) requested_height / height;
      if (requested_height)
        scale = MIN (scale, (double) requested_height / height);
      width = CLAMP ((int) (width * scale + 0.5), 1, 4096);
      height = CLAMP ((int) (height * scale + 0.5), 1, 4096);
    }
  if (gtk_widget_has_css_class (button, "summary-icon"))
    {
      *minimum = *natural = orientation == GTK_ORIENTATION_HORIZONTAL ? width : height;
      return;
    }
  if (orientation == GTK_ORIENTATION_HORIZONTAL)
    {
      *minimum = 1;
      *natural = width;
      return;
    }

  int available = for_size < 0 ? width : MIN (width, for_size);
  *natural = MAX (1, (height * available + width / 2) / width);
  *minimum = for_size < 0 ? 1 : *natural;
}

static void
allocate_image (GtkWidget *button, int width, int height, int baseline)
{
  gtk_widget_allocate (gtk_button_get_child (GTK_BUTTON (button)), width, height, baseline, NULL);
}

static void
show_project (ProjectView *view)
{
  gtk_stack_set_visible_child_name (view->stack, "project");
  /* Focusing a selectable label selects its entire text on entry. */
  GtkWidget *scroll = gtk_stack_get_visible_child (view->stack);
  if (gtk_widget_get_mapped (scroll))
    gtk_widget_grab_focus (scroll);
}

static void
set_image (GtkButton *button, GdkPixbuf *pixbuf)
{
  g_autoptr (GdkTexture) texture = nuvashalauncher_texture_from_pixbuf (pixbuf);
  if (texture == NULL)
    return;

  GtkWidget *picture = gtk_picture_new_for_paintable (GDK_PAINTABLE (texture));
  gtk_picture_set_alternative_text (GTK_PICTURE (picture), gtk_button_get_label (button));
  if (gtk_widget_has_css_class (GTK_WIDGET (button), "video-preview"))
    {
      GtkWidget *overlay = gtk_overlay_new ();
      GtkWidget *play = gtk_image_new_from_icon_name ("media-playback-start-symbolic");
      gtk_image_set_pixel_size (GTK_IMAGE (play), 32);
      gtk_widget_set_halign (play, GTK_ALIGN_CENTER);
      gtk_widget_set_valign (play, GTK_ALIGN_CENTER);
      gtk_widget_add_css_class (play, "osd");
      gtk_widget_set_can_target (play, FALSE);
      gtk_overlay_set_child (GTK_OVERLAY (overlay), picture);
      gtk_overlay_add_overlay (GTK_OVERLAY (overlay), play);
      gtk_button_set_child (button, overlay);
    }
  else
    gtk_button_set_child (button, picture);
  gtk_widget_set_visible (GTK_WIDGET (button), TRUE);
  gtk_widget_set_layout_manager (GTK_WIDGET (button),
                                 gtk_custom_layout_new (image_request_mode, measure_image,
                                                        allocate_image));
}

typedef struct
{
  NuvashaLauncherProjectPage *page;
  GtkButton *button;
  char *fallback_url;
} ImageLoad;

static void
image_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer data)
{
  g_autofree ImageLoad *load = data;
  g_autoptr (NuvashaLauncherProjectPage) view = load->page;
  g_autofree char *fallback_url = g_steal_pointer (&load->fallback_url);
  g_autoptr (GdkPixbuf) pixbuf = nuvashalauncher_project_image_load_finish (result, NULL);
  if (view->cancel == NULL || g_cancellable_is_cancelled (view->cancel))
    return;

  /* Some videos have no HD thumbnail. Keep the same pending slot until
   * the smaller widescreen thumbnail has also finished loading. */
  if (!pixbuf && fallback_url)
    {
      GCancellable *cancel = view->cancel;
      load->page = g_steal_pointer (&view);
      nuvashalauncher_task_scope_release_when_done (
        nuvashalauncher_project_image_load_async (fallback_url, image_ready, g_steal_pointer (&load)),
        cancel);
      return;
    }
  if (pixbuf)
    set_image (load->button, pixbuf);
  /* Failed downloads keep their fallback and still complete the page. */
  if (--view->pending_images == 0)
    show_project (view);
}

static int
image_dimension (xmlNode *node, const char *name, int *percent)
{
  xmlChar *value = xmlGetProp (node, BAD_CAST name);
  if (!value)
    return 0;

  char *unit = NULL;
  gint64 size = g_ascii_strtoll ((char *) value, &unit, 10);
  g_strstrip (unit);
  if (percent && g_str_equal (unit, "%") && size > 0 && size <= 100)
    *percent = (int) size;
  gboolean pixels = *unit == '\0' || g_ascii_strcasecmp (unit, "px") == 0;
  xmlFree (value);
  return pixels && size > 0 && size <= 4096 ? (int) size : 0;
}

/* The scrolled viewport supplies the available width even before the wrap
 * box measures its children. Recalculate when the browser is resized. */
static void
update_percent_width (GtkAdjustment *adjustment, GParamSpec *pspec G_GNUC_UNUSED,
                      GtkWidget *button)
{
  GtkWidget *viewport = gtk_widget_get_ancestor (button, GTK_TYPE_VIEWPORT);
  if (!viewport)
    return;
  GtkWidget *content = gtk_viewport_get_child (GTK_VIEWPORT (viewport));
  int available = gtk_adjustment_get_page_size (adjustment) -
                  gtk_widget_get_margin_start (content) - gtk_widget_get_margin_end (content);
  int percent = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (button), "image-percent"));
  int width = MAX (1, (available * percent + 50) / 100);
  g_object_set_data (G_OBJECT (button), "image-width", GINT_TO_POINTER (width));
  gtk_widget_queue_resize (button);
}

static GtkWidget *
image_button (xmlNode *node, const char *url, const char *alt, const char *link)
{
  xmlChar *title = xmlGetProp (node, BAD_CAST "title");
  const char *label = alt && *alt ? alt : (const char *) title;
  gboolean video = xmlStrEqual (node->name, BAD_CAST "iframe");
  if (!label || !*label)
    label = video ? _("Watch on YouTube") : _("View image");
  g_autofree char *caption = video ? g_strconcat ("▶  ", label, NULL) : NULL;
  GtkWidget *button = gtk_link_button_new_with_label (web_url (link) ? link : url,
                                                       video ? caption : label);
  if (title)
    gtk_widget_set_tooltip_text (button, (const char *) title);
  xmlFree (title);
  gtk_label_set_wrap (GTK_LABEL (gtk_button_get_child (GTK_BUTTON (button))), TRUE);
  gtk_widget_add_css_class (button, "nuvashalauncher-project-image");
  if (video)
    gtk_widget_add_css_class (button, "video-preview");
  gtk_widget_set_valign (button, GTK_ALIGN_CENTER);
  return button;
}

typedef struct {
  GtkBox *body;
  AdwWrapBox *image_row;
  ProjectView *page;
} Document;

static void
append_image (Document *view, xmlNode *node, const char *url, const char *alt, const char *link,
              GtkAlign alignment, GtkBox *summary, const char *fallback_url)
{
  /* Release notes do not trigger automatic third-party image requests. */
  if (!view->page)
    {
      if (alt && *alt)
        gtk_box_append (view->body, wrapped_label (alt));
      return;
    }
  if (!web_url (url))
    return;
  GtkWidget *button = image_button (node, url, alt, link);

  int percent = 0;
  int width = image_dimension (node, "width", &percent);
  /* Paragraphs have no fixed height for a percentage to resolve against. */
  int height = image_dimension (node, "height", NULL);
  if (summary)
    {
      /* Keep a header icon compact even for a full-resolution source. */
      int limit = width || height ? 96 : 40;
      width = width ? MIN (width, limit) : limit;
      height = height ? MIN (height, limit) : limit;
      gtk_widget_add_css_class (button, "summary-icon");
      if (!web_url (link))
        {
          gtk_widget_set_can_target (button, FALSE);
          gtk_widget_set_focusable (button, FALSE);
        }
    }
  g_object_set_data (G_OBJECT (button), "image-width", GINT_TO_POINTER (width));
  g_object_set_data (G_OBJECT (button), "image-height", GINT_TO_POINTER (height));

  if (summary)
    {
      gtk_widget_set_visible (button, FALSE);
      gtk_box_prepend (summary, button);
    }
  else
    {
      float align = alignment == GTK_ALIGN_CENTER ? 0.5f : alignment == GTK_ALIGN_END ? 1.f : 0.f;
      if (view->image_row == NULL || adw_wrap_box_get_align (view->image_row) != align)
        {
          view->image_row = ADW_WRAP_BOX (adw_wrap_box_new ());
          adw_wrap_box_set_wrap_policy (view->image_row, ADW_WRAP_NATURAL);
          adw_wrap_box_set_align (view->image_row, align);
          adw_wrap_box_set_child_spacing (view->image_row, 6);
          adw_wrap_box_set_line_spacing (view->image_row, 6);
          gtk_box_append (view->body, GTK_WIDGET (view->image_row));
        }
      adw_wrap_box_append (view->image_row, button);
      if (percent)
        {
          GtkWidget *scroll = gtk_widget_get_ancestor (button, GTK_TYPE_SCROLLED_WINDOW);
          if (scroll)
            {
              GtkAdjustment *adjustment =
                gtk_scrolled_window_get_hadjustment (GTK_SCROLLED_WINDOW (scroll));
              g_object_set_data (G_OBJECT (button), "image-percent", GINT_TO_POINTER (percent));
              g_signal_connect_object (adjustment, "notify::page-size",
                                       G_CALLBACK (update_percent_width), button, 0);
              update_percent_width (adjustment, NULL, button);
            }
        }
    }

  if (view->page->pending_images >= 24 || !g_str_has_prefix (url, "https://"))
    return;

  ImageLoad *load = g_new (ImageLoad, 1);
  load->page = g_object_ref (view->page);
  load->button = GTK_BUTTON (button);
  load->fallback_url = g_strdup (fallback_url);
  view->page->pending_images++;
  nuvashalauncher_task_scope_release_when_done (
    nuvashalauncher_project_image_load_async (url, image_ready, load),
    view->page->cancel);
}

#define MAX_HTML_RENDER_DEPTH 64u

typedef struct
{
  Document *view;
  GString *markup;
  const char *link;
  gboolean bold, italic, code, strike, pre;
  int baseline_shift;
  GtkBox *summary;
  GtkAlign alignment;
  guint heading;
  guint depth;
} Paragraph;

static void
flush_text (Paragraph *p)
{
  if (!p->pre)
    {
      g_strchomp (p->markup->str);
      g_string_truncate (p->markup, strlen (p->markup->str));
    }
  if (p->markup->len == 0)
    return;
  GtkWidget *label = wrapped_label (NULL);
  gtk_label_set_markup (GTK_LABEL (label), p->markup->str);
  if (p->alignment == GTK_ALIGN_CENTER || p->alignment == GTK_ALIGN_END)
    {
      gboolean centered = p->alignment == GTK_ALIGN_CENTER;
      gtk_label_set_xalign (GTK_LABEL (label), centered ? 0.5f : 1.f);
      gtk_label_set_justify (GTK_LABEL (label), centered ? GTK_JUSTIFY_CENTER : GTK_JUSTIFY_RIGHT);
    }
  if (p->summary)
    {
      gtk_label_set_selectable (GTK_LABEL (label), FALSE);
      if (!gtk_widget_get_first_child (GTK_WIDGET (p->view->body)))
        gtk_widget_add_css_class (label, "heading");
    }
  else if (p->pre)
    gtk_widget_add_css_class (label, "nuvashalauncher-project-code");
  else if (p->heading)
    {
      const char *classes[] = { "title-1", "title-2", "title-3", "title-4" };
      gtk_widget_add_css_class (label, classes[MIN (p->heading, G_N_ELEMENTS (classes)) - 1]);
      if (gtk_widget_get_first_child (GTK_WIDGET (p->view->body)))
        gtk_widget_set_margin_top (label, 6);
    }
  GtkWidget *previous = p->view->image_row ?
    gtk_widget_get_last_child (GTK_WIDGET (p->view->image_row)) : NULL;
  if (p->link && GTK_IS_LINK_BUTTON (previous) &&
      g_str_equal (p->link, gtk_link_button_get_uri (GTK_LINK_BUTTON (previous))))
    {
      gtk_widget_set_valign (label, GTK_ALIGN_CENTER);
      adw_wrap_box_append (p->view->image_row, label);
    }
  else
    gtk_box_append (p->view->body, label);
  p->view->image_row = NULL;
  g_string_truncate (p->markup, 0);
}

static const char *
paragraph_text_start (Paragraph *p, const char *text)
{
  const char *start = text;
  int spaces = 0;
  if (!p->pre)
    while (*start && g_unichar_isspace (g_utf8_get_char (start)))
      {
        if (g_utf8_get_char (start) == 0xa0)
          spaces++;
        start = g_utf8_next_char (start);
      }
  if (!*start)
    {
      if (p->view->image_row && spaces)
        adw_wrap_box_set_child_spacing (p->view->image_row, 6 + 4 * MIN (spaces, 16));
      if (p->markup->len && !g_ascii_isspace (p->markup->str[p->markup->len - 1]))
        g_string_append_c (p->markup, ' ');
      return NULL;
    }
  return !p->markup->len || p->markup->str[p->markup->len - 1] == '\n' ? start : text;
}

/* Only emit our own GTK markup. Each run is balanced so an image can
 * split a paragraph even inside nested emphasis or a link. */
static void
append_text (Paragraph *p, const char *text)
{
  text = paragraph_text_start (p, text);
  if (text == NULL)
    return;
  g_autofree char *escaped = g_markup_escape_text (text, -1);
  if (!p->pre && !p->code)
    {
      /* HTML source indentation and Markdown soft breaks occupy one space. */
      char *out = escaped;
      for (const char *in = escaped; *in; in++)
        {
          if (!g_ascii_isspace (*in))
            *out++ = *in;
          else if (out == escaped || out[-1] != ' ')
            *out++ = ' ';
        }
      *out = '\0';
    }
  if (p->link)
    {
      g_autofree char *anchor = g_markup_printf_escaped ("<a href=\"%s\">", p->link);
      g_string_append (p->markup, anchor);
    }
  if (p->baseline_shift)
    g_string_append_printf (p->markup, "<span size=\"small\" rise=\"%d\">",
                            p->baseline_shift * PANGO_SCALE);
  const struct { gboolean active; const char *open, *close; } styles[] = {
    { p->bold, "<b>", "</b>" }, { p->italic, "<i>", "</i>" },
    { p->code, "<tt>", "</tt>" }, { p->strike, "<s>", "</s>" },
  };
  for (guint i = 0; i < G_N_ELEMENTS (styles); i++)
    if (styles[i].active)
      g_string_append (p->markup, styles[i].open);
  g_string_append (p->markup, escaped);
  for (guint i = G_N_ELEMENTS (styles); i > 0; i--)
    if (styles[i - 1].active)
      g_string_append (p->markup, styles[i - 1].close);
  if (p->baseline_shift)
    g_string_append (p->markup, "</span>");
  if (p->link)
    g_string_append (p->markup, "</a>");
}

static gboolean
tag (xmlNode *node, const char *name)
{
  return xmlStrEqual (node->name, BAD_CAST name);
}

static GtkAlign
content_alignment (xmlNode *node)
{
  for (; node && node->type == XML_ELEMENT_NODE; node = node->parent)
    {
      xmlChar *align = xmlGetProp (node, BAD_CAST "align");
      if (align)
        {
          GtkAlign value = GTK_ALIGN_START;
          if (xmlStrcasecmp (align, BAD_CAST "center") == 0)
            value = GTK_ALIGN_CENTER;
          else if (xmlStrcasecmp (align, BAD_CAST "right") == 0)
            value = GTK_ALIGN_END;
          xmlFree (align);
          return value;
        }
      xmlChar *style = xmlGetProp (node, BAD_CAST "style");
      if (style)
        {
          g_auto (GStrv) declarations = g_strsplit ((char *) style, ";", -1);
          xmlFree (style);
          for (guint i = 0; declarations[i]; i++)
            {
              g_auto (GStrv) rule = g_strsplit (declarations[i], ":", 2);
              if (!rule[0] || !rule[1] || g_ascii_strcasecmp (g_strstrip (rule[0]), "text-align"))
                continue;
              const char *value = g_strstrip (rule[1]);
              if (!g_ascii_strcasecmp (value, "center"))
                return GTK_ALIGN_CENTER;
              if (!g_ascii_strcasecmp (value, "right"))
                return GTK_ALIGN_END;
              if (!g_ascii_strcasecmp (value, "left"))
                return GTK_ALIGN_START;
            }
        }
      if (tag (node, "center"))
        return GTK_ALIGN_CENTER;
    }
  return GTK_ALIGN_START;
}

static void render_nodes (Paragraph style, xmlNode *nodes);

static void
render_details (Paragraph style, xmlNode *node)
{
  flush_text (&style);
  Document *view = style.view;
  GtkBox *parent = view->body;
  GtkExpander *expander = GTK_EXPANDER (gtk_expander_new (_("Details")));
  gtk_widget_add_css_class (GTK_WIDGET (expander), "card");
  gtk_widget_add_css_class (GTK_WIDGET (expander), "nuvashalauncher-project-section");
  gtk_expander_set_expanded (expander, xmlHasProp (node, BAD_CAST "open") != NULL);
  gtk_box_append (parent, GTK_WIDGET (expander));

  /* The summary can itself contain formatted text, links and images. */
  xmlNode *summary = xmlFirstElementChild (node);
  if (summary && tag (summary, "summary"))
    {
      view->image_row = NULL;
      view->body = GTK_BOX (gtk_box_new (GTK_ORIENTATION_VERTICAL, 4));
      Paragraph title = style;
      title.summary = GTK_BOX (gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12));
      gtk_widget_set_margin_start (GTK_WIDGET (title.summary), 10);
      gtk_widget_set_valign (GTK_WIDGET (view->body), GTK_ALIGN_CENTER);
      gtk_box_append (title.summary, GTK_WIDGET (view->body));
      gtk_expander_set_label_widget (expander, GTK_WIDGET (title.summary));
      render_nodes (title, summary->children);
      flush_text (&title);
      if (!gtk_widget_get_first_child (GTK_WIDGET (view->body)))
        {
          /* Image-only summaries still need a usable title while loading. */
          xmlNode *image = xmlFirstElementChild (summary);
          xmlChar *alt = image ? xmlGetProp (image, BAD_CAST "alt") : NULL;
          const char *text = alt && *alt ? (const char *) alt : _("Details");
          gtk_box_append (view->body, gtk_label_new (text));
          xmlFree (alt);
        }
    }

  view->image_row = NULL;
  view->body = GTK_BOX (gtk_box_new (GTK_ORIENTATION_VERTICAL, 12));
  gtk_widget_add_css_class (GTK_WIDGET (view->body), "nuvashalauncher-section-content");
  gtk_expander_set_child (expander, GTK_WIDGET (view->body));
  render_nodes (style, node->children);
  flush_text (&style);
  view->body = parent;
  view->image_row = NULL;
}

static void
render_list (Paragraph style, xmlNode *node)
{
  flush_text (&style);
  Document *view = style.view;
  GtkBox *parent = view->body;
  GtkBox *list = GTK_BOX (gtk_box_new (GTK_ORIENTATION_VERTICAL, 6));
  gtk_box_append (parent, GTK_WIDGET (list));
  gtk_widget_set_margin_start (GTK_WIDGET (list), 8);
  guint64 number = 1;
  gboolean ordered = tag (node, "ol");
  if (ordered)
    {
      xmlChar *start = xmlGetProp (node, BAD_CAST "start");
      if (start)
        g_ascii_string_to_unsigned ((char *) start, 10, 0, G_MAXUINT, &number, NULL);
      xmlFree (start);
    }

  for (xmlNode *item = xmlFirstElementChild (node); item; item = xmlNextElementSibling (item))
    {
      if (!tag (item, "li"))
        continue;
      GtkBox *row = GTK_BOX (gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8));
      gtk_box_append (list, GTK_WIDGET (row));
      g_autofree char *index = ordered ? g_strdup_printf ("%" G_GUINT64_FORMAT ".", number++) : NULL;
      GtkWidget *marker = gtk_label_new (ordered ? index : "•");
      gtk_widget_set_valign (marker, GTK_ALIGN_START);
      gtk_box_append (row, marker);

      view->body = GTK_BOX (gtk_box_new (GTK_ORIENTATION_VERTICAL, 6));
      gtk_widget_set_hexpand (GTK_WIDGET (view->body), TRUE);
      gtk_box_append (row, GTK_WIDGET (view->body));
      view->image_row = NULL;
      render_nodes (style, item->children);
      flush_text (&style);
    }
  view->body = parent;
  view->image_row = NULL;
}

static void
render_video (Paragraph style, xmlNode *node)
{
  xmlChar *src = xmlGetProp (node, BAD_CAST "src");
  if (!src)
    return;
  g_autoptr (GUri) uri = g_uri_parse ((char *) src, G_URI_FLAGS_NONE, NULL);
  xmlFree (src);
  if (!uri || !g_uri_get_host (uri) ||
      (g_ascii_strcasecmp (g_uri_get_host (uri), "www.youtube.com") != 0 &&
       g_ascii_strcasecmp (g_uri_get_host (uri), "www.youtube-nocookie.com") != 0) ||
      !g_str_has_prefix (g_uri_get_path (uri), "/embed/"))
    return;
  const char *id = g_uri_get_path (uri) + strlen ("/embed/");
  if (strlen (id) != 11 || !g_regex_match_simple ("^[a-zA-Z0-9_-]+$", id, 0, 0))
    return;

  flush_text (&style);
  style.view->image_row = NULL;
  g_autofree char *preview = g_strdup_printf ("https://i.ytimg.com/vi/%s/maxresdefault.jpg", id);
  g_autofree char *fallback = g_strdup_printf ("https://i.ytimg.com/vi/%s/mqdefault.jpg", id);
  g_autofree char *watch = g_strdup_printf ("https://www.youtube.com/watch?v=%s", id);
  append_image (style.view, node, preview, NULL, watch, GTK_ALIGN_CENTER, NULL, fallback);
  style.view->image_row = NULL;
}

static void
render_quote (Paragraph style, xmlNode *node)
{
  flush_text (&style);
  GtkBox *parent = style.view->body;
  GtkWidget *quote = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
  gtk_widget_add_css_class (quote, "nuvashalauncher-project-quote");
  gtk_box_append (parent, quote);
  style.view->body = GTK_BOX (quote);
  style.view->image_row = NULL;
  render_nodes (style, node->children);
  flush_text (&style);
  style.view->body = parent;
  style.view->image_row = NULL;
}

static void
render_spacing (Paragraph *style, xmlNode *node)
{
  if (tag (node, "br"))
    {
      if (style->summary)
        flush_text (style);
      else if (style->view->image_row && !style->markup->len)
        style->view->image_row = NULL;
      else
        g_string_append_c (style->markup, '\n');
    }
  if (tag (node, "hr"))
    gtk_box_append (style->view->body, gtk_separator_new (GTK_ORIENTATION_HORIZONTAL));
  if ((tag (node, "td") || tag (node, "th")) && style->markup->len)
    g_string_append (style->markup, "   │   ");
}

static void
apply_inline_style (Paragraph *child, xmlNode *node)
{
  static const char *const bold[] = { "b", "strong", "th", NULL };
  static const char *const italic[] = { "i", "em", NULL };
  static const char *const strike[] = { "del", "s", NULL };
  const char *name = (const char *) node->name;
  child->bold |= g_strv_contains (bold, name);
  child->italic |= g_strv_contains (italic, name);
  if (tag (node, "sup"))
    child->baseline_shift = 3;
  if (tag (node, "sub"))
    child->baseline_shift = -2;
  child->pre |= tag (node, "pre");
  child->code |= child->pre || tag (node, "code");
  child->strike |= g_strv_contains (strike, name);
}

static void
render_element (Paragraph style, xmlNode *node)
{
  static const char *const blocks[] = { "center", "p", "div", "pre", "tr", "hr", NULL };
  Paragraph child = style;
  gboolean heading = node->name[0] == 'h' && g_ascii_isdigit (node->name[1]);
  gboolean block = heading || g_strv_contains (blocks, (const char *) node->name);
  if (block)
    {
      flush_text (&style);
      style.view->image_row = NULL;
      child.alignment = content_alignment (node);
    }
  if (heading)
    child.heading = node->name[1] - '0';
  render_spacing (&style, node);
  apply_inline_style (&child, node);

  xmlChar *href = NULL;
  if (tag (node, "a"))
    {
      href = xmlGetProp (node, BAD_CAST "href");
      child.link = web_url ((char *) href) ? (char *) href : NULL;
    }
  if (tag (node, "img"))
    {
      flush_text (&style);
      xmlChar *src = xmlGetProp (node, BAD_CAST "src");
      xmlChar *alt = xmlGetProp (node, BAD_CAST "alt");
      append_image (style.view, node, (char *) src, (char *) alt, style.link,
                    content_alignment (node), style.summary, NULL);
      xmlFree (src);
      xmlFree (alt);
    }
  render_nodes (child, node->children);
  if (child.link && href && child.view->image_row && child.markup->len &&
      xmlFirstElementChild (node) && tag (xmlFirstElementChild (node), "img"))
    flush_text (&child);
  xmlFree (href);
  if (block)
    {
      flush_text (&child);
      style.view->image_row = NULL;
    }
}

static void
render_nodes (Paragraph style, xmlNode *nodes)
{
  static const char *const ignored[] = { "script", "style", "head", NULL };
  if (style.depth >= MAX_HTML_RENDER_DEPTH)
    return;
  style.depth++;

  for (xmlNode *node = nodes; node; node = node->next)
    {
      if (node->type == XML_TEXT_NODE)
        append_text (&style, (const char *) node->content);
      else if (node->type != XML_ELEMENT_NODE || g_strv_contains (ignored, (const char *) node->name))
        continue;
      else if (tag (node, "blockquote"))
        render_quote (style, node);
      else if (tag (node, "iframe"))
        render_video (style, node);
      else if (tag (node, "ol") || tag (node, "ul"))
        render_list (style, node);
      else if (tag (node, "details"))
        render_details (style, node);
      else if (tag (node, "summary") && tag (node->parent, "details") &&
               node == xmlFirstElementChild (node->parent))
        continue;
      else
        render_element (style, node);
    }
}

static void
collect_html (const char *part, MD_SIZE length, void *data)
{
  g_string_append_len (data, part, length);
}

static void
render_document (Document *view, const char *body, gboolean markdown)
{
  if (body == NULL || !*body)
    return;
  g_autoptr (GString) html = g_string_new ("<html><body>");
  int status = 0;
  if (markdown)
    status = md_html (body, strlen (body), collect_html, html, MD_DIALECT_GITHUB, 0);
  else
    g_string_append (html, body);
  g_string_append (html, "</body></html>");
  htmlDocPtr doc = status == 0 ?
    htmlReadMemory (html->str, html->len, NULL, "UTF-8",
                    HTML_PARSE_NONET | HTML_PARSE_NOERROR | HTML_PARSE_NOWARNING) : NULL;
  if (doc == NULL)
    {
      gtk_box_append (view->body, wrapped_label (body));
      return;
    }
  g_autoptr (GString) markup = g_string_new (NULL);
  Paragraph paragraph = { .view = view, .markup = markup };
  render_nodes (paragraph, xmlDocGetRootElement (doc));
  flush_text (&paragraph);
  xmlFreeDoc (doc);
}

static void
render_description (ProjectView *page, const char *body, gboolean markdown)
{
  Document document = { .body = page->body, .page = page };
  render_document (&document, body, markdown);
}

void
nuvashalauncher_render_release_notes (GtkBox *box, const char *body, gboolean markdown)
{
  Document document = { .body = box };
  render_document (&document, body, markdown);
}

static void load_project (ProjectView *view);

static void
add_project_links (ProjectView *view,
                   const char  *source_url,
                   const char  *issues_url,
                   const char  *wiki_url,
                   const char  *patreon_url)
{
  if (view->links_bar == NULL || view->links_added)
    return;
  const struct {
    const char *url;
    const char *label;
  } links[] = {
    { source_url,  _("Source") },
    { issues_url,  _("Issues") },
    { patreon_url, _("Donate on Patreon") },
    { wiki_url,    _("Wiki") },
  };
  for (gsize i = 0; i < G_N_ELEMENTS (links); i++)
    {
      if (!web_url (links[i].url))
        continue;
      GtkWidget *btn = gtk_link_button_new_with_label (links[i].url, links[i].label);
      gtk_box_append (view->links_bar, btn);
      view->links_added = TRUE;
    }
}

static void
show_project_error (ProjectView *view)
{
  gtk_box_append (view->body, wrapped_label (_("Could not load project details.")));
  GtkWidget *retry = gtk_button_new_with_label (_("Retry"));
  gtk_widget_set_halign (retry, GTK_ALIGN_CENTER);
  g_signal_connect_object (retry, "clicked", G_CALLBACK (load_project), view, G_CONNECT_SWAPPED);
  gtk_box_append (view->body, retry);
}

static void
project_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer data)
{
  g_autoptr (NuvashaLauncherProjectPage) view = NUVASHALAUNCHER_PROJECT_PAGE (data);
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherModrinthDetails) details =
    nuvashalauncher_modrinth_details_finish (result, &error);
  if (view->cancel == NULL || g_cancellable_is_cancelled (view->cancel) || view->body == NULL)
    return;

  if (details == NULL)
    show_project_error (view);
  else
    {
      render_description (view, details->body, TRUE);
      add_project_links (view, details->source_url, details->issues_url,
                         details->wiki_url, details->patreon_url);
    }

  if (view->pending_images == 0)
    show_project (view);
}

static void
cf_project_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer data)
{
  g_autoptr (NuvashaLauncherProjectPage) view = NUVASHALAUNCHER_PROJECT_PAGE (data);
  g_autoptr (GError) error = NULL;
  g_autofree char *html = nuvashalauncher_curseforge_description_finish (result, &error);
  if (view->cancel == NULL || g_cancellable_is_cancelled (view->cancel) || view->body == NULL)
    return;

  if (html == NULL)
    show_project_error (view);
  else
    render_description (view, html, FALSE);

  if (view->pending_images == 0)
    show_project (view);
}

static void
cf_project_links_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer data)
{
  g_autoptr (NuvashaLauncherProjectPage) view = NUVASHALAUNCHER_PROJECT_PAGE (data);
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) projects =
    nuvashalauncher_curseforge_mods_by_ids_finish (result, &error);
  if (view->cancel == NULL || g_cancellable_is_cancelled (view->cancel) ||
      projects == NULL || projects->len == 0)
    return;

  NuvashaLauncherCurseforgeProject *p = g_ptr_array_index (projects, 0);
  add_project_links (view, p->source_url, p->issues_url, p->wiki_url, NULL);
}

static void
load_project (ProjectView *view)
{
  gtk_stack_set_visible_child_name (view->stack, "loading");
  GtkWidget *child;
  while ((child = gtk_widget_get_first_child (GTK_WIDGET (view->body))))
    gtk_box_remove (view->body, child);

  g_autoptr (NuvashaLauncherTaskScope) operation = NULL;
  if (view->is_curseforge)
    {
      guint mod_id = (guint) g_ascii_strtoull (view->id, NULL, 10);
      operation = nuvashalauncher_curseforge_description_async (
        mod_id, cf_project_ready, g_object_ref (view));
      if (!view->links_added && mod_id > 0)
        {
          g_autoptr (NuvashaLauncherTaskScope) links_op =
            nuvashalauncher_curseforge_mods_by_ids_async (
              &mod_id, 1, cf_project_links_ready, g_object_ref (view));
          nuvashalauncher_task_scope_follow_cancellable (links_op, view->cancel);
        }
    }
  else
    {
      operation = nuvashalauncher_modrinth_details_async (
        view->id, project_ready, g_object_ref (view));
    }
  nuvashalauncher_task_scope_follow_cancellable (operation, view->cancel);
}

void
nuvashalauncher_modrinth_project_present (GtkWidget *parent,
                                         const NuvashaLauncherCatalogProject *project)
{
  /* Datapacks have their own nested navigation inside Worlds. Use the
   * browser's outer view so Back returns to that exact world and search. */
  AdwNavigationView *navigation = NULL;
  for (GtkWidget *widget = parent; widget && !ADW_IS_DIALOG (widget);
       widget = gtk_widget_get_parent (widget))
    if (ADW_IS_NAVIGATION_VIEW (widget))
      navigation = ADW_NAVIGATION_VIEW (widget);
  g_return_if_fail (navigation != NULL);

  NuvashaLauncherProjectPage *page = g_object_new (
    NUVASHALAUNCHER_TYPE_PROJECT_PAGE,
    "title", project->title ? project->title : _("Project details"),
    NULL);

  if (project->description && *project->description)
    {
      gtk_label_set_text (page->summary_label, project->description);
      gtk_widget_set_visible (GTK_WIDGET (page->summary_label), TRUE);
    }

  gboolean is_cf = project->provider == NUVASHALAUNCHER_PROVIDER_CURSEFORGE;
  page->id = g_strdup (project->project_id);
  page->is_curseforge = is_cf;

  g_autofree char *url = nuvashalauncher_catalog_project_url (
    project->provider,
    project->project_id);
  GtkWidget *open = gtk_link_button_new_with_label (
    url, is_cf ? _("Open on CurseForge") : _("Open on Modrinth"));
  gtk_box_append (page->links_bar, open);

  adw_navigation_view_push (navigation, ADW_NAVIGATION_PAGE (page));
  load_project (page);
}
