/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Live game log page: line formatting, GtkTextView buffer, and toolbar actions. */
#include "logs-page-private.h"
#include "util/i18n.h"
#include "widgets/ui-feedback.h"

#include <string.h>

G_DEFINE_FINAL_TYPE (NuvashaLauncherLogsPage, nuvashalauncher_logs_page, GTK_TYPE_BOX)

static void
update_tag_colors (NuvashaLauncherLogsPage *self)
{
  gboolean dark = adw_style_manager_get_dark (adw_style_manager_get_default ());

  if (self->error_tag != NULL)
    g_object_set (self->error_tag,
                  "foreground", dark ? "#ff7b63" : "#c01c28",
                  NULL);
  if (self->match_tag != NULL)
    g_object_set (self->match_tag,
                  "background", dark ? "#614d0a" : "#f9f06b",
                  "foreground", dark ? "#ffffff" : "#000000",
                  NULL);
  if (self->active_match_tag != NULL)
    g_object_set (self->active_match_tag,
                  "background", dark ? "#e5a50a" : "#f5c211",
                  "foreground", "#000000",
                  NULL);
}

static void
on_style_dark_changed (AdwStyleManager *manager G_GNUC_UNUSED,
                       GParamSpec      *pspec G_GNUC_UNUSED,
                       gpointer         user_data)
{
  update_tag_colors (NUVASHALAUNCHER_LOGS_PAGE (user_data));
}

static gboolean
scroll_to_end_idle (gpointer user_data)
{
  NuvashaLauncherLogsPage *self = NUVASHALAUNCHER_LOGS_PAGE (user_data);

  self->scroll_idle = 0;
  if (self->following && self->search_query == NULL)
    logs_page_scroll_to_end (self);

  return G_SOURCE_REMOVE;
}

void
logs_page_schedule_scroll_to_end (NuvashaLauncherLogsPage *self)
{
  if (self->scroll_idle == 0 && self->search_query == NULL)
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

static void
append_formatted_line (NuvashaLauncherLogsPage *self, const char *raw_line)
{
  gboolean is_error = FALSE;
  g_autofree char *text = display_line (raw_line, &is_error);
  GtkTextIter end;

  if (text == NULL || *text == '\0')
    return;

  if (!g_utf8_validate (text, -1, NULL))
    {
      char *valid = g_utf8_make_valid (text, -1);
      g_free (text);
      text = valid;
    }

  gtk_text_buffer_get_end_iter (self->buffer, &end);
  if (gtk_text_buffer_get_char_count (self->buffer) > 0)
    gtk_text_buffer_insert (self->buffer, &end, "\n", 1);

  if (is_error)
    gtk_text_buffer_insert_with_tags (self->buffer, &end, text, -1,
                                      self->error_tag, NULL);
  else
    gtk_text_buffer_insert (self->buffer, &end, text, -1);
}

static void
trim_buffer_to_limit (NuvashaLauncherLogsPage *self, guint limit)
{
  gint line_count = gtk_text_buffer_get_line_count (self->buffer);

  if (limit == 0 || (guint) line_count <= limit)
    return;

  GtkTextIter start, cut;
  gtk_text_buffer_get_start_iter (self->buffer, &start);
  gtk_text_buffer_get_iter_at_line (self->buffer, &cut, line_count - (gint) limit);
  gtk_text_buffer_delete (self->buffer, &start, &cut);
}

static void
reload_log_line_cb (gpointer data, gpointer user_data)
{
  append_formatted_line (NUVASHALAUNCHER_LOGS_PAGE (user_data), data);
}

/* The whole log as it is now: what the page shows when it appears and
 * after a clear. */
static void
reload_log (NuvashaLauncherLogsPage *self)
{
  if (self->buffer == NULL)
    return;

  self->auto_scrolling = TRUE;
  gtk_text_buffer_set_text (self->buffer, "", 0);
  if (self->launcher != NULL)
    nuvashalauncher_launcher_foreach_log_line (self->launcher, reload_log_line_cb, self);
  self->auto_scrolling = FALSE;

  logs_page_refresh_search (self, FALSE);
  self->following = TRUE;
  logs_page_scroll_to_end (self);
  logs_page_schedule_scroll_to_end (self);
}

static void
on_output_batch (NuvashaLauncher *launcher G_GNUC_UNUSED,
                 GPtrArray       *lines,
                 gpointer         user_data)
{
  NuvashaLauncherLogsPage *self = NUVASHALAUNCHER_LOGS_PAGE (user_data);
  guint limit;
  gboolean prev_following;

  if (self->buffer == NULL || lines == NULL || lines->len == 0)
    return;

  limit = self->launcher != NULL
    ? nuvashalauncher_launcher_get_line_limit (self->launcher)
    : NUVASHALAUNCHER_SETTINGS_DEFAULT_LOG_LINE_LIMIT;
  prev_following = self->following;
  self->auto_scrolling = TRUE;

  guint start_idx = lines->len > limit ? lines->len - limit : 0;
  if (start_idx > 0)
    gtk_text_buffer_set_text (self->buffer, "", 0);

  for (guint i = start_idx; i < lines->len; i++)
    append_formatted_line (self, g_ptr_array_index (lines, i));

  trim_buffer_to_limit (self, limit);

  self->auto_scrolling = FALSE;
  self->following = prev_following;

  if (self->search_query != NULL)
    logs_page_refresh_search (self, FALSE);

  if (self->following)
    logs_page_schedule_scroll_to_end (self);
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
  GtkTextIter start, end;

  if (self->buffer == NULL || display == NULL)
    return;

  clipboard = gdk_display_get_clipboard (display);
  if (clipboard == NULL)
    return;

  /* If the user has an active text selection, copy that directly. */
  if (gtk_text_buffer_get_selection_bounds (self->buffer, &start, &end))
    {
      g_autofree char *selected = gtk_text_buffer_get_text (self->buffer, &start, &end, FALSE);
      if (selected != NULL && *selected != '\0')
        gdk_clipboard_set_text (clipboard, selected);
      return;
    }

  gtk_text_buffer_get_bounds (self->buffer, &start, &end);
  if (gtk_text_iter_equal (&start, &end))
    return;

  const char *needle = gtk_editable_get_text (GTK_EDITABLE (self->search_entry));
  if (*needle == '\0')
    {
      g_autofree char *all = gtk_text_buffer_get_text (self->buffer, &start, &end, FALSE);
      if (all != NULL && *all != '\0')
        gdk_clipboard_set_text (clipboard, all);
      return;
    }

  /* When searching, copy only the lines that match the active query. */
  g_autoptr (GString) built = g_string_new (NULL);
  GtkTextIter iter = start;
  GtkTextIter match_start, match_end;
  gint last_line = -1;

  while (gtk_text_iter_forward_search (&iter, needle,
                                       GTK_TEXT_SEARCH_TEXT_ONLY |
                                       GTK_TEXT_SEARCH_CASE_INSENSITIVE,
                                       &match_start, &match_end, NULL))
    {
      gint line = gtk_text_iter_get_line (&match_start);
      if (line != last_line)
        {
          GtkTextIter line_start = match_start;
          GtkTextIter line_end = match_start;
          gtk_text_iter_set_line_offset (&line_start, 0);
          if (!gtk_text_iter_ends_line (&line_end))
            gtk_text_iter_forward_to_line_end (&line_end);
          g_autofree char *line_text =
            gtk_text_buffer_get_text (self->buffer, &line_start, &line_end, FALSE);
          if (built->len > 0)
            g_string_append_c (built, '\n');
          g_string_append (built, line_text);
          last_line = line;
        }
      iter = match_end;
    }

  if (built->len > 0)
    gdk_clipboard_set_text (clipboard, built->str);
}

static void
on_clear_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherLogsPage *self = NUVASHALAUNCHER_LOGS_PAGE (user_data);

  nuvashalauncher_launcher_clear_log (self->launcher);
  reload_log (self);
}

static void
open_finished (GObject *source, GAsyncResult *result,
               gpointer user_data)
{
  NuvashaLauncherLogsPage *self = NUVASHALAUNCHER_LOGS_PAGE (user_data);
  g_autoptr (GError) error = NULL;

  if (!gtk_file_launcher_launch_finish (GTK_FILE_LAUNCHER (source), result, &error) &&
      !g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
    nuvashalauncher_ui_show_error (GTK_WIDGET (self), _("Error"), error);

  g_object_unref (self);
}

static void
on_open_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherLogsPage *self = NUVASHALAUNCHER_LOGS_PAGE (user_data);
  g_autofree char *directory =
    nuvashalauncher_launcher_get_log_directory (self->launcher);

  if (directory == NULL)
    return;

  /* Open the folder through GtkFileLauncher (XDG OpenURI portal). */
  g_autoptr (GFile) file = g_file_new_for_path (directory);
  g_autoptr (GtkFileLauncher) launcher = gtk_file_launcher_new (file);
  GtkRoot *root = gtk_widget_get_root (GTK_WIDGET (self));
  gtk_file_launcher_launch (launcher,
                            GTK_IS_WINDOW (root) ? GTK_WINDOW (root) : NULL,
                            NULL, open_finished, g_object_ref (self));
}

/* ---------------------------------------------------------- *
 * Following the launcher
 * ---------------------------------------------------------- */

static void
on_state_changed (NuvashaLauncher *launcher G_GNUC_UNUSED,
                  NuvashaLauncherLaunchState state G_GNUC_UNUSED,
                  const char *detail G_GNUC_UNUSED, gpointer user_data)
{
  update_controls (NUVASHALAUNCHER_LOGS_PAGE (user_data));
}

/* ---------------------------------------------------------- *
 * Scrolling
 * ---------------------------------------------------------- */

void
logs_page_scroll_to_end (NuvashaLauncherLogsPage *self)
{
  if (self->view == NULL || self->end_mark == NULL || self->search_query != NULL)
    return;

  self->auto_scrolling = TRUE;
  gtk_text_view_scroll_to_mark (self->view, self->end_mark, 0.0, FALSE, 0.0, 1.0);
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
    logs_page_schedule_scroll_to_end (self);
}

/* The page is built before it is on the screen, so the log of a game
   that is already running can only be scrolled to its end the first time
   the page is mapped. After that the scroll belongs to the user. */
static void
on_first_map (GtkWidget *widget G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherLogsPage *self = NUVASHALAUNCHER_LOGS_PAGE (user_data);

  logs_page_scroll_to_end (self);
  logs_page_schedule_scroll_to_end (self);
  if (self->first_map_handler != 0)
    {
      g_signal_handler_disconnect (self, self->first_map_handler);
      self->first_map_handler = 0;
    }
}

/* ---------------------------------------------------------- *
 * Building the page
 * ---------------------------------------------------------- */

NuvashaLauncherLogsPage *
nuvashalauncher_logs_page_new (NuvashaLauncher *launcher)
{
  NuvashaLauncherLogsPage *self;
  GtkAdjustment *adjustment;
  GtkTextIter end;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_LAUNCHER (launcher), NULL);

  self = g_object_new (NUVASHALAUNCHER_TYPE_LOGS_PAGE, NULL);
  self->launcher = g_object_ref (launcher);

  self->state = GTK_LABEL (g_object_ref_sink (gtk_label_new (NULL)));
  gtk_widget_add_css_class (GTK_WIDGET (self->state), "heading");
  self->detail = GTK_LABEL (g_object_ref_sink (gtk_label_new (NULL)));
  gtk_label_set_ellipsize (GTK_LABEL (self->detail), PANGO_ELLIPSIZE_END);
  gtk_widget_add_css_class (GTK_WIDGET (self->detail), "dim-label");

  nuvashalauncher_ui_prepare_icon_button (GTK_WIDGET (self->copy), _("Copy"));
  g_signal_connect_object (self->copy, "clicked", G_CALLBACK (on_copy_clicked), self, 0);
  nuvashalauncher_ui_prepare_icon_button (GTK_WIDGET (self->clear), _("Clear"));
  g_signal_connect_object (self->clear, "clicked", G_CALLBACK (on_clear_clicked), self, 0);
  nuvashalauncher_ui_prepare_icon_button (GTK_WIDGET (self->open), _("Open folder"));
  g_signal_connect_object (self->open, "clicked", G_CALLBACK (on_open_clicked), self, 0);
  nuvashalauncher_ui_prepare_icon_button (self->search_clear, _("Clear"));
  g_signal_connect_object (self->search_clear, "clicked",
                           G_CALLBACK (logs_page_clear_query), self, 0);
  nuvashalauncher_ui_prepare_icon_button (GTK_WIDGET (self->prev_match_button),
                                          _("Previous match"));
  g_signal_connect_object (self->prev_match_button, "clicked",
                           G_CALLBACK (logs_page_on_previous_match), self, 0);
  nuvashalauncher_ui_prepare_icon_button (GTK_WIDGET (self->next_match_button),
                                          _("Next match"));
  g_signal_connect_object (self->next_match_button, "clicked",
                           G_CALLBACK (logs_page_on_next_match), self, 0);
  nuvashalauncher_ui_prepare_icon_button (GTK_WIDGET (self->search_button), _("Search"));
  g_signal_connect_object (self->search_button, "clicked",
                           G_CALLBACK (logs_page_on_search_button_clicked), self, 0);

  gtk_accessible_update_property (GTK_ACCESSIBLE (self->search_entry),
                                  GTK_ACCESSIBLE_PROPERTY_LABEL, _("Search the log"), -1);
  gtk_widget_set_tooltip_text (GTK_WIDGET (self->search_entry),
    _("Enter for the next match. Shift+Enter for the previous one."));
  {
    g_autoptr (PangoAttrList) count_style = pango_attr_list_new ();
    pango_attr_list_insert (count_style, pango_attr_font_features_new ("tnum"));
    gtk_label_set_attributes (self->match_count, count_style);
  }
  {
    GtkEventController *search_keys = gtk_event_controller_key_new ();
    gtk_event_controller_set_propagation_phase (search_keys, GTK_PHASE_CAPTURE);
    g_signal_connect_object (search_keys, "key-pressed",
                             G_CALLBACK (logs_page_on_search_key), self, 0);
    gtk_widget_add_controller (GTK_WIDGET (self->search_entry), search_keys);
  }
  g_signal_connect_object (self->search_entry, "changed",
                           G_CALLBACK (logs_page_on_search_changed), self, 0);

  /* Read-only monospace GtkTextView supporting multi-line selection and native search. */
  self->buffer = gtk_text_buffer_new (NULL);
  self->error_tag = gtk_text_buffer_create_tag (self->buffer, "log-error", NULL);
  self->match_tag = gtk_text_buffer_create_tag (self->buffer, "log-match", NULL);
  self->active_match_tag = gtk_text_buffer_create_tag (self->buffer, "log-active-match", NULL);
  update_tag_colors (self);
  g_signal_connect_object (adw_style_manager_get_default (), "notify::dark",
                           G_CALLBACK (on_style_dark_changed), self, 0);

  gtk_text_buffer_get_end_iter (self->buffer, &end);
  self->end_mark = gtk_text_buffer_create_mark (self->buffer, "log-end", &end, FALSE);

  self->view = GTK_TEXT_VIEW (gtk_text_view_new_with_buffer (self->buffer));
  gtk_text_view_set_editable (self->view, FALSE);
  gtk_text_view_set_cursor_visible (self->view, FALSE);
  gtk_text_view_set_monospace (self->view, TRUE);
  gtk_text_view_set_wrap_mode (self->view, GTK_WRAP_WORD_CHAR);
  gtk_text_view_set_left_margin (self->view, 12);
  gtk_text_view_set_right_margin (self->view, 12);
  gtk_text_view_set_top_margin (self->view, 8);
  gtk_text_view_set_bottom_margin (self->view, 8);
  gtk_text_view_set_pixels_below_lines (self->view, 2);
  gtk_widget_add_css_class (GTK_WIDGET (self->view), "nuvashalauncher-log-view");
  gtk_widget_set_hexpand (GTK_WIDGET (self->view), TRUE);
  gtk_widget_set_vexpand (GTK_WIDGET (self->view), TRUE);
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (self->scroller),
                                 GTK_WIDGET (self->view));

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
  g_clear_object (&self->buffer);
  self->end_mark = NULL;
  self->error_tag = NULL;
  self->match_tag = NULL;
  self->active_match_tag = NULL;
  self->view = NULL;
  g_clear_object (&self->state);
  g_clear_object (&self->detail);

  gtk_widget_dispose_template (GTK_WIDGET (self), NUVASHALAUNCHER_TYPE_LOGS_PAGE);
  G_OBJECT_CLASS (nuvashalauncher_logs_page_parent_class)->dispose (object);
}

static void
nuvashalauncher_logs_page_finalize (GObject *object)
{
  NuvashaLauncherLogsPage *self = NUVASHALAUNCHER_LOGS_PAGE (object);

  g_clear_object (&self->launcher);
  g_clear_pointer (&self->search_query, g_free);
  g_clear_pointer (&self->matches, g_array_unref);

  G_OBJECT_CLASS (nuvashalauncher_logs_page_parent_class)->finalize (object);
}

static void
nuvashalauncher_logs_page_class_init (NuvashaLauncherLogsPageClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  object_class->dispose = nuvashalauncher_logs_page_dispose;
  object_class->finalize = nuvashalauncher_logs_page_finalize;

  g_type_ensure (LOG_TYPE_SEARCH_FIELD);
  gtk_widget_class_set_template_from_resource (
    widget_class, "/io/github/nuvashalauncher/nuvashalauncher/ui/logs-page.ui");
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherLogsPage, bar);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherLogsPage, open);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherLogsPage, copy);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherLogsPage, clear);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherLogsPage, search_button);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherLogsPage, search_bar);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherLogsPage, search_entry);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherLogsPage, search_clear);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherLogsPage, match_count);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherLogsPage, match_arrows);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherLogsPage, prev_match_button);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherLogsPage, next_match_button);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherLogsPage, search_spacer);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherLogsPage, actions_box);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherLogsPage, scroller);
}

static void
nuvashalauncher_logs_page_init (NuvashaLauncherLogsPage *self)
{
  self->matches = g_array_new (FALSE, FALSE, sizeof (LogMatch));
  self->current_match = G_MAXUINT;

  gtk_widget_init_template (GTK_WIDGET (self));
  g_object_ref (self->search_bar);
  g_object_ref (self->search_button);
  g_object_ref (self->open);
  g_object_ref (self->copy);
  g_object_ref (self->actions_box);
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
