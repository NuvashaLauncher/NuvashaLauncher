/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Live game log page: line formatting, GtkTextView buffer, and toolbar actions. */
#include "config.h"
#include "logs-page-private.h"
#include "download/http-client.h"
#include "util/fs.h"
#include "util/i18n.h"
#include "widgets/ui-feedback.h"

#include <json-glib/json-glib.h>
#include <libsoup/soup.h>
#include <string.h>

#define LOG_UPLOAD_MAX_CONNECTIONS 2
#define LOG_UPLOAD_MAX_BYTES (5 * 1024 * 1024)
#define DPASTE_MAX_BYTES (900 * 1024)

G_DEFINE_FINAL_TYPE (NuvashaLauncherLogsPage, nuvashalauncher_logs_page, GTK_TYPE_BOX)

static void
update_tag_colors (NuvashaLauncherLogsPage *self)
{
  gboolean dark = adw_style_manager_get_dark (adw_style_manager_get_default ());

  static const char *const colors[NUVASHA_LOG_LEVEL_COUNT][2] = {
    [NUVASHA_LOG_LAUNCHER] = { "#1a5fb4", "#99c1f1" },
    [NUVASHA_LOG_DEBUG] = { "#5e5c64", "#9a9996" },
    [NUVASHA_LOG_WARNING] = { "#c64600", "#ffbe6f" },
    [NUVASHA_LOG_ERROR] = { "#c01c28", "#ff7b63" },
    [NUVASHA_LOG_FATAL] = { "#c01c28", "#ff7b63" }
  };
  for (guint i = 0; i < NUVASHA_LOG_LEVEL_COUNT; i++)
    if (self->level_tags[i] && colors[i][0])
      g_object_set (self->level_tags[i], "foreground", colors[i][dark ? 1 : 0], NULL);
  if (self->enabled_tag)
    g_object_set (self->enabled_tag, "foreground", dark ? "#8bd5bc" : "#146451", NULL);
  if (self->disabled_tag)
    g_object_set (self->disabled_tag, "foreground", "#ffffff", "foreground-set", dark, NULL);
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

typedef struct
{
  GString *run;
  GtkTextTag *tag;
  gboolean has_content;
} LogBatchBuffer;

static void
log_batch_flush (NuvashaLauncherLogsPage *self, LogBatchBuffer *batch)
{
  GtkTextIter end;

  if (batch->run->len == 0)
    return;

  gtk_text_buffer_get_end_iter (self->buffer, &end);
  if (batch->tag)
    gtk_text_buffer_insert_with_tags (self->buffer, &end, batch->run->str,
                                      (gint) batch->run->len, batch->tag, NULL);
  else
    gtk_text_buffer_insert (self->buffer, &end, batch->run->str, (gint) batch->run->len);
  g_string_truncate (batch->run, 0);
}

static void
log_batch_append_line (NuvashaLauncherLogsPage *self,
                       LogBatchBuffer          *batch,
                       const char              *raw_line)
{
  NuvashaLauncherLogLevel level;
  g_autofree char *text = nuvashalauncher_launcher_format_log_entry (raw_line, &level);

  if (text == NULL || (*text == '\0' && level != NUVASHA_LOG_LAUNCHER))
    return;

  if (!g_utf8_validate (text, -1, NULL))
    {
      char *valid = g_utf8_make_valid (text, -1);
      g_free (text);
      text = valid;
    }

  /* Insert consecutive lines with the same style in one GTK operation. */
  GtkTextTag *tag = self->level_tags[level];
  if (batch->has_content)
    g_string_append_c (batch->run, '\n');
  if (level == NUVASHA_LOG_LAUNCHER && g_str_has_prefix (text, "  "))
    {
      tag = NULL;
      gboolean enabled = g_str_has_prefix (text, "  [✔] ");
      if (enabled || g_str_has_prefix (text, "  [✘] "))
        {
          log_batch_flush (self, batch);
          batch->tag = NULL;
          g_string_append (batch->run, "  [");
          log_batch_flush (self, batch);
          batch->tag = enabled ? self->enabled_tag : self->disabled_tag;
          g_string_append (batch->run, enabled ? "✔" : "✘");
          log_batch_flush (self, batch);
          batch->tag = NULL;
          g_string_append (batch->run, g_utf8_next_char (text + 3));
          batch->has_content = TRUE;
          return;
        }
    }
  if (level == NUVASHA_LOG_LAUNCHER && tag && g_str_has_suffix (text, ":"))
    {
      log_batch_flush (self, batch);
      GtkTextIter end;
      gtk_text_buffer_get_end_iter (self->buffer, &end);
      gtk_text_buffer_insert_with_tags (self->buffer, &end, text, -1, tag, self->heading_tag, NULL);
      batch->has_content = TRUE;
      return;
    }
  if (batch->tag != tag)
    {
      log_batch_flush (self, batch);
      batch->tag = tag;
    }
  g_string_append (batch->run, text);
  batch->has_content = TRUE;
}

static gboolean
trim_buffer_to_limit (NuvashaLauncherLogsPage *self, guint limit)
{
  gint line_count = gtk_text_buffer_get_line_count (self->buffer);

  if (limit == 0 || (guint) line_count <= limit)
    return FALSE;

  GtkTextIter start, cut;
  gtk_text_buffer_get_start_iter (self->buffer, &start);
  gtk_text_buffer_get_iter_at_line (self->buffer, &cut, line_count - (gint) limit);
  gtk_text_buffer_delete (self->buffer, &start, &cut);
  return TRUE;
}

typedef struct
{
  NuvashaLauncherLogsPage *page;
  LogBatchBuffer           batch;
} ReloadLogState;

static void
reload_log_line_cb (gpointer data, gpointer user_data)
{
  ReloadLogState *state = user_data;
  log_batch_append_line (state->page, &state->batch, data);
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
    {
      ReloadLogState state = {
        .page = self,
        .batch = { .run = g_string_new (NULL), .has_content = FALSE },
      };
      nuvashalauncher_launcher_foreach_log_line (self->launcher, reload_log_line_cb, &state);
      log_batch_flush (self, &state.batch);
      g_string_free (state.batch.run, TRUE);
    }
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
  gint prev_chars;
  gboolean trimmed;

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

  prev_chars = start_idx > 0 ? 0 : gtk_text_buffer_get_char_count (self->buffer);

  {
    LogBatchBuffer batch = {
      .run = g_string_new (NULL),
      .has_content = gtk_text_buffer_get_char_count (self->buffer) > 0,
    };

    for (guint i = start_idx; i < lines->len; i++)
      log_batch_append_line (self, &batch, g_ptr_array_index (lines, i));
    log_batch_flush (self, &batch);
    g_string_free (batch.run, TRUE);
  }

  trimmed = trim_buffer_to_limit (self, limit);

  self->auto_scrolling = FALSE;
  self->following = prev_following;

  if (self->search_query != NULL)
    {
      if (start_idx > 0 || trimmed)
        logs_page_refresh_search (self, FALSE);
      else
        logs_page_search_append (self, prev_chars);
    }

  if (self->following)
    logs_page_schedule_scroll_to_end (self);
}

/* ---------------------------------------------------------- *
 * Log menu actions
 * ---------------------------------------------------------- */

static void
on_copy_action (GSimpleAction *action G_GNUC_UNUSED,
                GVariant      *parameter G_GNUC_UNUSED,
                gpointer       user_data)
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
on_clear_action (GSimpleAction *action G_GNUC_UNUSED,
                 GVariant      *parameter G_GNUC_UNUSED,
                 gpointer       user_data)
{
  NuvashaLauncherLogsPage *self = NUVASHALAUNCHER_LOGS_PAGE (user_data);

  nuvashalauncher_launcher_clear_log (self->launcher);
  reload_log (self);
}

static void
on_open_folder_finished (GObject      *source,
                         GAsyncResult *result,
                         gpointer      user_data)
{
  g_autoptr (NuvashaLauncherLogsPage) self = NUVASHALAUNCHER_LOGS_PAGE (user_data);
  g_autoptr (GError) error = NULL;

  if (!gtk_file_launcher_launch_finish (GTK_FILE_LAUNCHER (source), result, &error) &&
      !g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
    nuvashalauncher_ui_show_error (GTK_WIDGET (self), _("Error"), error);
}

static void
on_open_folder_action (GSimpleAction *action G_GNUC_UNUSED,
                       GVariant      *parameter G_GNUC_UNUSED,
                       gpointer       user_data)
{
  NuvashaLauncherLogsPage *self = NUVASHALAUNCHER_LOGS_PAGE (user_data);
  g_autofree char *directory =
    nuvashalauncher_launcher_get_log_directory (self->launcher);
  g_autoptr (GError) error = NULL;

  if (directory == NULL)
    return;

  if (!nuvashalauncher_fs_make_directory (directory, 0755, &error))
    {
      nuvashalauncher_ui_show_error (GTK_WIDGET (self), _("Error"), error);
      return;
    }

  g_autoptr (GFile) file = g_file_new_for_path (directory);
  g_autoptr (GtkFileLauncher) launcher = gtk_file_launcher_new (file);
  GtkRoot *root = gtk_widget_get_root (GTK_WIDGET (self));
  gtk_file_launcher_launch (launcher,
                            GTK_IS_WINDOW (root) ? GTK_WINDOW (root) : NULL,
                            NULL, on_open_folder_finished, g_object_ref (self));
}

static void
free_upload_url (gpointer data, GClosure *closure G_GNUC_UNUSED)
{
  g_free (data);
}

static void
on_upload_dialog_response (AdwAlertDialog *dialog G_GNUC_UNUSED,
                           const char     *response,
                           gpointer        user_data)
{
  char *url = user_data;

  if (g_strcmp0 (response, "open") == 0 && url != NULL)
    {
      g_autoptr (GtkUriLauncher) launcher = gtk_uri_launcher_new (url);
      gtk_uri_launcher_launch (launcher, NULL, NULL, NULL, NULL);
    }
}

static void
on_paste_upload_finished (GObject      *source,
                          GAsyncResult *result,
                          gpointer      user_data)
{
  g_autoptr (NuvashaLauncherLogsPage) self = NUVASHALAUNCHER_LOGS_PAGE (user_data);
  g_autofree char *service = g_steal_pointer (&self->upload_service);
  g_autoptr (GError) error = NULL;
  SoupMessage *soup_msg = soup_session_get_async_result_message (SOUP_SESSION (source), result);
  guint status = soup_msg != NULL ? soup_message_get_status (soup_msg) : 0;
  g_autoptr (GBytes) body =
    soup_session_send_and_read_finish (SOUP_SESSION (source), result, &error);

  g_clear_object (&self->upload_cancellable);

  if (self->buffer == NULL || gtk_widget_get_root (GTK_WIDGET (self)) == NULL)
    return;

  if (body == NULL)
    {
      if (!nuvashalauncher_error_is_cancelled (error))
        nuvashalauncher_ui_show_error (GTK_WIDGET (self), _("Upload Failed"), error);
      return;
    }

  if (status >= 400)
    {
      g_autoptr (GError) http_err = g_error_new (
        G_IO_ERROR, G_IO_ERROR_FAILED,
        "HTTP %u: %s", status,
        soup_status_get_phrase (status) != NULL ? soup_status_get_phrase (status) : "Error");
      nuvashalauncher_ui_show_error (GTK_WIDGET (self), _("Upload Failed"), http_err);
      return;
    }

  gsize len = 0;
  const char *data = g_bytes_get_data (body, &len);
  g_autofree char *url_owned = NULL;

  if (g_strcmp0 (service, "0x0st") == 0 || g_strcmp0 (service, "dpaste") == 0)
    {
      g_autofree char *raw = g_strndup (data != NULL ? data : "", len);
      g_strstrip (raw);
      if (g_str_has_prefix (raw, "http://") || g_str_has_prefix (raw, "https://"))
        url_owned = g_steal_pointer (&raw);
      else
        {
          g_autoptr (GError) api_error = g_error_new (
            G_IO_ERROR, G_IO_ERROR_FAILED,
            "%s", raw[0] != '\0' ? raw : _("The paste service rejected the log upload."));
          nuvashalauncher_ui_show_error (GTK_WIDGET (self), _("Upload Failed"), api_error);
          return;
        }
    }
  else
    {
      g_autoptr (JsonParser) parser = json_parser_new ();
      if (!json_parser_load_from_data (parser, data, (gssize) len, &error))
        {
          nuvashalauncher_ui_show_error (GTK_WIDGET (self), _("Upload Failed"), error);
          return;
        }

      JsonNode *root = json_parser_get_root (parser);
      JsonObject *obj = (root != NULL && JSON_NODE_HOLDS_OBJECT (root))
                          ? json_node_get_object (root)
                          : NULL;
      gboolean success = obj != NULL &&
                         json_object_get_boolean_member_with_default (obj, "success", FALSE);
      const char *url = obj != NULL
                          ? json_object_get_string_member_with_default (obj, "url", NULL)
                          : NULL;

      if (!success || url == NULL || *url == '\0')
        {
          const char *api_err = obj != NULL
                                  ? json_object_get_string_member_with_default (obj, "error", NULL)
                                  : NULL;
          g_autoptr (GError) api_error = g_error_new_literal (
            G_IO_ERROR, G_IO_ERROR_FAILED,
            api_err != NULL && *api_err != '\0' ? api_err : _("mclo.gs rejected the log upload."));
          nuvashalauncher_ui_show_error (GTK_WIDGET (self), _("Upload Failed"), api_error);
          return;
        }
      url_owned = g_strdup (url);
    }

  GdkDisplay *display = gtk_widget_get_display (GTK_WIDGET (self));
  if (display != NULL)
    {
      GdkClipboard *clipboard = gdk_display_get_clipboard (display);
      if (clipboard != NULL)
        gdk_clipboard_set_text (clipboard, url_owned);
    }

  g_autofree char *msg =
    g_strdup_printf (_("The link has been copied to your clipboard:\n%s"), url_owned);
  AdwAlertDialog *dialog = ADW_ALERT_DIALOG (adw_alert_dialog_new (_("Log Uploaded"), msg));
  adw_alert_dialog_add_responses (dialog,
                                  "close", _("Close"),
                                  "open",  _("Open"),
                                  NULL);
  adw_alert_dialog_set_default_response (dialog, "close");
  adw_alert_dialog_set_close_response (dialog, "close");
  g_signal_connect_data (dialog, "response",
                         G_CALLBACK (on_upload_dialog_response),
                         g_steal_pointer (&url_owned), free_upload_url, 0);
  adw_dialog_present (ADW_DIALOG (dialog), GTK_WIDGET (self));
}

static void
start_log_upload (NuvashaLauncherLogsPage *self, const char *service)
{
  GtkTextIter start, end;

  if (self->buffer == NULL || self->upload_cancellable != NULL)
    return;

  gtk_text_buffer_get_bounds (self->buffer, &start, &end);
  if (gtk_text_iter_equal (&start, &end))
    return;

  g_autofree char *raw_content = gtk_text_buffer_get_text (self->buffer, &start, &end, FALSE);
  if (raw_content == NULL || *raw_content == '\0')
    return;

  /* Cap upload size to the tail of the log so huge logs don't stall or hit HTTP 413. */
  gsize max_bytes = (g_strcmp0 (service, "dpaste") == 0) ? DPASTE_MAX_BYTES : LOG_UPLOAD_MAX_BYTES;
  gsize raw_len = strlen (raw_content);
  const char *slice = raw_content;
  if (raw_len > max_bytes)
    {
      slice = raw_content + (raw_len - max_bytes);
      const char *nl = strchr (slice, '\n');
      if (nl != NULL && nl[1] != '\0')
        slice = nl + 1;
    }

  /* Redact home directory path when uploading to generic public paste services. */
  g_autofree char *content = NULL;
  if (g_strcmp0 (service, "0x0st") == 0 || g_strcmp0 (service, "dpaste") == 0)
    {
      const char *home = g_get_home_dir ();
      if (home != NULL && home[0] != '\0')
        {
          g_auto (GStrv) parts = g_strsplit (slice, home, -1);
          content = g_strjoinv ("~", parts);
        }
    }
  if (content == NULL)
    content = g_strdup (slice);

  g_autoptr (SoupSession) session =
    nuvashalauncher_http_session_new (0, LOG_UPLOAD_MAX_CONNECTIONS, 0);
  g_autoptr (SoupMessage) message = NULL;

  if (g_strcmp0 (service, "0x0st") == 0)
    {
      g_autoptr (SoupMultipart) mp = soup_multipart_new (SOUP_FORM_MIME_TYPE_MULTIPART);
      g_autoptr (GBytes) file_bytes = g_bytes_new (content, strlen (content));
      soup_multipart_append_form_file (mp, "file", "minecraft.log", "text/plain", file_bytes);
      message = soup_message_new_from_multipart ("https://0x0.st", mp);
    }
  else if (g_strcmp0 (service, "dpaste") == 0)
    {
      g_autofree char *form = soup_form_encode ("content", content, "format", "url",
                                                "lexer", "text", NULL);
      gsize form_len = strlen (form);
      g_autoptr (GBytes) payload = g_bytes_new_take (g_steal_pointer (&form), form_len);
      message = soup_message_new ("POST", "https://dpaste.org/api/");
      soup_message_set_request_body_from_bytes (message, "application/x-www-form-urlencoded", payload);
    }
  else
    {
      g_autofree char *form = soup_form_encode ("content", content, NULL);
      gsize form_len = strlen (form);
      g_autoptr (GBytes) payload = g_bytes_new_take (g_steal_pointer (&form), form_len);
      message = soup_message_new ("POST", "https://api.mclo.gs/1/log");
      soup_message_set_request_body_from_bytes (message, "application/x-www-form-urlencoded", payload);
    }

  g_free (self->upload_service);
  self->upload_service = g_strdup (service != NULL ? service : "mclogs");
  self->upload_cancellable = g_cancellable_new ();
  soup_session_send_and_read_async (session, message, G_PRIORITY_DEFAULT,
                                    self->upload_cancellable,
                                    on_paste_upload_finished,
                                    g_object_ref (self));
}

static void
on_upload_action (GSimpleAction *action G_GNUC_UNUSED,
                  GVariant      *parameter G_GNUC_UNUSED,
                  gpointer       user_data)
{
  NuvashaLauncherLogsPage *self = NUVASHALAUNCHER_LOGS_PAGE (user_data);
  g_autoptr (NuvashaLauncherSettings) settings = nuvashalauncher_settings_new ();
  start_log_upload (self, nuvashalauncher_settings_get_log_paste_service (settings));
}

static void
on_upload_mclogs_action (GSimpleAction *action G_GNUC_UNUSED,
                         GVariant      *parameter G_GNUC_UNUSED,
                         gpointer       user_data)
{
  start_log_upload (NUVASHALAUNCHER_LOGS_PAGE (user_data), "mclogs");
}

static void
on_upload_0x0st_action (GSimpleAction *action G_GNUC_UNUSED,
                        GVariant      *parameter G_GNUC_UNUSED,
                        gpointer       user_data)
{
  start_log_upload (NUVASHALAUNCHER_LOGS_PAGE (user_data), "0x0st");
}

static void
on_upload_dpaste_action (GSimpleAction *action G_GNUC_UNUSED,
                         GVariant      *parameter G_GNUC_UNUSED,
                         gpointer       user_data)
{
  start_log_upload (NUVASHALAUNCHER_LOGS_PAGE (user_data), "dpaste");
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

  /* State and detail labels are not shown on the logs page. */

  nuvashalauncher_ui_prepare_icon_button (self->search_clear, _("Clear"));
  g_signal_connect_object (self->search_clear, "clicked",
                           G_CALLBACK (logs_page_clear_query), self, 0);

  {
    static const GActionEntry actions[] = {
      { "copy",          on_copy_action,          NULL, NULL, NULL, { 0 } },
      { "clear",         on_clear_action,         NULL, NULL, NULL, { 0 } },
      { "upload",        on_upload_action,        NULL, NULL, NULL, { 0 } },
      { "upload-mclogs", on_upload_mclogs_action, NULL, NULL, NULL, { 0 } },
      { "upload-0x0st",  on_upload_0x0st_action,  NULL, NULL, NULL, { 0 } },
      { "upload-dpaste", on_upload_dpaste_action, NULL, NULL, NULL, { 0 } },
      { "open-folder",   on_open_folder_action,   NULL, NULL, NULL, { 0 } },
    };
    g_autoptr (GSimpleActionGroup) group = g_simple_action_group_new ();
    g_autoptr (GMenu) menu = g_menu_new ();
    g_autoptr (GMenu) edit_section = g_menu_new ();
    g_autoptr (GMenu) share_section = g_menu_new ();
    g_autoptr (GMenu) upload_submenu = g_menu_new ();

    g_action_map_add_action_entries (G_ACTION_MAP (group), actions,
                                     G_N_ELEMENTS (actions), self);
    gtk_widget_insert_action_group (GTK_WIDGET (self->menu_button), "logs",
                                    G_ACTION_GROUP (group));

    g_menu_append (edit_section, _("Copy"), "logs.copy");
    g_menu_append (edit_section, _("Clear"), "logs.clear");
    g_menu_append_section (menu, NULL, G_MENU_MODEL (edit_section));

    g_menu_append (share_section, _("Upload Log"), "logs.upload");
    g_menu_append (upload_submenu, "mclo.gs", "logs.upload-mclogs");
    g_menu_append (upload_submenu, "0x0.st", "logs.upload-0x0st");
    g_menu_append (upload_submenu, "dpaste.org", "logs.upload-dpaste");
    g_menu_append_submenu (share_section, _("Upload to…"), G_MENU_MODEL (upload_submenu));
    g_menu_append (share_section, _("Open Folder"), "logs.open-folder");
    g_menu_append_section (menu, NULL, G_MENU_MODEL (share_section));

    gtk_menu_button_set_menu_model (self->menu_button, G_MENU_MODEL (menu));
    gtk_widget_set_tooltip_text (GTK_WIDGET (self->menu_button), NULL);
    gtk_accessible_update_property (GTK_ACCESSIBLE (self->menu_button),
                                    GTK_ACCESSIBLE_PROPERTY_LABEL,
                                    _("Log Actions"), -1);
  }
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
  static const char *const names[NUVASHA_LOG_LEVEL_COUNT] = {
    [NUVASHA_LOG_LAUNCHER] = "log-launcher", [NUVASHA_LOG_TRACE] = "log-trace",
    [NUVASHA_LOG_DEBUG] = "log-debug", [NUVASHA_LOG_INFO] = "log-info",
    [NUVASHA_LOG_WARNING] = "log-warning", [NUVASHA_LOG_ERROR] = "log-error",
    [NUVASHA_LOG_FATAL] = "log-fatal"
  };
  for (guint i = 0; i < NUVASHA_LOG_LEVEL_COUNT; i++)
    if (names[i])
      self->level_tags[i] = gtk_text_buffer_create_tag (self->buffer, names[i], NULL);
  g_object_set (self->level_tags[NUVASHA_LOG_FATAL], "weight", PANGO_WEIGHT_BOLD, NULL);
  self->heading_tag = gtk_text_buffer_create_tag (self->buffer, "log-heading", "weight", PANGO_WEIGHT_BOLD, NULL);
  self->enabled_tag = gtk_text_buffer_create_tag (self->buffer, "log-enabled", NULL);
  self->disabled_tag = gtk_text_buffer_create_tag (self->buffer, "log-disabled", NULL);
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

  g_signal_connect_object (self->launcher, "output-batch",
                           G_CALLBACK (on_output_batch), self, 0);

  reload_log (self);
  self->first_map_handler =
    g_signal_connect_object (self, "map", G_CALLBACK (on_first_map), self, 0);

  return self;
}

static void
nuvashalauncher_logs_page_dispose (GObject *object)
{
  NuvashaLauncherLogsPage *self = NUVASHALAUNCHER_LOGS_PAGE (object);

  if (self->upload_cancellable != NULL)
    {
      g_cancellable_cancel (self->upload_cancellable);
      g_clear_object (&self->upload_cancellable);
    }

  if (self->first_map_handler != 0)
    {
      g_signal_handler_disconnect (self, self->first_map_handler);
      self->first_map_handler = 0;
    }

  if (self->header_bar != NULL)
    nuvashalauncher_logs_page_detach_header (self, self->header_bar);
  g_clear_object (&self->search_bar);
  g_clear_object (&self->search_button);

  /* The launcher outlives this page while a game is still running, so
     the connections go before anything else can arrive. */
  if (self->launcher != NULL)
    g_signal_handlers_disconnect_by_data (self->launcher, self);

  g_clear_handle_id (&self->search_timer, g_source_remove);
  g_clear_handle_id (&self->scroll_idle, g_source_remove);
  g_clear_object (&self->buffer);
  self->end_mark = NULL;
  memset (self->level_tags, 0, sizeof self->level_tags);
  self->heading_tag = NULL;
  self->enabled_tag = NULL;
  self->disabled_tag = NULL;
  self->match_tag = NULL;
  self->active_match_tag = NULL;
  self->view = NULL;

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
  g_clear_pointer (&self->upload_service, g_free);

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
    widget_class, NUVASHALAUNCHER_RESOURCE_PATH "/ui/logs-page.ui");
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherLogsPage, bar);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherLogsPage, search_button);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherLogsPage, menu_button);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherLogsPage, search_bar);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherLogsPage, search_entry);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherLogsPage, search_clear);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherLogsPage, match_count);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherLogsPage, match_arrows);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherLogsPage, prev_match_button);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherLogsPage, next_match_button);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherLogsPage, search_spacer);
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
  gtk_widget_set_visible (GTK_WIDGET (self->bar), TRUE);
}
