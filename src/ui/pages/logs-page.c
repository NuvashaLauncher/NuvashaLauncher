/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "logs-page.h"
#include "i18n.h"
#include "ui-feedback.h"

#include <gdk/gdkevents.h>
#include <string.h>

/* Use GTK's entry theme for the text and its in-field controls. */
#define LOG_TYPE_SEARCH_FIELD (log_search_field_get_type ())
G_DECLARE_FINAL_TYPE (LogSearchField, log_search_field, NUVASHALAUNCHER,
                      LOG_SEARCH_FIELD, GtkBox)

struct _LogSearchField
{
  GtkBox parent_instance;
};

G_DEFINE_FINAL_TYPE (LogSearchField, log_search_field, GTK_TYPE_BOX)

static void
log_search_field_class_init (LogSearchFieldClass *klass)
{
  gtk_widget_class_set_css_name (GTK_WIDGET_CLASS (klass), "entry");
}

static void
log_search_field_init (LogSearchField *self)
{
  gtk_widget_add_css_class (GTK_WIDGET (self), "search");
  gtk_box_set_spacing (GTK_BOX (self), 6);
}

#define LOG_LINE_TYPE_ITEM (log_line_item_get_type ())
G_DECLARE_FINAL_TYPE (LogLineItem, log_line_item, NUVASHALAUNCHER, LOG_LINE_ITEM, GObject)

struct _LogLineItem
{
  GObject parent_instance;
  char *text;
  char *folded;
  GString *folding;
  gsize text_len;
  gsize fold_offset;
  GArray *folded_offsets;
  gboolean is_ascii;
  gboolean is_error;
};

G_DEFINE_FINAL_TYPE (LogLineItem, log_line_item, G_TYPE_OBJECT)

static void
log_line_item_finalize (GObject *object)
{
  LogLineItem *self = NUVASHALAUNCHER_LOG_LINE_ITEM (object);

  g_free (self->text);
  g_free (self->folded);
  if (self->folding != NULL)
    g_string_free (self->folding, TRUE);
  g_clear_pointer (&self->folded_offsets, g_array_unref);
  G_OBJECT_CLASS (log_line_item_parent_class)->finalize (object);
}

static void
log_line_item_class_init (LogLineItemClass *klass)
{
  G_OBJECT_CLASS (klass)->finalize = log_line_item_finalize;
}

static void
log_line_item_init (LogLineItem *self G_GNUC_UNUSED)
{
}

static LogLineItem *
log_line_item_new (char *text_take, gboolean is_error)
{
  LogLineItem *item = g_object_new (LOG_LINE_TYPE_ITEM, NULL);

  item->text = text_take;
  item->text_len = strlen (text_take);
  item->is_error = is_error;
  return item;
}

typedef struct
{
  guint64 line;
  guint offset;
} LogMatch;

struct _NuvashaLauncherLogsPage
{
  GtkBox parent_instance;

  NuvashaLauncher *launcher;

  GtkLabel *state;
  GtkLabel *detail;
  GtkButton *copy;
  GtkButton *clear;
  GtkButton *open;
  GtkListView *view;
  GtkScrolledWindow *scroller;
  AdwClamp *search_bar;
  GtkWidget *search_spacer;
  GtkWidget *search_entry;
  GtkWidget *search_clear;
  GtkLabel *match_count;
  GtkWidget *match_arrows;
  GtkButton *search_button;
  GtkBox *bar;
  GtkBox *actions_box;
  AdwHeaderBar *header_bar;

  GListStore *store;
  GtkNoSelection *selection;
  char *search_query_folded;
  GPtrArray *bound_rows;

  gboolean following;
  gboolean auto_scrolling;
  guint scroll_idle;
  guint search_timer;
  guint search_idle;
  guint match_scroll_tick;
  guint match_scroll_frames;
  GArray *matches;
  guint64 first_line;
  guint match_head;
  guint64 next_line;
  guint64 backfill_next;
  GArray *line_matches;
  guint index_offset;
  guint current_match;
  gboolean jump_on_index;
  gulong first_map_handler;
};

G_DEFINE_FINAL_TYPE (NuvashaLauncherLogsPage, nuvashalauncher_logs_page, GTK_TYPE_BOX)

static void scroll_to_end (NuvashaLauncherLogsPage *self);
static void schedule_match_index (NuvashaLauncherLogsPage *self);
static void update_match_controls (NuvashaLauncherLogsPage *self);

static gboolean
scroll_to_end_idle (gpointer user_data)
{
  NuvashaLauncherLogsPage *self = NUVASHALAUNCHER_LOGS_PAGE (user_data);

  self->scroll_idle = 0;
  if (self->following && self->search_query_folded == NULL)
    scroll_to_end (self);

  return G_SOURCE_REMOVE;
}

static void
schedule_scroll_to_end (NuvashaLauncherLogsPage *self)
{
  if (self->scroll_idle == 0 && self->search_query_folded == NULL)
    self->scroll_idle = g_idle_add_full (G_PRIORITY_DEFAULT_IDLE,
                                         scroll_to_end_idle,
                                         g_object_ref (self),
                                         g_object_unref);
}

/* Launcher lines carry internal stream tags and some Minecraft versions
 * emit Log4j XML records. Keep those details for diagnostics internally,
 * but show the readable message in the log view. */
static char *
display_line (const char *line, gboolean *out_is_error)
{
  const char *body = NULL;
  const char *tag_start = NULL;
  const char *tag_end = NULL;
  g_autofree char *formatted = NULL;
  gboolean is_error = FALSE;

  if (out_is_error != NULL)
    *out_is_error = FALSE;

  if (line == NULL)
    return NULL;

  formatted = g_strdup (line);

  if (strlen (line) >= 10 && line[2] == ':' && line[5] == ':' &&
      line[8] == ' ' && line[9] == '[')
    {
      tag_start = line + 9;
      tag_end = strchr (tag_start, ']');

      if (tag_end != NULL && tag_end[1] == ' ')
        {
          body = tag_end + 2;

          if (g_str_has_prefix (tag_start, "[stdout]") ||
              g_str_has_prefix (tag_start, "[state]"))
            {
              g_free (g_steal_pointer (&formatted));
              formatted = g_strdup_printf ("%.8s %s", line, body);
            }
          else if (g_str_has_prefix (tag_start, "[stderr]"))
            {
              g_free (g_steal_pointer (&formatted));
              formatted = g_strdup_printf ("%.8s [error] %s", line, body);
              is_error = TRUE;
            }
        }
    }

  body = formatted;
  if (strlen (formatted) >= 10 && formatted[8] == ' ')
    body = formatted + 9;
  while (*body == ' ' || *body == '\t')
    body++;

  if (g_str_has_prefix (body, "<log4j:Event ") ||
      g_str_equal (body, "</log4j:Event>") ||
      g_str_equal (body, "</log4j:Message>"))
    return NULL;

  if (g_str_has_prefix (body, "<log4j:Message><![CDATA["))
    body += strlen ("<log4j:Message><![CDATA[");

  {
    const char *suffix = strstr (body, "]]></log4j:Message>");

    if (suffix != NULL)
      {
        char *xml_line = g_strdup_printf ("%.8s %.*s", formatted,
                                          (int) (suffix - body), body);
        if (!is_error &&
            (strstr (xml_line, "[error]") != NULL ||
             strstr (xml_line, "/ERROR]") != NULL ||
             strstr (xml_line, "[STDERR]") != NULL))
          is_error = TRUE;
        if (out_is_error != NULL)
          *out_is_error = is_error;
        return xml_line;
      }
  }

  if (!is_error &&
      (strstr (formatted, "[error]") != NULL ||
       strstr (formatted, "/ERROR]") != NULL ||
       strstr (formatted, "[STDERR]") != NULL))
    is_error = TRUE;

  if (out_is_error != NULL)
    *out_is_error = is_error;

  return g_steal_pointer (&formatted);
}

static LogLineItem *
create_log_line_item (const char *raw_line)
{
  gboolean is_error = FALSE;
  char *text = display_line (raw_line, &is_error);

  if (text == NULL || *text == '\0')
    {
      g_free (text);
      return NULL;
    }

  return log_line_item_new (text, is_error);
}

/* ---------------------------------------------------------- *
 * Search matching and highlighting
 * ---------------------------------------------------------- */

static gboolean
fold_log_line_step (LogLineItem *item)
{
  const gsize chunk_size = 16 * 1024;

  if (item->folded != NULL)
    return TRUE;
  if (item->text_len <= chunk_size)
    {
      item->is_ascii = g_str_is_ascii (item->text);
      item->folded = item->is_ascii
        ? g_ascii_strdown (item->text, -1)
        : g_utf8_casefold (item->text, -1);
      return TRUE;
    }

  if (item->folding == NULL)
    {
      item->folding = g_string_sized_new (chunk_size);
      item->is_ascii = TRUE;
    }

  const char *start = item->text + item->fold_offset;
  const char *end = item->text + MIN (item->fold_offset + chunk_size, item->text_len);
  while (((guchar) *end & 0xc0) == 0x80)
    end--;

  const char *p = start;
  while (p < end && (guchar) *p < 0x80)
    p++;
  gboolean ascii_chunk = p == end;
  g_autofree char *folded_chunk = ascii_chunk
    ? g_ascii_strdown (start, end - start)
    : g_utf8_casefold (start, end - start);
  item->is_ascii &= ascii_chunk;
  g_string_append (item->folding, folded_chunk);
  item->fold_offset = end - item->text;
  if (item->fold_offset < item->text_len)
    return FALSE;

  item->folded = g_string_free (g_steal_pointer (&item->folding), FALSE);
  return TRUE;
}

static const char *
log_line_folded (LogLineItem *item)
{
  while (!fold_log_line_step (item))
    ;

  return item->folded;
}

static guint
first_match_for_line (NuvashaLauncherLogsPage *self, guint64 line)
{
  guint lo = self->match_head;
  guint hi = self->matches->len;

  while (lo < hi)
    {
      guint mid = lo + (hi - lo) / 2;

      if (g_array_index (self->matches, LogMatch, mid).line < line)
        lo = mid + 1;
      else
        hi = mid;
    }

  return lo;
}

static PangoAttrList *
log_match_attributes (NuvashaLauncherLogsPage *self, LogLineItem *item,
                      guint64 line, guint *active_start)
{
  guint first = first_match_for_line (self, line);
  guint end_match = first_match_for_line (self, line + 1);
  gsize query_len = strlen (self->search_query_folded);

  if (first == end_match)
    return NULL;

  /* Pango indexes the original UTF-8 bytes. Case folding can change
   * their number, for example when ß becomes "ss". */
  if (!item->is_ascii && item->folded_offsets == NULL)
    {
      item->folded_offsets = g_array_sized_new (FALSE, FALSE, sizeof (guint),
                                               strlen (item->folded));
      for (const char *p = item->text; *p != '\0'; p = g_utf8_next_char (p))
        {
          guint offset = p - item->text;
          gsize length = 1;

          if ((guchar) *p >= 0x80)
            {
              g_autofree char *folded_char =
                g_utf8_casefold (p, g_utf8_next_char (p) - p);
              length = strlen (folded_char);
            }
          for (gsize i = 0; i < length; i++)
            g_array_append_val (item->folded_offsets, offset);
        }
    }

  PangoAttrList *attrs = pango_attr_list_new ();
  GArray *offsets = item->folded_offsets;
  PangoAttribute *active_background = NULL;

  for (guint i = first; i < end_match; i++)
    {
      guint start = g_array_index (self->matches, LogMatch, i).offset;
      gboolean active = i == self->current_match;
      guint end = start + query_len;

      /* Merge adjacent matches with the same style into one Pango span. */
      while (!active && i + 1 < end_match && i + 1 != self->current_match &&
             g_array_index (self->matches, LogMatch, i + 1).offset == end)
        {
          i++;
          end += query_len;
        }
      PangoAttribute *background = pango_attr_background_new (
        65535, active ? 36864 : 56320, active ? 8192 : 32768);
      PangoAttribute *foreground = pango_attr_foreground_new (8192, 6144, 0);

      if (offsets != NULL)
        {
          start = g_array_index (offsets, guint, start);
          end = g_utf8_next_char (item->text + g_array_index (offsets, guint, end - 1))
                - item->text;
        }

      if (active)
        *active_start = start;
      background->start_index = foreground->start_index = start;
      background->end_index = foreground->end_index = end;
      if (active)
        active_background = background;
      else
        pango_attr_list_insert (attrs, background);
      pango_attr_list_insert (attrs, foreground);
    }

  /* A single glyph can contain two folded matches, as with "s" in ß. */
  if (active_background != NULL)
    pango_attr_list_change (attrs, active_background);

  return attrs;
}

static void
highlight_log_row (NuvashaLauncherLogsPage *self, GtkListItem *row)
{
  GtkLabel *label = GTK_LABEL (gtk_list_item_get_child (row));
  LogLineItem *item = gtk_list_item_get_item (row);
  g_autoptr (PangoAttrList) attrs = NULL;
  guint active_start = G_MAXUINT;

  if (item != NULL && self->search_query_folded != NULL)
    attrs = log_match_attributes (self, item,
      self->first_line + gtk_list_item_get_position (row), &active_start);

  g_object_set_data (G_OBJECT (label), "log-active-match-byte",
                     GUINT_TO_POINTER (active_start + 1));
  gtk_label_set_attributes (label, attrs);
}

static void
refresh_highlights (NuvashaLauncherLogsPage *self)
{
  for (guint i = 0; i < self->bound_rows->len; i++)
    highlight_log_row (self, g_ptr_array_index (self->bound_rows, i));
}

static void
reload_log_line_cb (gpointer data, gpointer user_data)
{
  const char *raw_line = data;
  GPtrArray *items = user_data;
  LogLineItem *item = create_log_line_item (raw_line);

  if (item != NULL)
    g_ptr_array_add (items, item);
}

/* The whole log as it is now: what the page shows when it appears and
 * after a clear. */
static void
reset_match_index (NuvashaLauncherLogsPage *self, guint line_count)
{
  g_clear_handle_id (&self->search_idle, g_source_remove);
  g_array_set_size (self->matches, 0);
  self->match_head = 0;
  self->next_line = self->first_line;
  self->backfill_next = self->first_line;
  g_array_set_size (self->line_matches, 0);
  self->index_offset = 0;
  self->current_match = G_MAXUINT;
  self->jump_on_index = self->search_query_folded != NULL;
  if (self->jump_on_index)
    {
      self->next_line += line_count;
      self->backfill_next = self->next_line;
    }
}

static void
reload_log (NuvashaLauncherLogsPage *self)
{
  g_autoptr (GPtrArray) items = g_ptr_array_new_with_free_func (g_object_unref);
  guint old_len;

  if (self->store == NULL)
    return;

  if (self->launcher != NULL)
    nuvashalauncher_launcher_foreach_log_line (self->launcher, reload_log_line_cb, items);

  old_len = g_list_model_get_n_items (G_LIST_MODEL (self->store));
  self->first_line += old_len;
  /* Clear old matches before the splice can bind new rows. */
  reset_match_index (self, items->len);
  self->auto_scrolling = TRUE;
  g_list_store_splice (self->store, 0, old_len, items->pdata, items->len);
  self->auto_scrolling = FALSE;

  schedule_match_index (self);
  update_match_controls (self);
  self->following = TRUE;
  scroll_to_end (self);
  schedule_scroll_to_end (self);
}

static void
evict_log_matches (NuvashaLauncherLogsPage *self, guint evicted)
{
  self->first_line += evicted;
  self->match_head = first_match_for_line (self, self->first_line);
  if (self->current_match < self->match_head)
    self->current_match = G_MAXUINT;
  if (self->backfill_next <= self->first_line &&
      self->match_head > 0 && self->match_head >= self->matches->len / 2)
    {
      g_array_remove_range (self->matches, 0, self->match_head);
      if (self->current_match != G_MAXUINT)
        self->current_match -= self->match_head;
      self->match_head = 0;
    }
  if (self->next_line < self->first_line ||
      (self->backfill_next > self->first_line - evicted &&
       self->backfill_next <= self->first_line))
    {
      self->index_offset = 0;
      g_array_set_size (self->line_matches, 0);
    }
  self->next_line = MAX (self->next_line, self->first_line);
}

static void
on_output_batch (NuvashaLauncher *launcher G_GNUC_UNUSED,
                 GPtrArray       *lines,
                 gpointer         user_data)
{
  NuvashaLauncherLogsPage *self = NUVASHALAUNCHER_LOGS_PAGE (user_data);
  g_autoptr (GPtrArray) items = NULL;
  guint limit;
  guint old_len;
  guint evicted;
  gboolean prev_following;

  if (self->store == NULL || lines == NULL || lines->len == 0)
    return;

  items = g_ptr_array_sized_new (lines->len);
  g_ptr_array_set_free_func (items, g_object_unref);

  for (guint i = 0; i < lines->len; i++)
    {
      LogLineItem *item = create_log_line_item (g_ptr_array_index (lines, i));
      if (item != NULL)
        g_ptr_array_add (items, item);
    }

  if (items->len == 0)
    return;

  limit = self->launcher != NULL
    ? nuvashalauncher_launcher_get_line_limit (self->launcher)
    : NUVASHALAUNCHER_SETTINGS_DEFAULT_LOG_LINE_LIMIT;
  prev_following = self->following;
  self->auto_scrolling = TRUE;

  old_len = g_list_model_get_n_items (G_LIST_MODEL (self->store));
  evicted = old_len - MIN (old_len, limit - MIN (items->len, limit));
  if (evicted > 0)
    evict_log_matches (self, evicted);

  if (items->len >= limit)
    {
      guint drop = items->len - limit;
      g_list_store_splice (self->store, 0, old_len,
                           items->pdata + drop, items->len - drop);
    }
  else
    {
      if (evicted > 0)
        g_list_store_splice (self->store, 0, evicted, NULL, 0);
      g_list_store_splice (self->store, old_len - evicted, 0, items->pdata, items->len);
    }

  self->auto_scrolling = FALSE;
  self->following = prev_following;

  if (self->search_query_folded != NULL)
    {
      schedule_match_index (self);
      update_match_controls (self);
    }

  if (self->following)
    schedule_scroll_to_end (self);
}

/* ---------------------------------------------------------- *
 * Searching the lines
 * ---------------------------------------------------------- */

static void
update_match_controls (NuvashaLauncherLogsPage *self)
{
  g_autofree char *count = NULL;
  gboolean searching = *gtk_editable_get_text (GTK_EDITABLE (self->search_entry)) != '\0';

  if (searching)
    {
      guint current = 0;
      guint total = 0;

      if (self->search_timer == 0)
        {
          total = self->matches->len - self->match_head;
          if (self->current_match != G_MAXUINT)
            current = self->current_match - self->match_head + 1;
        }
      count = g_strdup_printf ("%u/%u", current, total);
    }

  gtk_label_set_text (self->match_count, count != NULL ? count : "");
  gtk_widget_set_visible (GTK_WIDGET (self->match_count), searching);
  gtk_widget_set_visible (self->search_clear, searching);
  gtk_widget_set_sensitive (self->match_arrows,
    self->search_timer == 0 && self->matches->len > self->match_head);
}

static gboolean
scroll_to_match_text (GtkWidget *widget G_GNUC_UNUSED,
                      GdkFrameClock *clock G_GNUC_UNUSED,
                      gpointer user_data)
{
  NuvashaLauncherLogsPage *self = user_data;

  /* Let the list view allocate the target row before locating the text
   * inside it. A single wrapped log line can be taller than the viewport. */
  if (++self->match_scroll_frames == 1)
    return G_SOURCE_CONTINUE;

  if (self->current_match != G_MAXUINT)
    for (guint i = 0; i < self->bound_rows->len; i++)
      {
        GtkListItem *row = g_ptr_array_index (self->bound_rows, i);
        LogMatch match = g_array_index (self->matches, LogMatch, self->current_match);
        GtkWidget *child = gtk_list_item_get_child (row);
        guint byte = GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (child),
                                                         "log-active-match-byte"));
        graphene_point_t origin;
        int layout_y;
        PangoRectangle rect;

        if (self->first_line + gtk_list_item_get_position (row) != match.line || byte == 0 ||
            !gtk_widget_compute_point (child, GTK_WIDGET (self->scroller),
                                       &GRAPHENE_POINT_INIT (0, 0), &origin))
          continue;

        GtkAdjustment *adjustment = gtk_scrolled_window_get_vadjustment (self->scroller);
        gtk_label_get_layout_offsets (GTK_LABEL (child), NULL, &layout_y);
        pango_layout_index_to_pos (gtk_label_get_layout (GTK_LABEL (child)), byte - 1, &rect);
        gdouble top = origin.y + layout_y + (gdouble) rect.y / PANGO_SCALE;
        gdouble bottom = top + (gdouble) rect.height / PANGO_SCALE;
        gdouble value = gtk_adjustment_get_value (adjustment);
        gdouble height = gtk_adjustment_get_page_size (adjustment);

        if (top < 0 || bottom > height)
          gtk_adjustment_set_value (adjustment, value + (top < 0 ? top : bottom - height));
        break;
      }
  self->match_scroll_tick = 0;
  return G_SOURCE_REMOVE;
}

static void
cancel_match_scroll (NuvashaLauncherLogsPage *self)
{
  if (self->match_scroll_tick != 0)
    {
      gtk_widget_remove_tick_callback (GTK_WIDGET (self->view), self->match_scroll_tick);
      self->match_scroll_tick = 0;
    }
}

static void
jump_to_match (NuvashaLauncherLogsPage *self, guint index)
{
  LogMatch match = g_array_index (self->matches, LogMatch, index);

  guint64 old_line = self->current_match == G_MAXUINT ? G_MAXUINT64 :
    g_array_index (self->matches, LogMatch, self->current_match).line;

  self->current_match = index;
  self->following = FALSE;
  for (guint i = 0; i < self->bound_rows->len; i++)
    {
      GtkListItem *row = g_ptr_array_index (self->bound_rows, i);
      guint64 line = self->first_line + gtk_list_item_get_position (row);

      if (line == match.line || line == old_line)
        highlight_log_row (self, row);
    }
  gtk_list_view_scroll_to (self->view, match.line - self->first_line,
                           GTK_LIST_SCROLL_NONE, NULL);
  cancel_match_scroll (self);
  self->match_scroll_frames = 0;
  self->match_scroll_tick = gtk_widget_add_tick_callback (GTK_WIDGET (self->view),
    scroll_to_match_text, self, NULL);
  update_match_controls (self);
}

static gboolean
index_log_line (NuvashaLauncherLogsPage *self, LogLineItem *item, guint64 line)
{
  const char *query = self->search_query_folded;
  gsize query_len = strlen (query);
  if (!fold_log_line_step (item))
    return FALSE;

  const char *folded = item->folded;
  const char *p = folded + self->index_offset;

  /* Yield even if a single line contains hundreds of thousands of matches. */
  for (guint i = 0; i < 128; i++)
    {
      p = strstr (p, query);
      if (p == NULL)
        {
          self->index_offset = 0;
          return TRUE;
        }

      LogMatch match = { line, p - folded };
      g_array_append_val (self->line_matches, match);
      p += query_len;
    }

  self->index_offset = p - folded;
  return FALSE;
}

static void
commit_line_matches (NuvashaLauncherLogsPage *self, gboolean backfilling)
{
  guint len = self->line_matches->len;

  if (!backfilling)
    g_array_append_vals (self->matches, self->line_matches->data, len);
  else
    {
      /* Reserve room at the front so scanning older lines does not move
       * the accumulated matches after every line. */
      if (self->match_head < len)
        {
          guint live = self->matches->len - self->match_head;
          guint room = MAX (MAX (len, live), 256);
          guint old_head = self->match_head;

          g_array_set_size (self->matches, room + live);
          memmove (self->matches->data + room * sizeof (LogMatch),
                   self->matches->data + old_head * sizeof (LogMatch),
                   live * sizeof (LogMatch));
          if (self->current_match != G_MAXUINT)
            self->current_match += room - old_head;
          self->match_head = room;
        }

      self->match_head -= len;
      memcpy (self->matches->data + self->match_head * sizeof (LogMatch),
              self->line_matches->data, len * sizeof (LogMatch));
    }

  g_array_set_size (self->line_matches, 0);
}

static gboolean
has_unindexed_lines (NuvashaLauncherLogsPage *self)
{
  return self->backfill_next > self->first_line ||
         self->next_line < self->first_line +
           g_list_model_get_n_items (G_LIST_MODEL (self->store));
}

static gboolean
index_log_matches (gpointer user_data)
{
  NuvashaLauncherLogsPage *self = user_data;
  GListModel *model = G_LIST_MODEL (self->store);
  guint64 end_line = self->first_line + g_list_model_get_n_items (model);
  guint64 first_changed = G_MAXUINT64;
  guint64 last_changed = 0;
  gint64 deadline = g_get_monotonic_time () + 2 * G_TIME_SPAN_MILLISECOND;

  for (guint i = 0; i < 256; i++)
    {
      gboolean backfilling = self->backfill_next > self->first_line;
      guint64 line = backfilling ? self->backfill_next - 1 : self->next_line;

      if (line >= end_line)
        break;

      g_autoptr (LogLineItem) item = g_list_model_get_item (model, line - self->first_line);
      if (index_log_line (self, item, line))
        {
          if (self->line_matches->len > 0)
            {
              commit_line_matches (self, backfilling);
              first_changed = MIN (first_changed, line);
              last_changed = MAX (last_changed, line);
            }
          if (backfilling)
            self->backfill_next--;
          else
            self->next_line++;
        }
      if (g_get_monotonic_time () >= deadline)
        break;
    }

  if (first_changed != G_MAXUINT64)
    {
      for (guint i = 0; i < self->bound_rows->len; i++)
        {
          GtkListItem *row = g_ptr_array_index (self->bound_rows, i);
          guint64 line = self->first_line + gtk_list_item_get_position (row);

          if (line >= first_changed && line <= last_changed)
            highlight_log_row (self, row);
        }

      if (self->jump_on_index)
        {
          self->jump_on_index = FALSE;
          jump_to_match (self, self->matches->len - 1);
        }
    }

  update_match_controls (self);
  if (has_unindexed_lines (self))
    return G_SOURCE_CONTINUE;

  self->search_idle = 0;
  return G_SOURCE_REMOVE;
}

static void
schedule_match_index (NuvashaLauncherLogsPage *self)
{
  if (self->search_query_folded != NULL && self->search_idle == 0 &&
      self->search_timer == 0 && has_unindexed_lines (self))
    self->search_idle = g_idle_add (index_log_matches, self);
}

static void
update_log_search (NuvashaLauncherLogsPage *self)
{
  const char *needle = gtk_editable_get_text (GTK_EDITABLE (self->search_entry));
  g_autofree char *query = *needle != '\0' ? g_utf8_casefold (needle, -1) : NULL;

  if (g_strcmp0 (query, self->search_query_folded) != 0)
    {
      gboolean cleared = query == NULL;

      g_free (self->search_query_folded);
      self->search_query_folded = g_steal_pointer (&query);
      reset_match_index (self, g_list_model_get_n_items (G_LIST_MODEL (self->store)));
      refresh_highlights (self);
      if (cleared)
        {
          self->following = TRUE;
          scroll_to_end (self);
          schedule_scroll_to_end (self);
        }
    }

  schedule_match_index (self);
  update_match_controls (self);
}

static void
navigate_matches (NuvashaLauncherLogsPage *self, gboolean previous)
{
  guint n;
  guint index = self->current_match;

  if (self->search_timer != 0)
    {
      g_clear_handle_id (&self->search_timer, g_source_remove);
      update_log_search (self);
      index = self->current_match;
    }

  n = self->matches->len;
  if (n == self->match_head)
    return;

  if (previous)
    index = index == G_MAXUINT || index == self->match_head ? n - 1 : index - 1;
  else
    index = index == G_MAXUINT || index == n - 1 ? self->match_head : index + 1;
  jump_to_match (self, index);
}

static void
on_previous_match (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  navigate_matches (user_data, TRUE);
}

static void
on_next_match (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  navigate_matches (user_data, FALSE);
}

static gboolean
search_debounce_cb (gpointer user_data)
{
  NuvashaLauncherLogsPage *self = user_data;

  self->search_timer = 0;
  update_log_search (self);
  return G_SOURCE_REMOVE;
}

static void
on_search_changed (GtkEditable *editable, gpointer user_data)
{
  NuvashaLauncherLogsPage *self = user_data;

  gboolean has_query = *gtk_editable_get_text (editable) != '\0';

  cancel_match_scroll (self);
  g_clear_handle_id (&self->search_timer, g_source_remove);
  g_clear_handle_id (&self->search_idle, g_source_remove);
  if (!has_query)
    update_log_search (self);
  else
    {
      self->search_timer = g_timeout_add (100, search_debounce_cb, self);
      update_match_controls (self);
    }
}

static gboolean
on_log_search_key (GtkEventControllerKey *controller G_GNUC_UNUSED,
                   guint keyval,
                   guint keycode G_GNUC_UNUSED,
                   GdkModifierType state,
                   gpointer user_data)
{
  NuvashaLauncherLogsPage *self = user_data;
  GdkModifierType modifiers = state & gtk_accelerator_get_default_mod_mask ();

  if (keyval == GDK_KEY_Escape && modifiers == 0)
    {
      nuvashalauncher_logs_page_set_search_visible (self, FALSE);
      return GDK_EVENT_STOP;
    }

  if ((keyval != GDK_KEY_Return && keyval != GDK_KEY_KP_Enter) ||
      (modifiers != 0 && modifiers != GDK_SHIFT_MASK))
    return GDK_EVENT_PROPAGATE;

  navigate_matches (self, modifiers == GDK_SHIFT_MASK);
  return GDK_EVENT_STOP;
}

void
nuvashalauncher_logs_page_set_search_visible (NuvashaLauncherLogsPage *self,
                                              gboolean visible)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_LOGS_PAGE (self));

  gtk_widget_set_visible (GTK_WIDGET (self->search_bar), visible);
  gtk_widget_set_hexpand (self->search_spacer, !visible);
  if (visible)
    gtk_widget_grab_focus (GTK_WIDGET (self->search_entry));
  else
    {
      gtk_editable_set_text (GTK_EDITABLE (self->search_entry), "");
      gtk_widget_grab_focus (GTK_WIDGET (self->view));
    }
}

static void
clear_log_query (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherLogsPage *self = user_data;

  gtk_editable_set_text (GTK_EDITABLE (self->search_entry), "");
  gtk_widget_grab_focus (self->search_entry);
}

gboolean
nuvashalauncher_logs_page_is_search_visible (NuvashaLauncherLogsPage *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_LOGS_PAGE (self), FALSE);

  return gtk_widget_get_visible (GTK_WIDGET (self->search_bar));
}

static void
on_search_button_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherLogsPage *self = user_data;
  gboolean visible = nuvashalauncher_logs_page_is_search_visible (self);

  nuvashalauncher_logs_page_set_search_visible (self, !visible);
}

/* ---------------------------------------------------------- *
 * The state line and the buttons
 * ---------------------------------------------------------- */

static void
update_controls (NuvashaLauncherLogsPage *self)
{
  g_autofree char *directory =
    nuvashalauncher_launcher_get_log_directory (self->launcher);
  const char *detail = nuvashalauncher_launcher_get_state_detail (self->launcher);

  /* A game that ended by itself says nothing here: "Stopped" is the
     resting state of the page, not a piece of news. */
  if (self->state != NULL)
    gtk_label_set_text (GTK_LABEL (self->state), "");
  if (self->detail != NULL)
    gtk_label_set_text (GTK_LABEL (self->detail), detail != NULL ? detail : "");

  /* Offering to open a folder that is not there is offering something
     that cannot work. */
  if (self->open != NULL)
    gtk_widget_set_sensitive (GTK_WIDGET (self->open),
                              g_file_test (directory, G_FILE_TEST_IS_DIR));
}

static void
on_copy_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherLogsPage *self = NUVASHALAUNCHER_LOGS_PAGE (user_data);
  GdkDisplay *display = gtk_widget_get_display (GTK_WIDGET (self));
  GdkClipboard *clipboard = NULL;
  g_autofree char *query = NULL;
  guint n;

  if (self->store == NULL || display == NULL)
    return;

  const char *needle = gtk_editable_get_text (GTK_EDITABLE (self->search_entry));
  if (*needle != '\0')
    query = g_utf8_casefold (needle, -1);

  n = g_list_model_get_n_items (G_LIST_MODEL (self->store));
  if (n == 0)
    return;

  GString *built = g_string_sized_new ((gsize) n * 96);
  for (guint i = 0; i < n; i++)
    {
      g_autoptr (LogLineItem) item =
        g_list_model_get_item (G_LIST_MODEL (self->store), i);
      if (item == NULL || item->text == NULL ||
          (query != NULL && strstr (log_line_folded (item), query) == NULL))
        continue;
      if (built->len > 0)
        g_string_append_c (built, '\n');
      g_string_append (built, item->text);
    }

  clipboard = gdk_display_get_clipboard (display);
  if (clipboard != NULL && built->len > 0)
    gdk_clipboard_set_text (clipboard, built->str);

  g_string_free (built, TRUE);
}

static void
on_clear_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherLogsPage *self = NUVASHALAUNCHER_LOGS_PAGE (user_data);

  nuvashalauncher_launcher_clear_log (self->launcher);
  reload_log (self);
}

static void
open_finished (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
               gpointer user_data)
{
  NuvashaLauncherLogsPage *self = NUVASHALAUNCHER_LOGS_PAGE (user_data);
  g_autoptr (GError) error = NULL;

  if (!g_app_info_launch_default_for_uri_finish (result, &error))
    nuvashalauncher_ui_show_error (GTK_WIDGET (self), _("Error"), error);

  g_object_unref (self);
}

static void
on_open_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherLogsPage *self = NUVASHALAUNCHER_LOGS_PAGE (user_data);
  g_autofree char *directory =
    nuvashalauncher_launcher_get_log_directory (self->launcher);
  g_autofree char *uri = NULL;

  uri = g_filename_to_uri (directory, NULL, NULL);

  if (uri == NULL)
    return;

  /* Open the folder through the desktop, without invoking a shell. */
  g_app_info_launch_default_for_uri_async (uri, NULL, NULL, open_finished,
                                           g_object_ref (self));
}

/* ---------------------------------------------------------- *
 * Following the launcher
 * ---------------------------------------------------------- */

static void
on_state_changed (NuvashaLauncher *launcher G_GNUC_UNUSED,
                  NuvashaLauncherLaunchState state G_GNUC_UNUSED,
                  const char *detail G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherLogsPage *self = NUVASHALAUNCHER_LOGS_PAGE (user_data);

  update_controls (self);
}

/* ---------------------------------------------------------- *
 * Scrolling
 * ---------------------------------------------------------- */

static void
scroll_to_end (NuvashaLauncherLogsPage *self)
{
  guint n;

  if (self->view == NULL || self->store == NULL || self->search_query_folded != NULL)
    return;

  n = g_list_model_get_n_items (G_LIST_MODEL (self->store));
  if (n == 0)
    return;

  self->auto_scrolling = TRUE;
  gtk_list_view_scroll_to (self->view, n - 1, GTK_LIST_SCROLL_NONE, NULL);
  self->auto_scrolling = FALSE;
}

static void
on_adjustment_changed (GtkAdjustment *adjustment, gpointer user_data)
{
  NuvashaLauncherLogsPage *self = NUVASHALAUNCHER_LOGS_PAGE (user_data);
  gdouble at_end;

  if (self->auto_scrolling)
    return;

  at_end = gtk_adjustment_get_upper (adjustment) -
           gtk_adjustment_get_page_size (adjustment) -
           gtk_adjustment_get_lower (adjustment);

  at_end = MAX (gtk_adjustment_get_lower (adjustment), at_end);

  /* One pixel avoids losing the live tail to fractional adjustment values. */
  self->following = gtk_adjustment_get_value (adjustment) >= at_end - 1.0;
}

static void
on_adjustment_bounds_changed (GtkAdjustment *adjustment G_GNUC_UNUSED,
                              gpointer user_data)
{
  NuvashaLauncherLogsPage *self = NUVASHALAUNCHER_LOGS_PAGE (user_data);

  if (self->following)
    schedule_scroll_to_end (self);
}

/* The page is built before it is on the screen, so the log of a game
   that is already running can only be scrolled to its end the first time
   the page is mapped. After that the scroll belongs to the user. */
static void
on_first_map (GtkWidget *widget G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherLogsPage *self = NUVASHALAUNCHER_LOGS_PAGE (user_data);

  scroll_to_end (self);
  schedule_scroll_to_end (self);
  if (self->first_map_handler != 0)
    {
      g_signal_handler_disconnect (self, self->first_map_handler);
      self->first_map_handler = 0;
    }
}

/* ---------------------------------------------------------- *
 * GtkListView row factory
 * ---------------------------------------------------------- */

static void
log_row_setup (GtkSignalListItemFactory *factory G_GNUC_UNUSED,
               GtkListItem              *list_item,
               gpointer                  user_data G_GNUC_UNUSED)
{
  GtkWidget *label = gtk_label_new (NULL);

  gtk_list_item_set_activatable (list_item, FALSE);
  gtk_list_item_set_selectable (list_item, FALSE);

  gtk_label_set_xalign (GTK_LABEL (label), 0.0f);
  gtk_label_set_wrap (GTK_LABEL (label), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (label), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_selectable (GTK_LABEL (label), TRUE);
  gtk_widget_set_hexpand (label, TRUE);
  gtk_widget_add_css_class (label, "monospace");
  gtk_widget_add_css_class (label, "nuvashalauncher-log-line");

  gtk_list_item_set_child (list_item, label);
}

static void
log_row_bind (GtkSignalListItemFactory *factory G_GNUC_UNUSED,
              GtkListItem              *list_item,
              gpointer                  user_data)
{
  NuvashaLauncherLogsPage *self = user_data;
  GtkWidget *label = gtk_list_item_get_child (list_item);
  LogLineItem *item = gtk_list_item_get_item (list_item);

  gtk_label_set_text (GTK_LABEL (label),
                      item != NULL && item->text != NULL ? item->text : "");
  if (item != NULL && item->is_error)
    gtk_widget_add_css_class (label, "error");
  else
    gtk_widget_remove_css_class (label, "error");

  g_ptr_array_add (self->bound_rows, list_item);
  highlight_log_row (self, list_item);
}

static void
log_row_unbind (GtkSignalListItemFactory *factory G_GNUC_UNUSED,
                GtkListItem              *list_item,
                gpointer                  user_data)
{
  NuvashaLauncherLogsPage *self = user_data;
  GtkWidget *label = gtk_list_item_get_child (list_item);

  g_ptr_array_remove_fast (self->bound_rows, list_item);
  gtk_label_set_attributes (GTK_LABEL (label), NULL);
  gtk_label_set_text (GTK_LABEL (label), "");
  gtk_widget_remove_css_class (label, "error");
}

/* ---------------------------------------------------------- *
 * Building the page
 * ---------------------------------------------------------- */

/* One flat icon button. The tooltip and accessible name keep the action
   discoverable without taking room beside the log. */
static GtkWidget *
toolbar_button (const char *icon_name, const char *label, GCallback callback,
                gpointer user_data)
{
  GtkButton *button = GTK_BUTTON (gtk_button_new_from_icon_name (icon_name));

  gtk_widget_set_valign (GTK_WIDGET (button), GTK_ALIGN_CENTER);
  nuvashalauncher_ui_prepare_icon_button (GTK_WIDGET (button), label);
  g_signal_connect_object (button, "clicked", callback, user_data, 0);

  return GTK_WIDGET (button);
}

NuvashaLauncherLogsPage *
nuvashalauncher_logs_page_new (NuvashaLauncher *launcher)
{
  NuvashaLauncherLogsPage *self;
  GtkWidget *row;
  GtkWidget *actions;
  GtkWidget *find_controls;
  GtkWidget *search_field;
  GtkWidget *search_suffix;
  GtkWidget *card;
  GtkWidget *inner;
  AdwViewStack *stack;
  AdwNavigationSplitView *split;
  AdwNavigationPage *page;
  AdwBanner *banner;
  GtkAdjustment *adjustment;
  g_autoptr (GtkListItemFactory) factory = NULL;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_LAUNCHER (launcher), NULL);

  self = g_object_new (NUVASHALAUNCHER_TYPE_LOGS_PAGE, NULL);
  self->launcher = g_object_ref (launcher);
  inner = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);

  gtk_orientable_set_orientation (GTK_ORIENTABLE (self),
                                  GTK_ORIENTATION_VERTICAL);
  gtk_widget_set_vexpand (GTK_WIDGET (self), TRUE);

  /* Use the same toolbar surface as every content tab. */
  row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_widget_add_css_class (row, "nuvashalauncher-content-toolbar");
  gtk_widget_add_css_class (row, "nuvashalauncher-compact-toolbar");
  gtk_widget_add_css_class (row, "nuvashalauncher-page-actions");
  gtk_widget_set_margin_start (row, 0);
  gtk_widget_set_margin_end (row, 0);

  self->state = GTK_LABEL (g_object_ref_sink (gtk_label_new (NULL)));
  gtk_widget_add_css_class (GTK_WIDGET (self->state), "heading");
  self->detail = GTK_LABEL (g_object_ref_sink (gtk_label_new (NULL)));
  gtk_label_set_ellipsize (GTK_LABEL (self->detail), PANGO_ELLIPSIZE_END);
  gtk_widget_add_css_class (GTK_WIDGET (self->detail), "dim-label");

  self->copy = GTK_BUTTON (toolbar_button ("edit-copy-symbolic", _("Copy"),
                               G_CALLBACK (on_copy_clicked), self));
  self->clear = GTK_BUTTON (toolbar_button ("edit-clear-symbolic", _("Clear"),
                                G_CALLBACK (on_clear_clicked), self));
  self->open = GTK_BUTTON (toolbar_button ("folder-symbolic", _("Open folder"),
                               G_CALLBACK (on_open_clicked), self));
  actions = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_widget_set_valign (actions, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (actions), GTK_WIDGET (self->clear));

  self->search_bar = g_object_ref_sink (ADW_CLAMP (adw_clamp_new ()));
  adw_clamp_set_maximum_size (self->search_bar, 460);
  gtk_widget_set_hexpand (GTK_WIDGET (self->search_bar), TRUE);
  gtk_widget_set_visible (GTK_WIDGET (self->search_bar), FALSE);

  find_controls = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_widget_set_valign (find_controls, GTK_ALIGN_CENTER);
  adw_clamp_set_child (self->search_bar, find_controls);
  search_field = g_object_new (LOG_TYPE_SEARCH_FIELD, NULL);
  gtk_widget_set_hexpand (search_field, TRUE);
  gtk_box_append (GTK_BOX (find_controls), search_field);
  gtk_box_append (GTK_BOX (search_field), gtk_image_new_from_icon_name ("system-search-symbolic"));

  self->search_entry = gtk_text_new ();
  gtk_text_set_placeholder_text (GTK_TEXT (self->search_entry), _("Search the log"));
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->search_entry),
                                  GTK_ACCESSIBLE_PROPERTY_LABEL, _("Search the log"), -1);
  gtk_editable_set_width_chars (GTK_EDITABLE (self->search_entry), 12);
  gtk_widget_set_hexpand (self->search_entry, TRUE);
  gtk_widget_set_valign (self->search_entry, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (search_field), self->search_entry);

  search_suffix = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 2);
  gtk_box_append (GTK_BOX (search_field), search_suffix);

  self->search_clear = toolbar_button ("edit-clear-symbolic", _("Clear"),
                                       G_CALLBACK (clear_log_query), self);
  gtk_widget_add_css_class (self->search_clear, "flat");
  gtk_widget_add_css_class (self->search_clear, "nuvashalauncher-log-query-clear");
  gtk_widget_set_visible (self->search_clear, FALSE);
  gtk_box_append (GTK_BOX (search_suffix), self->search_clear);

  self->match_count = GTK_LABEL (gtk_label_new (NULL));
  gtk_widget_add_css_class (GTK_WIDGET (self->match_count), "dim-label");
  g_autoptr (PangoAttrList) count_style = pango_attr_list_new ();
  pango_attr_list_insert (count_style, pango_attr_font_features_new ("tnum"));
  gtk_label_set_attributes (self->match_count, count_style);
  gtk_widget_set_visible (GTK_WIDGET (self->match_count), FALSE);
  gtk_box_append (GTK_BOX (search_suffix), GTK_WIDGET (self->match_count));

  self->match_arrows = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_box_append (GTK_BOX (self->match_arrows),
    toolbar_button ("go-up-symbolic", _("Previous match"), G_CALLBACK (on_previous_match), self));
  gtk_box_append (GTK_BOX (self->match_arrows),
    toolbar_button ("go-down-symbolic", _("Next match"), G_CALLBACK (on_next_match), self));
  gtk_box_append (GTK_BOX (find_controls), self->match_arrows);

  self->search_button = GTK_BUTTON (gtk_button_new_from_icon_name ("system-search-symbolic"));
  gtk_widget_set_tooltip_text (GTK_WIDGET (self->search_entry),
    _("Enter for the next match. Shift+Enter for the previous one."));
  GtkEventController *search_keys = gtk_event_controller_key_new ();
  gtk_event_controller_set_propagation_phase (search_keys, GTK_PHASE_CAPTURE);
  g_signal_connect_object (search_keys, "key-pressed",
                           G_CALLBACK (on_log_search_key), self, 0);
  gtk_widget_add_controller (GTK_WIDGET (self->search_entry), search_keys);
  g_signal_connect_object (self->search_entry, "changed",
                           G_CALLBACK (on_search_changed), self, 0);
  nuvashalauncher_ui_prepare_icon_button (GTK_WIDGET (self->search_button), _("Search"));
  gtk_widget_set_valign (GTK_WIDGET (self->search_button), GTK_ALIGN_CENTER);
  g_signal_connect_object (self->search_button, "clicked",
                           G_CALLBACK (on_search_button_clicked), self, 0);

  gtk_box_append (GTK_BOX (row), GTK_WIDGET (self->open));
  gtk_box_append (GTK_BOX (row), GTK_WIDGET (self->copy));
  gtk_box_append (GTK_BOX (row), GTK_WIDGET (self->search_button));
  gtk_box_append (GTK_BOX (row), GTK_WIDGET (self->search_bar));
  self->search_spacer = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_hexpand (self->search_spacer, TRUE);
  gtk_box_append (GTK_BOX (row), self->search_spacer);
  gtk_box_append (GTK_BOX (row), actions);
  gtk_widget_set_hexpand (row, TRUE);
  gtk_box_append (GTK_BOX (inner), row);
  self->bar = GTK_BOX (row);
  self->actions_box = g_object_ref_sink (GTK_BOX (actions));
  g_object_ref (self->search_button);
  g_object_ref (self->open);
  g_object_ref (self->copy);

  /* Virtualized list view of log lines. */
  self->store = g_list_store_new (LOG_LINE_TYPE_ITEM);
  self->selection = gtk_no_selection_new (G_LIST_MODEL (g_object_ref (self->store)));

  factory = gtk_signal_list_item_factory_new ();
  g_signal_connect (factory, "setup", G_CALLBACK (log_row_setup), NULL);
  g_signal_connect_object (factory, "bind", G_CALLBACK (log_row_bind), self, 0);
  g_signal_connect_object (factory, "unbind", G_CALLBACK (log_row_unbind), self, 0);

  self->view = GTK_LIST_VIEW (gtk_list_view_new (
    GTK_SELECTION_MODEL (g_object_ref (self->selection)),
    g_steal_pointer (&factory)));
  gtk_widget_add_css_class (GTK_WIDGET (self->view), "nuvashalauncher-log-list");
  gtk_widget_set_hexpand (GTK_WIDGET (self->view), TRUE);
  gtk_widget_set_vexpand (GTK_WIDGET (self->view), TRUE);

  self->scroller = GTK_SCROLLED_WINDOW (gtk_scrolled_window_new ());
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (self->scroller),
                                 GTK_WIDGET (self->view));
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (self->scroller),
                                  GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
  gtk_widget_set_vexpand (GTK_WIDGET (self->scroller), TRUE);

  card = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (card, "card");
  gtk_widget_set_overflow (card, GTK_OVERFLOW_HIDDEN);
  gtk_box_append (GTK_BOX (card), GTK_WIDGET (self->scroller));
  gtk_widget_set_margin_start (card, 12);
  gtk_widget_set_margin_end (card, 12);
  gtk_widget_set_margin_bottom (card, 12);
  gtk_widget_set_vexpand (card, TRUE);
  banner = ADW_BANNER (adw_banner_new (""));
  adw_banner_set_revealed (banner, FALSE);
  gtk_box_insert_child_after (GTK_BOX (inner), GTK_WIDGET (banner), NULL);

  stack = ADW_VIEW_STACK (adw_view_stack_new ());
  gtk_widget_set_vexpand (GTK_WIDGET (stack), TRUE);
  adw_view_stack_add_named (stack, card, "logs");
  gtk_box_append (GTK_BOX (inner), GTK_WIDGET (stack));

  /* Match the content tabs: their page is a collapsed navigation split with
   * the visible content held by an AdwNavigationPage. This keeps the Logs
   * toolbar and surface in the same layout chain as Mods and packs. */
  split = ADW_NAVIGATION_SPLIT_VIEW (adw_navigation_split_view_new ());
  gtk_widget_set_vexpand (GTK_WIDGET (split), TRUE);
  page = ADW_NAVIGATION_PAGE (adw_navigation_page_new (inner, _("Logs")));
  adw_navigation_split_view_set_sidebar (split, page);
  adw_navigation_split_view_set_collapsed (split, TRUE);
  adw_navigation_split_view_set_sidebar_width_fraction (split, 0.5);
  adw_navigation_split_view_set_min_sidebar_width (split, 360);
  adw_navigation_split_view_set_max_sidebar_width (split, 700);
  gtk_box_append (GTK_BOX (self), GTK_WIDGET (split));

  adjustment =
    gtk_scrolled_window_get_vadjustment (GTK_SCROLLED_WINDOW (self->scroller));
  g_signal_connect_object (adjustment, "value-changed",
                           G_CALLBACK (on_adjustment_changed), self, 0);
  g_signal_connect_object (adjustment, "changed",
                           G_CALLBACK (on_adjustment_bounds_changed), self, 0);

  g_signal_connect_object (self->launcher, "state", G_CALLBACK (on_state_changed),
                           self, 0);
  g_signal_connect_object (self->launcher, "output-batch",
                           G_CALLBACK (on_output_batch), self, 0);

  update_controls (self);
  reload_log (self);
  self->first_map_handler =
    g_signal_connect (self, "map", G_CALLBACK (on_first_map), self);

  return self;
}

static void
nuvashalauncher_logs_page_dispose (GObject *object)
{
  NuvashaLauncherLogsPage *self = NUVASHALAUNCHER_LOGS_PAGE (object);

  if (self->first_map_handler != 0)
    {
      g_signal_handler_disconnect (self, self->first_map_handler);
      self->first_map_handler = 0;
    }

  if (self->header_bar != NULL)
    nuvashalauncher_logs_page_detach_header (self, self->header_bar);
  g_clear_object (&self->search_bar);
  self->search_entry = NULL;
  g_clear_object (&self->search_button);
  g_clear_object (&self->open);
  g_clear_object (&self->copy);
  g_clear_object (&self->actions_box);

  /* The launcher outlives this page while a game is still running, so
     the connections go before anything else can arrive. */
  if (self->launcher != NULL)
    g_signal_handlers_disconnect_by_data (self->launcher, self);

  g_clear_handle_id (&self->search_timer, g_source_remove);
  g_clear_handle_id (&self->scroll_idle, g_source_remove);

  g_clear_handle_id (&self->search_idle, g_source_remove);
  g_clear_object (&self->selection);
  g_clear_object (&self->store);

  cancel_match_scroll (self);
  self->view = NULL;
  self->scroller = NULL;
  g_clear_object (&self->state);
  g_clear_object (&self->detail);

  G_OBJECT_CLASS (nuvashalauncher_logs_page_parent_class)->dispose (object);
}

static void
nuvashalauncher_logs_page_finalize (GObject *object)
{
  NuvashaLauncherLogsPage *self = NUVASHALAUNCHER_LOGS_PAGE (object);

  g_clear_object (&self->launcher);
  g_clear_pointer (&self->search_query_folded, g_free);
  g_ptr_array_unref (self->bound_rows);
  g_array_unref (self->matches);
  g_array_unref (self->line_matches);

  G_OBJECT_CLASS (nuvashalauncher_logs_page_parent_class)->finalize (object);
}

static void
nuvashalauncher_logs_page_class_init (NuvashaLauncherLogsPageClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);

  object_class->dispose = nuvashalauncher_logs_page_dispose;
  object_class->finalize = nuvashalauncher_logs_page_finalize;
}

static void
nuvashalauncher_logs_page_init (NuvashaLauncherLogsPage *self)
{
  self->bound_rows = g_ptr_array_new ();
  self->matches = g_array_new (FALSE, FALSE, sizeof (LogMatch));
  self->line_matches = g_array_new (FALSE, FALSE, sizeof (LogMatch));
  self->current_match = G_MAXUINT;
}

void
nuvashalauncher_logs_page_attach_header (NuvashaLauncherLogsPage *self,
                                          AdwHeaderBar *header)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_LOGS_PAGE (self));
  g_return_if_fail (ADW_IS_HEADER_BAR (header));

  if (self->header_bar == header)
    return;
  if (self->header_bar != NULL)
    nuvashalauncher_logs_page_detach_header (self, self->header_bar);

  self->header_bar = header;
  gtk_box_remove (self->bar, GTK_WIDGET (self->search_bar));
  adw_header_bar_set_title_widget (header, GTK_WIDGET (self->search_bar));
  gtk_widget_set_visible (GTK_WIDGET (self->search_button), FALSE);

  if (gtk_widget_get_parent (GTK_WIDGET (self->actions_box)) == GTK_WIDGET (self->bar))
    gtk_box_remove (self->bar, GTK_WIDGET (self->actions_box));
  adw_header_bar_pack_end (header, GTK_WIDGET (self->actions_box));
  gtk_box_remove (self->bar, GTK_WIDGET (self->open));
  adw_header_bar_pack_start (header, GTK_WIDGET (self->open));
  gtk_box_remove (self->bar, GTK_WIDGET (self->copy));
  adw_header_bar_pack_start (header, GTK_WIDGET (self->copy));
  gtk_widget_set_visible (GTK_WIDGET (self->bar), FALSE);
}

void
nuvashalauncher_logs_page_detach_header (NuvashaLauncherLogsPage *self,
                                          AdwHeaderBar *header)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_LOGS_PAGE (self));
  if (self->header_bar != header || header == NULL)
    return;

  self->header_bar = NULL;
  if (adw_header_bar_get_title_widget (header) == GTK_WIDGET (self->search_bar))
    adw_header_bar_set_title_widget (header, NULL);
  gtk_box_insert_child_after (self->bar, GTK_WIDGET (self->search_bar),
                              GTK_WIDGET (self->search_button));
  gtk_widget_set_visible (GTK_WIDGET (self->search_button), TRUE);
  if (gtk_widget_is_ancestor (GTK_WIDGET (self->actions_box), GTK_WIDGET (header)))
    adw_header_bar_remove (header, GTK_WIDGET (self->actions_box));
  if (gtk_widget_get_parent (GTK_WIDGET (self->actions_box)) != GTK_WIDGET (self->bar))
    gtk_box_append (self->bar, GTK_WIDGET (self->actions_box));
  gtk_widget_set_visible (GTK_WIDGET (self->bar), TRUE);

  adw_header_bar_remove (header, GTK_WIDGET (self->open));
  gtk_box_prepend (self->bar, GTK_WIDGET (self->open));
  adw_header_bar_remove (header, GTK_WIDGET (self->copy));
  gtk_box_insert_child_after (self->bar, GTK_WIDGET (self->copy), GTK_WIDGET (self->open));
}
