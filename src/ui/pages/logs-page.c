/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Live game log page: line formatting, virtualized list view, and toolbar actions. */
#include "logs-page-private.h"
#include "util/i18n.h"
#include "widgets/ui-feedback.h"

#include <string.h>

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

G_DEFINE_FINAL_TYPE (NuvashaLauncherLogsPage, nuvashalauncher_logs_page, GTK_TYPE_BOX)

static gboolean
scroll_to_end_idle (gpointer user_data)
{
  NuvashaLauncherLogsPage *self = NUVASHALAUNCHER_LOGS_PAGE (user_data);

  self->scroll_idle = 0;
  if (self->following && self->search_query_folded == NULL)
    logs_page_scroll_to_end (self);

  return G_SOURCE_REMOVE;
}

void
logs_page_schedule_scroll_to_end (NuvashaLauncherLogsPage *self)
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

  if (!g_utf8_validate (text, -1, NULL))
    {
      char *valid = g_utf8_make_valid (text, -1);
      g_free (text);
      text = valid;
    }

  return log_line_item_new (text, is_error);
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
  logs_page_reset_match_index (self, items->len);
  self->auto_scrolling = TRUE;
  g_list_store_splice (self->store, 0, old_len, items->pdata, items->len);
  self->auto_scrolling = FALSE;

  logs_page_schedule_match_index (self);
  logs_page_update_match_controls (self);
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
    logs_page_evict_matches (self, evicted);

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
      logs_page_schedule_match_index (self);
      logs_page_update_match_controls (self);
    }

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
          (query != NULL && strstr (logs_page_line_folded (item), query) == NULL))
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
  NuvashaLauncherLogsPage *self = NUVASHALAUNCHER_LOGS_PAGE (user_data);

  update_controls (self);
}

/* ---------------------------------------------------------- *
 * Scrolling
 * ---------------------------------------------------------- */

void
logs_page_scroll_to_end (NuvashaLauncherLogsPage *self)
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
  logs_page_highlight_row (self, list_item);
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

NuvashaLauncherLogsPage *
nuvashalauncher_logs_page_new (NuvashaLauncher *launcher)
{
  NuvashaLauncherLogsPage *self;
  GtkAdjustment *adjustment;
  g_autoptr (GtkListItemFactory) factory = NULL;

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
  g_clear_handle_id (&self->search_idle, g_source_remove);
  g_clear_object (&self->selection);
  g_clear_object (&self->store);

  logs_page_cancel_match_scroll (self);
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
  self->bound_rows = g_ptr_array_new ();
  self->matches = g_array_new (FALSE, FALSE, sizeof (LogMatch));
  self->line_matches = g_array_new (FALSE, FALSE, sizeof (LogMatch));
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
