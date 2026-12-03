/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "logs-page.h"
#include "i18n.h"
#include "ui-feedback.h"

#include <gdk/gdkevents.h>
#include <string.h>

#define LOG_LINE_TYPE_ITEM (log_line_item_get_type ())
G_DECLARE_FINAL_TYPE (LogLineItem, log_line_item, NUVASHALAUNCHER, LOG_LINE_ITEM, GObject)

struct _LogLineItem
{
  GObject parent_instance;
  char *text;
  gboolean is_error;
};

G_DEFINE_FINAL_TYPE (LogLineItem, log_line_item, G_TYPE_OBJECT)

static void
log_line_item_finalize (GObject *object)
{
  LogLineItem *self = NUVASHALAUNCHER_LOG_LINE_ITEM (object);

  g_free (self->text);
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
  item->is_error = is_error;
  return item;
}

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
  GtkSearchEntry *search_bar;
  GtkSearchEntry *search_entry;
  GtkButton *search_button;
  GtkBox *search_spacer;
  GtkBox *bar;
  GtkBox *actions_box;
  AdwHeaderBar *header_bar;
  AdwClamp *header_search_clamp;

  GListStore *store;
  GtkCustomFilter *filter;
  GtkFilterListModel *filter_model;
  GtkNoSelection *selection;
  char *filter_query_folded;

  gboolean following;
  gboolean filtered;
  gboolean auto_scrolling;
  guint scroll_idle;
  guint search_timer;
  gulong first_map_handler;
};

G_DEFINE_FINAL_TYPE (NuvashaLauncherLogsPage, nuvashalauncher_logs_page, GTK_TYPE_BOX)

static void scroll_to_end (NuvashaLauncherLogsPage *self);

static gboolean
scroll_to_end_idle (gpointer user_data)
{
  NuvashaLauncherLogsPage *self = NUVASHALAUNCHER_LOGS_PAGE (user_data);

  self->scroll_idle = 0;
  if (self->following)
    scroll_to_end (self);

  return G_SOURCE_REMOVE;
}

static void
schedule_scroll_to_end (NuvashaLauncherLogsPage *self)
{
  if (self->scroll_idle == 0)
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
 * Filtering and virtualized list items
 * ---------------------------------------------------------- */

static gboolean
log_filter_match_func (gpointer item_ptr, gpointer user_data)
{
  NuvashaLauncherLogsPage *self = user_data;
  LogLineItem *item = item_ptr;

  if (self == NULL || self->filter_query_folded == NULL ||
      *self->filter_query_folded == '\0')
    return TRUE;

  if (item == NULL || item->text == NULL)
    return FALSE;

  g_autofree char *folded = g_utf8_casefold (item->text, -1);
  return strstr (folded, self->filter_query_folded) != NULL;
}

static void
apply_search_filter (NuvashaLauncherLogsPage *self)
{
  const char *needle = self->search_entry != NULL
    ? gtk_editable_get_text (GTK_EDITABLE (self->search_entry))
    : NULL;
  gboolean prev_following = self->following;

  g_clear_pointer (&self->filter_query_folded, g_free);
  if (needle != NULL && *needle != '\0')
    self->filter_query_folded = g_utf8_casefold (needle, -1);

  if (self->filter != NULL)
    {
      self->auto_scrolling = TRUE;
      gtk_filter_changed (GTK_FILTER (self->filter), GTK_FILTER_CHANGE_DIFFERENT);
      self->auto_scrolling = FALSE;
      self->following = prev_following;
    }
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
  self->auto_scrolling = TRUE;
  g_list_store_splice (self->store, 0, old_len, items->pdata, items->len);
  self->auto_scrolling = FALSE;

  self->following = TRUE;
  scroll_to_end (self);
  schedule_scroll_to_end (self);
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
  guint total_len;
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
  if (items->len >= limit)
    {
      guint drop = items->len - limit;
      g_list_store_splice (self->store, 0, old_len,
                           items->pdata + drop, items->len - drop);
    }
  else
    {
      g_list_store_splice (self->store, old_len, 0, items->pdata, items->len);
      total_len = g_list_model_get_n_items (G_LIST_MODEL (self->store));
      if (total_len > limit)
        g_list_store_splice (self->store, 0, total_len - limit, NULL, 0);
    }

  self->auto_scrolling = FALSE;
  self->following = prev_following;

  if (self->following)
    schedule_scroll_to_end (self);
}

/* ---------------------------------------------------------- *
 * Searching the lines
 * ---------------------------------------------------------- */

static gboolean
search_debounce_cb (gpointer user_data)
{
  NuvashaLauncherLogsPage *self = NUVASHALAUNCHER_LOGS_PAGE (user_data);

  self->search_timer = 0;
  apply_search_filter (self);
  return G_SOURCE_REMOVE;
}

static void
on_search_changed (GtkEditable *editable G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherLogsPage *self = NUVASHALAUNCHER_LOGS_PAGE (user_data);
  gboolean had_search = self->filtered;

  self->filtered =
    self->search_entry != NULL &&
    *gtk_editable_get_text (GTK_EDITABLE (self->search_entry)) != '\0';

  if (self->search_timer != 0)
    {
      g_source_remove (self->search_timer);
      self->search_timer = 0;
    }

  if (!self->filtered)
    {
      apply_search_filter (self);
      /* Coming out of a search the end is not where the view was left, so it
         is scrolled there again: after clearing a search the user wants the
         live tail, not the one line they had found. */
      if (had_search)
        {
          self->following = TRUE;
          scroll_to_end (self);
          schedule_scroll_to_end (self);
        }
      return;
    }

  self->search_timer = g_timeout_add (150, search_debounce_cb, self);
}

void
nuvashalauncher_logs_page_set_search_visible (NuvashaLauncherLogsPage *self,
                                              gboolean visible)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_LOGS_PAGE (self));

  if (self->search_entry == NULL || !GTK_IS_WIDGET (self->search_entry))
    return;

  gtk_widget_set_visible (GTK_WIDGET (self->search_entry), visible);
  gtk_widget_set_hexpand (GTK_WIDGET (self->search_entry), visible);
  if (self->header_bar != NULL && self->header_search_clamp != NULL)
    gtk_widget_set_visible (GTK_WIDGET (self->header_search_clamp), visible);
  if (self->header_bar == NULL && self->search_spacer != NULL)
    gtk_widget_set_hexpand (GTK_WIDGET (self->search_spacer), !visible);

  if (visible)
    gtk_widget_grab_focus (GTK_WIDGET (self->search_entry));
  else
    {
      gtk_editable_set_text (GTK_EDITABLE (self->search_entry), "");
      gtk_widget_grab_focus (GTK_WIDGET (self));
    }
}

gboolean
nuvashalauncher_logs_page_is_search_visible (NuvashaLauncherLogsPage *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_LOGS_PAGE (self), FALSE);

  return self->search_entry != NULL &&
         GTK_IS_WIDGET (self->search_entry) &&
         gtk_widget_get_visible (GTK_WIDGET (self->search_entry));
}

static void
on_search_button_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherLogsPage *self = user_data;
  gboolean visible = nuvashalauncher_logs_page_is_search_visible (self);

  nuvashalauncher_logs_page_set_search_visible (self, !visible);
}

/* Escape means "forget what I typed". This bar can be closed as well, so
 * Escape does both and the focus goes back to the page: a bar closed with
 * words still in it looks like a search that is still on. */
static gboolean
on_search_key (GtkEventControllerKey *controller G_GNUC_UNUSED, guint keyval,
               guint keycode G_GNUC_UNUSED, GdkModifierType state
                 G_GNUC_UNUSED,
               gpointer user_data)
{
  NuvashaLauncherLogsPage *self = NUVASHALAUNCHER_LOGS_PAGE (user_data);

  if (keyval == GDK_KEY_f && (state & GDK_CONTROL_MASK))
    {
      nuvashalauncher_logs_page_set_search_visible (self, TRUE);
      return GDK_EVENT_STOP;
    }

  if (keyval != GDK_KEY_Escape)
    return GDK_EVENT_PROPAGATE;

  nuvashalauncher_logs_page_set_search_visible (self, FALSE);
  return GDK_EVENT_STOP;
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
  guint n = 0;

  if (self->filter_model == NULL || display == NULL)
    return;

  n = g_list_model_get_n_items (G_LIST_MODEL (self->filter_model));
  if (n == 0)
    return;

  GString *built = g_string_sized_new ((gsize) n * 96);
  for (guint i = 0; i < n; i++)
    {
      g_autoptr (LogLineItem) item =
        g_list_model_get_item (G_LIST_MODEL (self->filter_model), i);
      if (item == NULL || item->text == NULL)
        continue;
      if (built->len > 0)
        g_string_append_c (built, '\n');
      g_string_append (built, item->text);
    }

  clipboard = gdk_display_get_clipboard (display);
  if (clipboard != NULL)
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
    nuvashalauncher_ui_show_error (GTK_WIDGET (self), _("Technical details"), error);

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

  if (self->view == NULL || self->filter_model == NULL)
    return;

  n = g_list_model_get_n_items (G_LIST_MODEL (self->filter_model));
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
              gpointer                  user_data G_GNUC_UNUSED)
{
  GtkWidget *label = gtk_list_item_get_child (list_item);
  LogLineItem *item = gtk_list_item_get_item (list_item);

  gtk_label_set_text (GTK_LABEL (label),
                      item != NULL && item->text != NULL ? item->text : "");
  if (item != NULL && item->is_error)
    gtk_widget_add_css_class (label, "error");
  else
    gtk_widget_remove_css_class (label, "error");
}

static void
log_row_unbind (GtkSignalListItemFactory *factory G_GNUC_UNUSED,
                GtkListItem              *list_item,
                gpointer                  user_data G_GNUC_UNUSED)
{
  GtkWidget *label = gtk_list_item_get_child (list_item);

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
  gtk_box_append (GTK_BOX (actions), GTK_WIDGET (self->copy));
  gtk_box_append (GTK_BOX (actions), GTK_WIDGET (self->clear));
  gtk_box_append (GTK_BOX (actions), GTK_WIDGET (self->open));

  /* Searching the log: a bar over the lines, closed until Ctrl+F opens
   * it. The lines are kept either way, so nothing here can lose one. */
  self->search_bar = GTK_SEARCH_ENTRY (gtk_search_entry_new ());
  self->search_entry = self->search_bar;
  self->search_button = GTK_BUTTON (gtk_button_new_from_icon_name ("system-search-symbolic"));
  self->search_spacer = GTK_BOX (gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0));
  gtk_widget_set_valign (GTK_WIDGET (self->search_entry), GTK_ALIGN_CENTER);
  gtk_search_entry_set_placeholder_text (GTK_SEARCH_ENTRY (self->search_entry),
                                         _("Search the log"));
  gtk_widget_set_visible (GTK_WIDGET (self->search_bar), FALSE);
  g_signal_connect_object (self->search_entry, "changed",
                           G_CALLBACK (on_search_changed), self, 0);
  nuvashalauncher_ui_prepare_icon_button (GTK_WIDGET (self->search_button), _("Search"));
  gtk_widget_set_valign (GTK_WIDGET (self->search_button), GTK_ALIGN_CENTER);
  g_signal_connect_object (self->search_button, "clicked",
                           G_CALLBACK (on_search_button_clicked), self, 0);
  {
    GtkEventController *keys = gtk_event_controller_key_new ();

    gtk_event_controller_set_propagation_phase (keys, GTK_PHASE_CAPTURE);
    gtk_widget_add_controller (GTK_WIDGET (self), keys);
    g_signal_connect_object (keys, "key-pressed", G_CALLBACK (on_search_key), self, 0);
  }

  gtk_widget_set_hexpand (GTK_WIDGET (self->search_entry), FALSE);
  gtk_box_append (GTK_BOX (row), GTK_WIDGET (self->search_button));
  gtk_box_append (GTK_BOX (row), GTK_WIDGET (self->search_bar));
  {
    gtk_widget_set_hexpand (GTK_WIDGET (self->search_spacer), TRUE);
    gtk_box_append (GTK_BOX (row), GTK_WIDGET (self->search_spacer));
  }
  gtk_box_append (GTK_BOX (row), actions);
  gtk_widget_set_hexpand (row, TRUE);
  gtk_box_append (GTK_BOX (inner), row);
  self->bar = GTK_BOX (row);
  self->actions_box = g_object_ref_sink (GTK_BOX (actions));
  g_object_ref (self->search_bar);
  g_object_ref (self->search_button);

  /* Virtualized list view of log lines. */
  self->store = g_list_store_new (LOG_LINE_TYPE_ITEM);
  self->filter = gtk_custom_filter_new (log_filter_match_func, self, NULL);
  self->filter_model = gtk_filter_list_model_new (
    G_LIST_MODEL (g_object_ref (self->store)),
    GTK_FILTER (g_object_ref (self->filter)));
  self->selection = gtk_no_selection_new (
    G_LIST_MODEL (g_object_ref (self->filter_model)));

  factory = gtk_signal_list_item_factory_new ();
  g_signal_connect (factory, "setup", G_CALLBACK (log_row_setup), NULL);
  g_signal_connect (factory, "bind", G_CALLBACK (log_row_bind), NULL);
  g_signal_connect (factory, "unbind", G_CALLBACK (log_row_unbind), NULL);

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
  g_clear_object (&self->header_search_clamp);
  g_clear_object (&self->search_bar);
  self->search_entry = NULL;
  g_clear_object (&self->search_button);
  g_clear_object (&self->actions_box);

  /* The launcher outlives this page while a game is still running, so
     the connections go before anything else can arrive. */
  if (self->launcher != NULL)
    g_signal_handlers_disconnect_by_data (self->launcher, self);

  g_clear_handle_id (&self->search_timer, g_source_remove);
  g_clear_handle_id (&self->scroll_idle, g_source_remove);

  if (self->filter != NULL)
    gtk_custom_filter_set_filter_func (self->filter, NULL, NULL, NULL);
  g_clear_object (&self->selection);
  g_clear_object (&self->filter_model);
  g_clear_object (&self->filter);
  g_clear_object (&self->store);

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
  g_clear_pointer (&self->filter_query_folded, g_free);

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
  /* Everything is built in nuvashalauncher_logs_page_new(), which knows the launcher
     the page follows. */
  (void) self;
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
  if (self->header_search_clamp == NULL)
    {
      self->header_search_clamp = ADW_CLAMP (g_object_ref_sink (adw_clamp_new ()));
      adw_clamp_set_maximum_size (self->header_search_clamp, 460);
      gtk_widget_set_hexpand (GTK_WIDGET (self->header_search_clamp), TRUE);
    }

  gtk_widget_set_visible (GTK_WIDGET (self->search_button), FALSE);

  gtk_box_remove (self->bar, GTK_WIDGET (self->search_bar));
  adw_clamp_set_child (self->header_search_clamp, GTK_WIDGET (self->search_bar));
  gtk_widget_set_hexpand (GTK_WIDGET (self->search_bar), TRUE);
  gtk_widget_set_visible (GTK_WIDGET (self->header_search_clamp),
                          gtk_widget_get_visible (GTK_WIDGET (self->search_bar)));
  adw_header_bar_set_title_widget (header, GTK_WIDGET (self->header_search_clamp));

  if (gtk_widget_get_parent (GTK_WIDGET (self->actions_box)) == GTK_WIDGET (self->bar))
    gtk_box_remove (self->bar, GTK_WIDGET (self->actions_box));
  adw_header_bar_pack_end (header, GTK_WIDGET (self->actions_box));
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
  adw_header_bar_set_title_widget (header, NULL);
  gtk_widget_set_visible (GTK_WIDGET (self->search_button), TRUE);
  if (gtk_widget_is_ancestor (GTK_WIDGET (self->actions_box), GTK_WIDGET (header)))
    adw_header_bar_remove (header, GTK_WIDGET (self->actions_box));
  if (gtk_widget_get_parent (GTK_WIDGET (self->actions_box)) != GTK_WIDGET (self->bar))
    gtk_box_append (self->bar, GTK_WIDGET (self->actions_box));
  gtk_widget_set_visible (GTK_WIDGET (self->bar), TRUE);

  adw_clamp_set_child (self->header_search_clamp, NULL);
  gtk_box_prepend (self->bar, GTK_WIDGET (self->search_bar));
  gtk_widget_set_hexpand (GTK_WIDGET (self->search_bar),
                          gtk_widget_get_visible (GTK_WIDGET (self->search_bar)));
}
