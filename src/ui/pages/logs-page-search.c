/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Log search highlighting and match navigation backed by GtkTextBuffer. */
#include "logs-page-private.h"

#include <gdk/gdkevents.h>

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

static void
clear_match_tags (NuvashaLauncherLogsPage *self)
{
  GtkTextIter start, end;

  if (self->buffer == NULL)
    return;

  gtk_text_buffer_get_bounds (self->buffer, &start, &end);
  gtk_text_buffer_remove_tag (self->buffer, self->match_tag, &start, &end);
  gtk_text_buffer_remove_tag (self->buffer, self->active_match_tag, &start, &end);
}

void
logs_page_update_match_controls (NuvashaLauncherLogsPage *self)
{
  g_autofree char *count = NULL;
  gboolean searching = *gtk_editable_get_text (GTK_EDITABLE (self->search_entry)) != '\0';

  if (searching && self->search_timer == 0)
    {
      guint total = self->matches->len;
      guint current = self->current_match < total ? self->current_match + 1 : 0;
      count = g_strdup_printf ("%u/%u", current, total);
      gtk_label_set_text (self->match_count, count);
    }
  else if (!searching)
    gtk_label_set_text (self->match_count, "");

  gtk_widget_set_visible (GTK_WIDGET (self->match_count),
                          searching && *gtk_label_get_text (self->match_count) != '\0');
  gtk_widget_set_visible (self->search_clear, searching);
  gtk_widget_set_sensitive (self->match_arrows,
                            self->search_timer == 0 && self->matches->len > 0);
}

static void
jump_to_match (NuvashaLauncherLogsPage *self, guint index)
{
  GtkTextIter start, end;

  if (self->buffer == NULL || index >= self->matches->len)
    return;

  if (self->current_match < self->matches->len)
    {
      LogMatch prev = g_array_index (self->matches, LogMatch, self->current_match);
      gtk_text_buffer_get_iter_at_offset (self->buffer, &start, prev.start);
      gtk_text_buffer_get_iter_at_offset (self->buffer, &end, prev.end);
      gtk_text_buffer_remove_tag (self->buffer, self->active_match_tag, &start, &end);
    }

  self->current_match = index;
  LogMatch match = g_array_index (self->matches, LogMatch, index);
  gtk_text_buffer_get_iter_at_offset (self->buffer, &start, match.start);
  gtk_text_buffer_get_iter_at_offset (self->buffer, &end, match.end);
  gtk_text_buffer_apply_tag (self->buffer, self->active_match_tag, &start, &end);

  self->following = FALSE;
  self->auto_scrolling = TRUE;
  gtk_text_view_scroll_to_iter (self->view, &start, 0.15, FALSE, 0.0, 0.5);
  self->auto_scrolling = FALSE;

  logs_page_update_match_controls (self);
}

void
logs_page_refresh_search (NuvashaLauncherLogsPage *self, gboolean jump_to_first)
{
  GtkTextIter iter, match_start, match_end;

  clear_match_tags (self);
  g_array_set_size (self->matches, 0);

  if (self->buffer == NULL || self->search_query == NULL || *self->search_query == '\0')
    {
      self->current_match = G_MAXUINT;
      logs_page_update_match_controls (self);
      return;
    }

  gtk_text_buffer_get_start_iter (self->buffer, &iter);
  while (gtk_text_iter_forward_search (&iter, self->search_query,
                                       GTK_TEXT_SEARCH_TEXT_ONLY |
                                       GTK_TEXT_SEARCH_CASE_INSENSITIVE,
                                       &match_start, &match_end, NULL))
    {
      LogMatch match = {
        .start = gtk_text_iter_get_offset (&match_start),
        .end = gtk_text_iter_get_offset (&match_end),
      };
      g_array_append_val (self->matches, match);
      gtk_text_buffer_apply_tag (self->buffer, self->match_tag, &match_start, &match_end);
      iter = match_end;
    }

  if (self->matches->len == 0)
    {
      self->current_match = G_MAXUINT;
      logs_page_update_match_controls (self);
      return;
    }

  if (jump_to_first)
    {
      self->current_match = G_MAXUINT;
      jump_to_match (self, 0);
    }
  else
    {
      if (self->current_match >= self->matches->len)
        self->current_match = self->matches->len - 1;
      LogMatch active = g_array_index (self->matches, LogMatch, self->current_match);
      gtk_text_buffer_get_iter_at_offset (self->buffer, &match_start, active.start);
      gtk_text_buffer_get_iter_at_offset (self->buffer, &match_end, active.end);
      gtk_text_buffer_apply_tag (self->buffer, self->active_match_tag,
                                 &match_start, &match_end);
      logs_page_update_match_controls (self);
    }
}

void
logs_page_search_append (NuvashaLauncherLogsPage *self, gint from_offset)
{
  GtkTextIter iter, match_start, match_end;
  gboolean added = FALSE;
  gboolean had_active = self->current_match != G_MAXUINT;

  if (self->buffer == NULL || self->search_query == NULL || *self->search_query == '\0')
    return;

  gtk_text_buffer_get_iter_at_offset (self->buffer, &iter, MAX (0, from_offset));
  while (gtk_text_iter_forward_search (&iter, self->search_query,
                                       GTK_TEXT_SEARCH_TEXT_ONLY |
                                       GTK_TEXT_SEARCH_CASE_INSENSITIVE,
                                       &match_start, &match_end, NULL))
    {
      LogMatch match = {
        .start = gtk_text_iter_get_offset (&match_start),
        .end = gtk_text_iter_get_offset (&match_end),
      };
      g_array_append_val (self->matches, match);
      gtk_text_buffer_apply_tag (self->buffer, self->match_tag, &match_start, &match_end);
      iter = match_end;
      added = TRUE;
    }

  if (!added)
    return;

  if (!had_active && self->matches->len > 0)
    {
      self->current_match = 0;
      LogMatch active = g_array_index (self->matches, LogMatch, 0);
      gtk_text_buffer_get_iter_at_offset (self->buffer, &match_start, active.start);
      gtk_text_buffer_get_iter_at_offset (self->buffer, &match_end, active.end);
      gtk_text_buffer_apply_tag (self->buffer, self->active_match_tag,
                                 &match_start, &match_end);
    }

  logs_page_update_match_controls (self);
}

static void
update_log_search (NuvashaLauncherLogsPage *self)
{
  const char *needle = gtk_editable_get_text (GTK_EDITABLE (self->search_entry));

  g_clear_pointer (&self->search_query, g_free);
  if (*needle != '\0')
    self->search_query = g_strdup (needle);

  logs_page_refresh_search (self, self->search_query != NULL);

  if (self->search_query == NULL && self->following)
    {
      logs_page_scroll_to_end (self);
      logs_page_schedule_scroll_to_end (self);
    }
}

static void
navigate_matches (NuvashaLauncherLogsPage *self, gboolean previous)
{
  guint n;
  guint index;

  if (self->search_timer != 0)
    {
      g_clear_handle_id (&self->search_timer, g_source_remove);
      update_log_search (self);
      return;
    }

  n = self->matches->len;
  if (n == 0)
    return;

  if (previous)
    index = (self->current_match == G_MAXUINT || self->current_match == 0)
      ? n - 1
      : self->current_match - 1;
  else
    index = (self->current_match == G_MAXUINT || self->current_match + 1 >= n)
      ? 0
      : self->current_match + 1;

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

  g_clear_handle_id (&self->search_timer, g_source_remove);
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
