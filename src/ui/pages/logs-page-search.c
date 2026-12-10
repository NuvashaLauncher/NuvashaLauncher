/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Incremental log search indexing, Pango highlighting, and match navigation. */
#include "logs-page-private.h"

#include <gdk/gdkevents.h>
#include <string.h>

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
  while (end > start && ((guchar) *end & 0xc0) == 0x80)
    end--;
  if (end == start)
    end = g_utf8_next_char (start);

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

const char *
logs_page_line_folded (LogLineItem *item)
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

void
logs_page_highlight_row (NuvashaLauncherLogsPage *self, GtkListItem *row)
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
    logs_page_highlight_row (self, g_ptr_array_index (self->bound_rows, i));
}

void
logs_page_reset_match_index (NuvashaLauncherLogsPage *self, guint line_count)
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

void
logs_page_evict_matches (NuvashaLauncherLogsPage *self, guint evicted)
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

void
logs_page_update_match_controls (NuvashaLauncherLogsPage *self)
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

void
logs_page_cancel_match_scroll (NuvashaLauncherLogsPage *self)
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
        logs_page_highlight_row (self, row);
    }
  gtk_list_view_scroll_to (self->view, match.line - self->first_line,
                           GTK_LIST_SCROLL_NONE, NULL);
  logs_page_cancel_match_scroll (self);
  self->match_scroll_frames = 0;
  self->match_scroll_tick = gtk_widget_add_tick_callback (GTK_WIDGET (self->view),
    scroll_to_match_text, self, NULL);
  logs_page_update_match_controls (self);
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
            logs_page_highlight_row (self, row);
        }

      if (self->jump_on_index)
        {
          self->jump_on_index = FALSE;
          jump_to_match (self, self->matches->len - 1);
        }
    }

  logs_page_update_match_controls (self);
  if (has_unindexed_lines (self))
    return G_SOURCE_CONTINUE;

  self->search_idle = 0;
  return G_SOURCE_REMOVE;
}

void
logs_page_schedule_match_index (NuvashaLauncherLogsPage *self)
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
      logs_page_reset_match_index (self, g_list_model_get_n_items (G_LIST_MODEL (self->store)));
      refresh_highlights (self);
      if (cleared)
        {
          self->following = TRUE;
          logs_page_scroll_to_end (self);
          logs_page_schedule_scroll_to_end (self);
        }
    }

  logs_page_schedule_match_index (self);
  logs_page_update_match_controls (self);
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

void
logs_page_on_previous_match (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  navigate_matches (user_data, TRUE);
}

void
logs_page_on_next_match (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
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

void
logs_page_on_search_changed (GtkEditable *editable, gpointer user_data)
{
  NuvashaLauncherLogsPage *self = user_data;

  gboolean has_query = *gtk_editable_get_text (editable) != '\0';

  logs_page_cancel_match_scroll (self);
  g_clear_handle_id (&self->search_timer, g_source_remove);
  g_clear_handle_id (&self->search_idle, g_source_remove);
  if (!has_query)
    update_log_search (self);
  else
    {
      self->search_timer = g_timeout_add (100, search_debounce_cb, self);
      logs_page_update_match_controls (self);
    }
}

gboolean
logs_page_on_search_key (GtkEventControllerKey *controller G_GNUC_UNUSED,
                         guint                  keyval,
                         guint                  keycode G_GNUC_UNUSED,
                         GdkModifierType        state,
                         gpointer               user_data)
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
                                              gboolean                 visible)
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

void
logs_page_clear_query (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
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

void
logs_page_on_search_button_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherLogsPage *self = user_data;
  gboolean visible = nuvashalauncher_logs_page_is_search_visible (self);

  nuvashalauncher_logs_page_set_search_visible (self, !visible);
}
