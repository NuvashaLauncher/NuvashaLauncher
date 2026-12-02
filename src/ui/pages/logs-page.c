/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "logs-page.h"
#include "i18n.h"
#include "ui-feedback.h"

#include <gdk/gdkevents.h>

struct _NuvashaLauncherLogsPage
{
  GtkBox parent_instance;

  NuvashaLauncher *launcher;

  GtkLabel *state;
  GtkLabel *detail;
  GtkButton *clear;
  GtkButton *open;
  GtkTextView *view;
  GtkScrolledWindow *scroller;
  GtkSearchEntry *search_bar;
  GtkSearchEntry *search_entry;
  GtkButton *search_button;
  GtkBox *search_spacer;
  GtkBox *bar;
  GtkBox *actions_box;
  AdwHeaderBar *header_bar;
  AdwClamp *header_search_clamp;

  /* Number of rendered lines and whether the view follows the end. */
  guint rendered;
  gboolean following;

  GQueue *lines; /* char*, one line per entry, in display order */
  gboolean filtered;

  /* Setting the adjustment while GTK is recalculating its bounds emits a
   * value-changed signal too. Keep that internal move from looking like a
   * user scrolling away from the live tail. */
  gboolean auto_scrolling;
  guint scroll_idle;

  GString *pending_text;
  guint pending_removed;
  guint flush_timer;
  guint search_timer;
};

G_DEFINE_FINAL_TYPE (NuvashaLauncherLogsPage, nuvashalauncher_logs_page, GTK_TYPE_BOX)

static void scroll_to_end (NuvashaLauncherLogsPage *self);
static void show_lines (NuvashaLauncherLogsPage *self);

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
display_line (const char *line)
{
  const char *body = NULL;
  const char *tag_start = NULL;
  const char *tag_end = NULL;
  g_autofree char *formatted = NULL;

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

          if (g_str_has_prefix (tag_start, "[stdout]"))
            {
              g_free (g_steal_pointer (&formatted));
              formatted = g_strdup_printf ("%.8s %s", line, body);
            }
          else if (g_str_has_prefix (tag_start, "[stderr]"))
            {
              g_free (g_steal_pointer (&formatted));
              formatted = g_strdup_printf ("%.8s [error] %s", line, body);
            }
        }
    }

  body = formatted;
  if (strlen (formatted) >= 10 && formatted[8] == ' ')
    body = formatted + 9;

  if (g_str_has_prefix (body, "<log4j:Event ") ||
      g_str_equal (body, "</log4j:Event>") ||
      g_str_equal (body, "</log4j:Message>"))
    return NULL;

  if (g_str_has_prefix (body, "<log4j:Message><![CDATA["))
    body += strlen ("<log4j:Message><![CDATA[");

  {
    const char *suffix = strstr (body, "]]></log4j:Message>");

    if (suffix != NULL)
      return g_strdup_printf ("%.8s %.*s", formatted, (int) (suffix - body),
                              body);
  }

  return g_steal_pointer (&formatted);
}

/* ---------------------------------------------------------- *
 * The lines
 *
 * The lines live in self->lines and the text view is only a picture of
 * them. That is what lets a search hide lines without losing any of
 * them: clearing the search puts them all back, and a line that arrives
 * while a search is on is kept even when it does not match.
 * ---------------------------------------------------------- */

/* Writes the lines that pass the current search into the view: one line
   per row and nothing else, so the view never grows an empty row at the
   end. A search that matches nothing leaves the view empty rather than
   showing the last line it happened to have. */
static void
show_lines (NuvashaLauncherLogsPage *self)
{
  GtkTextBuffer *buffer =
    gtk_text_view_get_buffer (GTK_TEXT_VIEW (self->view));
  const char *needle = NULL;
  GString *built = NULL;
  guint shown = 0;

  if (self->flush_timer != 0)
    {
      g_source_remove (self->flush_timer);
      self->flush_timer = 0;
    }

  if (self->search_timer != 0)
    {
      g_source_remove (self->search_timer);
      self->search_timer = 0;
    }
  if (self->pending_text != NULL)
    g_string_truncate (self->pending_text, 0);
  self->pending_removed = 0;

  if (self->search_entry != NULL)
    needle = gtk_editable_get_text (GTK_EDITABLE (self->search_entry));

  {
    gsize estimate = (gsize) g_queue_get_length (self->lines) * 96;
    built = g_string_sized_new (MAX (estimate, 256));
  }

  for (GList *item = self->lines->head; item != NULL; item = item->next)
    {
       const char *line = item->data;

      if (needle != NULL && *needle != '\0' &&
          strstr (line, needle) == NULL)
        continue;

      if (built->len > 0)
        g_string_append_c (built, '\n');

      g_string_append (built, line);
      shown++;
    }

  gtk_text_buffer_set_text (buffer, built->str,
                            (gint) MIN (built->len, (gsize) G_MAXINT));
  self->rendered = shown;

  g_string_free (built, TRUE);
}

static void
reload_log_line_cb (gpointer data, gpointer user_data)
{
  const char *raw_line = data;
  NuvashaLauncherLogsPage *self = user_data;
  g_autofree char *line = display_line (raw_line);

  if (line != NULL && *line != '\0')
    g_queue_push_tail (self->lines, g_steal_pointer (&line));
}

/* The whole log as it is now: what the page shows when it appears and
   after a clear. */
static void
reload_log (NuvashaLauncherLogsPage *self)
{
  g_queue_clear_full (self->lines, g_free);

  if (self->launcher != NULL)
    nuvashalauncher_launcher_foreach_log_line (self->launcher, reload_log_line_cb, self);

  self->filtered = FALSE;
  show_lines (self);
  self->following = TRUE;
  scroll_to_end (self);
}

static void
flush_pending_lines (NuvashaLauncherLogsPage *self)
{
  GtkTextBuffer *buffer;
  GtkTextIter start;
  GtkTextIter end;

  if (self->flush_timer != 0)
    {
      g_source_remove (self->flush_timer);
      self->flush_timer = 0;
    }

  if (self->search_timer != 0)
    {
      g_source_remove (self->search_timer);
      self->search_timer = 0;
    }

  if (self->pending_text == NULL || self->pending_text->len == 0 ||
      self->view == NULL)
    {
      self->pending_removed = 0;
      if (self->pending_text != NULL)
        g_string_truncate (self->pending_text, 0);
      return;
    }

  buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (self->view));

  if (self->pending_removed > 0)
    {
      gint total_lines = gtk_text_buffer_get_line_count (buffer);
      gint del_lines = (gint) self->pending_removed;

      if (del_lines >= total_lines)
        {
          gtk_text_buffer_get_bounds (buffer, &start, &end);
          gtk_text_buffer_delete (buffer, &start, &end);
        }
      else
        {
          gtk_text_buffer_get_start_iter (buffer, &start);
          gtk_text_buffer_get_iter_at_line (buffer, &end, del_lines);
          gtk_text_buffer_delete (buffer, &start, &end);
        }
      self->pending_removed = 0;
    }

  gtk_text_buffer_get_end_iter (buffer, &end);
  gtk_text_buffer_insert (buffer, &end, self->pending_text->str,
                          (gint) self->pending_text->len);
  g_string_truncate (self->pending_text, 0);
  self->rendered = g_queue_get_length (self->lines);

  if (self->following)
    schedule_scroll_to_end (self);
}

static gboolean
flush_pending_cb (gpointer user_data)
{
  NuvashaLauncherLogsPage *self = NUVASHALAUNCHER_LOGS_PAGE (user_data);

  self->flush_timer = 0;
  flush_pending_lines (self);
  return G_SOURCE_REMOVE;
}

static void
append_line (NuvashaLauncherLogsPage *self, const char *line)
{
  g_autofree char *display = display_line (line);
  guint limit = 0;
  guint removed = 0;

  if (display == NULL || *display == '\0')
    return;

  const char *needle = (self->filtered && self->search_entry != NULL)
    ? gtk_editable_get_text (GTK_EDITABLE (self->search_entry))
    : NULL;
  gboolean matches_filter = !self->filtered ||
    (needle != NULL && *needle != '\0' && strstr (display, needle) != NULL);

  if (matches_filter && self->view != NULL)
    {
      GtkTextBuffer *buffer =
        gtk_text_view_get_buffer (GTK_TEXT_VIEW (self->view));

      if (self->pending_text == NULL)
        self->pending_text = g_string_new (NULL);

      if (self->pending_text->len > 0 ||
          gtk_text_buffer_get_char_count (buffer) > 0)
        g_string_append_c (self->pending_text, '\n');

      g_string_append (self->pending_text, display);
    }

  limit = nuvashalauncher_launcher_get_line_limit (self->launcher);
  g_queue_push_tail (self->lines, g_steal_pointer (&display));

  /* The launcher drops the oldest line when its log is full, so the page
     drops the same one and stays the same log. */
  while (g_queue_get_length (self->lines) > limit)
    {
      g_free (g_queue_pop_head (self->lines));
      removed++;
    }

  /* Batch incoming lines over a 50ms window so rapid Minecraft startup output
     does not trigger per-line GTK layout passes (even when filtered). */
  if (self->view != NULL)
    {
      if (!self->filtered)
        self->pending_removed += removed;

      if ((matches_filter || (!self->filtered && removed > 0)) && self->flush_timer == 0)
        self->flush_timer = g_timeout_add (50, flush_pending_cb, self);

      return;
    }

  if (self->flush_timer != 0)
    {
      g_source_remove (self->flush_timer);
      self->flush_timer = 0;
    }

  if (self->search_timer != 0)
    {
      g_source_remove (self->search_timer);
      self->search_timer = 0;
    }
  if (self->pending_text != NULL)
    g_string_truncate (self->pending_text, 0);
  self->pending_removed = 0;

  show_lines (self);

  if (self->following)
    schedule_scroll_to_end (self);
}

/* ---------------------------------------------------------- *
 * Searching the lines
 * ---------------------------------------------------------- */

/* What is typed only ever changes what the view shows. Nothing is
   removed from self->lines, so an empty entry brings back every line
   there ever was. */
static gboolean
search_debounce_cb (gpointer user_data)
{
  NuvashaLauncherLogsPage *self = NUVASHALAUNCHER_LOGS_PAGE (user_data);

  self->search_timer = 0;
  show_lines (self);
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
      show_lines (self);
      /* Coming out of a search the end is not where the view was left, so it
         is scrolled there again: after clearing a search the user wants the
         live tail, not the one line they had found. */
      if (had_search)
        {
          self->following = TRUE;
          scroll_to_end (self);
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
 * words still in it looks like a search that is still on.
 *
 * GTK4 has no key-press-event signal and no stop-searching signal on
 * GtkSearchEntry, so the key is taken with a controller of its own. It is
 * added after the one inside the search entry and both run on the bubble
 * phase, so this one is asked first. */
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

static void
on_output (NuvashaLauncher *launcher G_GNUC_UNUSED, const char *line,
           gboolean stderr G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherLogsPage *self = NUVASHALAUNCHER_LOGS_PAGE (user_data);

  append_line (self, line);
}

/* ---------------------------------------------------------- *
 * Scrolling
 * ---------------------------------------------------------- */

static void
scroll_to_end (NuvashaLauncherLogsPage *self)
{
  GtkAdjustment *adjustment =
    gtk_scrolled_window_get_vadjustment (GTK_SCROLLED_WINDOW (self->scroller));
  gdouble end = gtk_adjustment_get_upper (adjustment) -
                gtk_adjustment_get_page_size (adjustment);
  gdouble lower = gtk_adjustment_get_lower (adjustment);

  end = MAX (lower, end);
  self->auto_scrolling = TRUE;
  gtk_adjustment_set_value (adjustment, end);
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

/* GtkTextView updates the adjustment's upper bound after its buffer changes.
 * Setting the value before that happens only reaches the old bottom. The
 * `changed` signal is the GTK-supported point at which the new bottom exists,
 * so follow it there when the user was already following the log. */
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
  g_signal_handlers_disconnect_by_data (self, self);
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
  GtkWidget *text;
  GtkWidget *inner;
  AdwViewStack *stack;
  AdwNavigationSplitView *split;
  AdwNavigationPage *page;
  AdwBanner *banner;
  GtkAdjustment *adjustment;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_LAUNCHER (launcher), NULL);

  self = g_object_new (NUVASHALAUNCHER_TYPE_LOGS_PAGE, NULL);
  self->launcher = g_object_ref (launcher);
  self->lines = g_queue_new ();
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

  self->clear = GTK_BUTTON (toolbar_button ("edit-clear-symbolic", _("Clear"),
                                G_CALLBACK (on_clear_clicked), self));

   self->open = GTK_BUTTON (toolbar_button ("folder-symbolic", _("Open folder"),
                                G_CALLBACK (on_open_clicked), self));
   actions = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
   gtk_widget_set_valign (actions, GTK_ALIGN_CENTER);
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

  /* The lines themselves. Read only: this is what the game printed,
     nothing to write into. */
  text = gtk_text_view_new ();
  gtk_text_view_set_editable (GTK_TEXT_VIEW (text), FALSE);
  gtk_text_view_set_cursor_visible (GTK_TEXT_VIEW (text), FALSE);
  gtk_text_view_set_monospace (GTK_TEXT_VIEW (text), TRUE);
  gtk_text_view_set_wrap_mode (GTK_TEXT_VIEW (text), GTK_WRAP_WORD_CHAR);
  gtk_text_view_set_left_margin (GTK_TEXT_VIEW (text), 12);
  gtk_text_view_set_top_margin (GTK_TEXT_VIEW (text), 6);
  gtk_text_view_set_bottom_margin (GTK_TEXT_VIEW (text), 6);
  self->view = GTK_TEXT_VIEW (text);

  self->scroller = GTK_SCROLLED_WINDOW (gtk_scrolled_window_new ());
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (self->scroller), text);
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (self->scroller),
                                  GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
  gtk_widget_set_vexpand (GTK_WIDGET (self->scroller), TRUE);

  card = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (card, "card");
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
  g_signal_connect_object (self->launcher, "output", G_CALLBACK (on_output),
                           self, 0);

  update_controls (self);
  reload_log (self);
   g_signal_connect_object (self, "map", G_CALLBACK (on_first_map), self, 0);

  return self;
}

static void
nuvashalauncher_logs_page_dispose (GObject *object)
{
  NuvashaLauncherLogsPage *self = NUVASHALAUNCHER_LOGS_PAGE (object);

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

  if (self->flush_timer != 0)
    {
      g_source_remove (self->flush_timer);
      self->flush_timer = 0;
    }

  if (self->search_timer != 0)
    {
      g_source_remove (self->search_timer);
      self->search_timer = 0;
    }

  if (self->scroll_idle != 0)
    {
      g_source_remove (self->scroll_idle);
      self->scroll_idle = 0;
    }

  g_clear_object (&self->state);
  g_clear_object (&self->detail);

  G_OBJECT_CLASS (nuvashalauncher_logs_page_parent_class)->dispose (object);
}

static void
nuvashalauncher_logs_page_finalize (GObject *object)
{
  NuvashaLauncherLogsPage *self = NUVASHALAUNCHER_LOGS_PAGE (object);

  g_clear_object (&self->launcher);
  if (self->pending_text != NULL)
    {
      g_string_free (self->pending_text, TRUE);
      self->pending_text = NULL;
    }
  if (self->lines != NULL)
    {
      g_queue_free_full (self->lines, g_free);
      self->lines = NULL;
    }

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
