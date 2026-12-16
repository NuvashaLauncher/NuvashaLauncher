#define _GNU_SOURCE

/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "launcher-private.h"
#include "util/i18n.h"

#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include <time.h>

/* Replace per-launch credentials before a line is retained, emitted or
 * shown. This also catches old Minecraft versions that print their complete
 * legacy session as "Session ID is token:...". */
static char *
censor_private_text (NuvashaLauncher *self, const char *text)
{
  const char *secrets[] = { self->log_session, self->log_access_token,
                            self->log_uuid };
  g_autofree char *result = NULL;
  gboolean has_secret = FALSE;

  if (text == NULL || *text == '\0')
    return NULL;

  for (guint i = 0; i < G_N_ELEMENTS (secrets); i++)
    if (secrets[i] != NULL && secrets[i][0] != '\0')
      {
        has_secret = TRUE;
        break;
      }

  if (!has_secret)
    return NULL;

  for (guint i = 0; i < G_N_ELEMENTS (secrets); i++)
    {
      const char *secret = secrets[i];
      const char *haystack = result != NULL ? result : text;
      const char *match;
      gsize secret_len;
      GString *out;

      if (secret == NULL || secret[0] == '\0')
        continue;

      match = strstr (haystack, secret);
      if (match == NULL)
        continue;

      secret_len = strlen (secret);
      out = g_string_sized_new (strlen (haystack));
      const char *cur = haystack;

      do
        {
          g_string_append_len (out, cur, (gssize) (match - cur));
          g_string_append_len (out, "***", 3);
          cur = match + secret_len;
          match = strstr (cur, secret);
        }
      while (match != NULL);

      g_string_append (out, cur);
      g_free (g_steal_pointer (&result));
      result = g_string_free (out, FALSE);
    }

  return g_steal_pointer (&result);
}

/* Internal launcher log buffer and formatting workflow. */

/* ---------------------------------------------------------- *
 * The log
 * ---------------------------------------------------------- */

guint
nuvashalauncher_launcher_get_line_limit (NuvashaLauncher *self)
{
  guint limit;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_LAUNCHER (self), 0);

  /* Read for every line that comes in, so a limit the user changes
     while a game runs takes effect at once. */
  limit = self->settings != NULL
            ? nuvashalauncher_settings_get_log_line_limit (self->settings)
            : NUVASHALAUNCHER_SETTINGS_DEFAULT_LOG_LINE_LIMIT;

  return limit > 0 ? limit : NUVASHALAUNCHER_SETTINGS_DEFAULT_LOG_LINE_LIMIT;
}

void
flush_log_batch (NuvashaLauncher *self)
{
  g_clear_handle_id (&self->batch_flush_source, g_source_remove);

  if (self->pending_batch == NULL || self->pending_batch->len == 0)
    return;

  g_autoptr (GPtrArray) batch = g_steal_pointer (&self->pending_batch);
  self->pending_batch = g_ptr_array_new_with_free_func ((GDestroyNotify) g_ref_string_release);

  if (g_signal_has_handler_pending (
        self, nuvashalauncher_launcher_signals[NUVASHALAUNCHER_LAUNCHER_SIGNAL_OUTPUT_BATCH],
        0, FALSE))
    g_signal_emit (
      self, nuvashalauncher_launcher_signals[NUVASHALAUNCHER_LAUNCHER_SIGNAL_OUTPUT_BATCH],
      0, batch);
}

static gboolean
on_batch_flush_timeout (gpointer user_data)
{
  NuvashaLauncher *self = NUVASHALAUNCHER_LAUNCHER (user_data);

  self->batch_flush_source = 0;
  flush_log_batch (self);
  return G_SOURCE_REMOVE;
}

/* One line of the log: the time it happened, where it came from and the
 * line itself. Everything a game prints goes through here, and so does
 * everything nuvashalauncher says about the launch. */
void
log_line_raw (NuvashaLauncher *self,
              const char      *tag,
              const char      *text)
{
  time_t current_second = (time_t) (g_get_real_time () / G_USEC_PER_SEC);
  g_autofree char *censored = NULL;
  const char *safe_body = NULL;
  char *line = NULL;
  gboolean emit_single;
  gboolean emit_batch;
  guint limit;

  censored = censor_private_text (self, text);
  safe_body = censored != NULL ? censored : (text != NULL ? text : "");

  if (self->last_log_stamp[0] == '\0' || current_second != self->last_log_second)
    {
      struct tm local_tm;
      self->last_log_second = current_second;
      if (localtime_r (&current_second, &local_tm) != NULL)
        snprintf (self->last_log_stamp, sizeof (self->last_log_stamp),
                  "%02d:%02d:%02d",
                  local_tm.tm_hour, local_tm.tm_min, local_tm.tm_sec);
      else
        g_strlcpy (self->last_log_stamp, "--:--:--", sizeof (self->last_log_stamp));
    }

  /* The time it happened, where it came from and the line itself. */
  {
    char stack_buf[512];
    int n = snprintf (stack_buf, sizeof (stack_buf), "%s [%s] %s",
                      self->last_log_stamp, tag, safe_body);
    if (n >= 0 && (gsize) n < sizeof (stack_buf))
      line = g_ref_string_new_len (stack_buf, (gssize) n);
    else
      {
        g_autofree char *heap_line =
          g_strdup_printf ("%s [%s] %s", self->last_log_stamp, tag, safe_body);
        line = g_ref_string_new (heap_line);
      }
  }

  limit = nuvashalauncher_launcher_get_line_limit (self);

  g_queue_push_tail (self->lines, line);

  /* The oldest line goes first: a long game must not grow the log for
     ever. */
  while (g_queue_get_length (self->lines) > limit)
    g_ref_string_release (g_queue_pop_head (self->lines));

  emit_single = g_signal_has_handler_pending (
    self, nuvashalauncher_launcher_signals[NUVASHALAUNCHER_LAUNCHER_SIGNAL_OUTPUT],
    0, FALSE);
  emit_batch = self->pending_batch != NULL &&
    g_signal_has_handler_pending (
      self, nuvashalauncher_launcher_signals[NUVASHALAUNCHER_LAUNCHER_SIGNAL_OUTPUT_BATCH],
      0, FALSE);

  if (emit_single)
    g_signal_emit (self, nuvashalauncher_launcher_signals[NUVASHALAUNCHER_LAUNCHER_SIGNAL_OUTPUT], 0,
                   line, g_strcmp0 (tag, TAG_STDERR) == 0);

  if (emit_batch)
    {
      g_ptr_array_add (self->pending_batch, g_ref_string_acquire (line));
      if (self->pending_batch->len > limit)
        g_ptr_array_remove_range (self->pending_batch, 0,
                                  self->pending_batch->len - limit);
      if (self->batch_flush_source == 0)
        self->batch_flush_source = g_timeout_add (50, on_batch_flush_timeout, self);
    }
}

void
log_line (NuvashaLauncher *self,
          const char  *tag,
          const char  *format,
          ...)
{
  g_autofree char *body = NULL;
  va_list args;

  va_start (args, format);
  body = g_strdup_vprintf (format, args);
  va_end (args);

  log_line_raw (self, tag, body);
}

guint
nuvashalauncher_launcher_get_line_count (NuvashaLauncher *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_LAUNCHER (self), 0);

  return g_queue_get_length (self->lines);
}

char *
nuvashalauncher_launcher_get_log_text (NuvashaLauncher *self)
{
  GString *text;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_LAUNCHER (self), g_strdup (""));

  text = g_string_sized_new ((gsize) g_queue_get_length (self->lines) * 80);

  for (GList *item = self->lines->head; item != NULL; item = item->next)
    {
      if (item != self->lines->head)
        g_string_append_c (text, '\n');

      g_string_append (text, item->data);
    }

  return g_string_free (text, FALSE);
}

void
nuvashalauncher_launcher_foreach_log_line (NuvashaLauncher *self,
                                           GFunc            func,
                                           gpointer         user_data)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_LAUNCHER (self));
  g_return_if_fail (func != NULL);

  g_queue_foreach (self->lines, func, user_data);
}

void
nuvashalauncher_launcher_clear_log (NuvashaLauncher *self)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_LAUNCHER (self));

  g_clear_handle_id (&self->batch_flush_source, g_source_remove);
  if (self->pending_batch != NULL)
    g_ptr_array_set_size (self->pending_batch, 0);
  g_queue_clear_full (self->lines, (GDestroyNotify) g_ref_string_release);
}

static gboolean
strip_log4j_suffix (const char *body,
                    gsize      *len_inout,
                    gboolean   *had_xml_inout,
                    gboolean   *is_error_inout)
{
  static const struct {
    const char *tag;
    gboolean    is_throwable;
  } suffixes[] = {
    { "]]></log4j:Message>", FALSE },
    { "]]></log4j:Throwable>", TRUE },
  };
  gsize len = *len_inout;

  while (len > 0 && (body[len - 1] == ' ' || body[len - 1] == '\t' || body[len - 1] == '\r'))
    len--;

  for (guint i = 0; i < G_N_ELEMENTS (suffixes); i++)
    {
      gsize tag_len = strlen (suffixes[i].tag);
      if (len >= tag_len &&
          memcmp (body + len - tag_len, suffixes[i].tag, tag_len) == 0)
        {
          *len_inout = len - tag_len;
          *had_xml_inout = TRUE;
          if (suffixes[i].is_throwable)
            *is_error_inout = TRUE;
          return TRUE;
        }
    }

  return FALSE;
}

char *
nuvashalauncher_launcher_format_log_line (const char *line,
                                          gboolean   *out_is_error)
{
  gboolean is_error = out_is_error != NULL ? *out_is_error : FALSE;
  gboolean has_timestamp = FALSE;
  gboolean had_xml = FALSE;
  const char *body = line;
  const char *trimmed = NULL;
  const char *content = NULL;
  gsize content_len = 0;
  char *result = NULL;

  if (line == NULL)
    return NULL;

  has_timestamp = strnlen (line, 9) == 9 && line[2] == ':' &&
                  line[5] == ':' && line[8] == ' ';
  if (has_timestamp)
    body = line + 9;

  if (has_timestamp && body[0] == '[')
    {
      const char *tag_end = strchr (body, ']');
      if (tag_end != NULL && tag_end[1] == ' ')
        {
          if (g_str_has_prefix (body, "[stdout]") ||
              g_str_has_prefix (body, "[state]"))
            {
              body = tag_end + 2;
            }
          else if (g_str_has_prefix (body, "[stderr]"))
            {
              body = tag_end + 2;
              is_error = TRUE;
            }
        }
    }

  trimmed = body;
  while (*trimmed == ' ' || *trimmed == '\t')
    trimmed++;

  if (g_str_has_prefix (trimmed, "<log4j:Event ") ||
      g_str_equal (trimmed, "</log4j:Event>") ||
      g_str_equal (trimmed, "</log4j:Message>") ||
      g_str_equal (trimmed, "</log4j:Throwable>") ||
      g_str_equal (trimmed, "]]></log4j:Message>") ||
      g_str_equal (trimmed, "]]></log4j:Throwable>"))
    return NULL;

  if (g_str_has_prefix (trimmed, "<log4j:Message><![CDATA["))
    {
      content = trimmed + strlen ("<log4j:Message><![CDATA[");
      had_xml = TRUE;
    }
  else if (g_str_has_prefix (trimmed, "<log4j:Throwable><![CDATA["))
    {
      content = trimmed + strlen ("<log4j:Throwable><![CDATA[");
      had_xml = TRUE;
      is_error = TRUE;
    }
  else
    {
      content = body;
    }

  content_len = strlen (content);
  strip_log4j_suffix (content, &content_len, &had_xml, &is_error);

  if (had_xml)
    {
      gsize non_ws = content_len;
      while (non_ws > 0 && (content[non_ws - 1] == ' ' || content[non_ws - 1] == '\t' ||
                            content[non_ws - 1] == '\r'))
        non_ws--;
      if (non_ws == 0)
        return NULL;
    }

  if (has_timestamp && is_error && g_str_has_prefix (line + 9, "[stderr] "))
    result = g_strdup_printf ("[error] %.*s", (int) content_len, content);
  else
    result = g_strndup (content, content_len);

  if (!is_error &&
      (strstr (result, "[error]") != NULL ||
       strstr (result, "/ERROR]") != NULL ||
       strstr (result, "[STDERR]") != NULL))
    is_error = TRUE;

  if (out_is_error != NULL)
    *out_is_error = is_error;

  return result;
}
