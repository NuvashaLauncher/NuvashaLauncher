#define _GNU_SOURCE

/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "launcher-private.h"
#include "content/content-files.h"
#include "util/i18n.h"

#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include <time.h>

static gboolean
player_char (char c)
{
  return g_ascii_isalnum (c) || c == '_';
}

/* Minecraft uses § followed by a color or style code, including repeated
 * pairs for hex colors. Leave literal section signs alone. */
static void
strip_chat_styles (GString *line)
{
  char *dest = line->str;
  for (const char *src = line->str; *src; )
    {
      if (src[0] == '\xc2' && src[1] == '\xa7' && src[2] &&
          strchr ("0123456789abcdefklmnorx", g_ascii_tolower (src[2])))
        src += 3;
      else
        *dest++ = *src++;
    }
  g_string_truncate (line, dest - line->str);
}

static char *
mask_player_name (const char *body, const char *player)
{
  if (!player || !*player)
    return NULL;
  const char *match = strstr (body, player);
  if (!match)
    return NULL;
  /* Match a whole name, not a substring of a mod or launcher identifier. */
  gsize length = strlen (player);
  GString *masked = g_string_new (NULL);
  const char *cursor = body;
  while (match)
    {
      if ((match == body || !player_char (match[-1])) && !player_char (match[length]))
        {
          g_string_append_len (masked, cursor, match - cursor);
          g_string_append (masked, "<player>");
          cursor = match + length;
        }
      match = strstr (match + length, player);
    }
  g_string_append (masked, cursor);
  return g_string_free (masked, FALSE);
}

/* Sanitize before retaining or emitting the line, including CLI output
 * and selections copied from the GTK text view. */
static char *
censor_private_text (NuvashaLauncher *self, const char *text)
{
  if (!text || !*text)
    return NULL;

  g_autoptr (GString) result = NULL;
  if (strstr (text, "§"))
    {
      result = g_string_new (text);
      strip_chat_styles (result);
    }

  const char *home = g_get_home_dir ();
  const char *data = g_get_user_data_dir ();
  const struct {
    const char *value;
    const char *replacement;
  } substitutions[] = {
    { self->log_session, "***" }, { self->log_access_token, "***" },
    { self->log_uuid, "***" }, { self->log_dashed_uuid, "***" },
    { data, "<data>" }, { home, "~" }
  };
  for (guint i = 0; i < G_N_ELEMENTS (substitutions); i++)
    {
      const char *value = substitutions[i].value;
      if (!value || !*value || g_str_equal (value, "/") ||
          !strstr (result ? result->str : text, value))
        continue;
      if (!result)
        result = g_string_new (text);
      g_string_replace (result, value, substitutions[i].replacement, 0);
    }

  char *masked = mask_player_name (result ? result->str : text, self->log_player);
  if (masked)
    return masked;
  return result ? g_string_free (g_steal_pointer (&result), FALSE) : NULL;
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
log_section (NuvashaLauncher *self, const char *title)
{
  log_line_raw (self, TAG_STATE, "");
  log_line (self, TAG_STATE, "%s:", title);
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

const char *
nuvashalauncher_launcher_get_last_log_line (NuvashaLauncher *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_LAUNCHER (self), NULL);
  return g_queue_peek_tail (self->lines);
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

static gsize
trim_log_end (const char *text, gsize len)
{
  while (len > 0 && strchr (" \t\r", text[len - 1]))
    len--;
  return len;
}

static char *
log_content (const char *body, gboolean *had_xml, gboolean *is_error)
{
  static const char *const closing_tags[] = {
    "</log4j:Event>", "</log4j:Message>", "</log4j:Throwable>", NULL
  };
  static const struct {
    const char *open;
    const char *close;
    gboolean throwable;
  } tags[] = {
    { "<log4j:Message><![CDATA[", "]]></log4j:Message>", FALSE },
    { "<log4j:Throwable><![CDATA[", "]]></log4j:Throwable>", TRUE },
  };

  const char *trimmed = body + strspn (body, " \t");
  if (g_str_has_prefix (trimmed, "<log4j:Event ") || g_strv_contains (closing_tags, trimmed))
    return NULL;

  /* CDATA can span several log lines. Match each end independently. */
  for (guint i = 0; i < G_N_ELEMENTS (tags); i++)
    if (g_str_has_prefix (trimmed, tags[i].open))
      {
        body = trimmed + strlen (tags[i].open);
        *had_xml = TRUE;
        *is_error = tags[i].throwable;
        break;
      }

  gsize len = strlen (body);
  gsize end = trim_log_end (body, len);
  for (guint i = 0; i < G_N_ELEMENTS (tags); i++)
    {
      gsize size = strlen (tags[i].close);
      if (end >= size && memcmp (body + end - size, tags[i].close, size) == 0)
        {
          len = end - size;
          *had_xml = TRUE;
          *is_error |= tags[i].throwable;
          break;
        }
    }
  if (*had_xml && trim_log_end (body, len) == 0)
    return NULL;
  return g_strndup (body, len);
}

static NuvashaLauncherLogLevel
message_level (const char *text, gboolean launcher)
{
  static const struct {
    const char *name;
    NuvashaLauncherLogLevel level;
  } levels[] = {
    { "TRACE", NUVASHA_LOG_TRACE }, { "DEBUG", NUVASHA_LOG_DEBUG },
    { "INFO", NUVASHA_LOG_INFO }, { "MESSAGE", NUVASHA_LOG_MESSAGE },
    { "WARN", NUVASHA_LOG_WARNING }, { "WARNING", NUVASHA_LOG_WARNING },
    { "STDERR", NUVASHA_LOG_ERROR }, { "ERROR", NUVASHA_LOG_ERROR }, { "CRITICAL", NUVASHA_LOG_ERROR },
    { "FATAL", NUVASHA_LOG_FATAL }
  };

  /* Match [WARN], [main/WARN] and Forge's [main/WARN] [logger] prefixes.
   * A level mentioned in the message itself must not override its prefix. */
  const char *p = text + strspn (text, " \t");
  while (*p == '[')
    {
      const char *end = strchr (++p, ']');
      if (!end)
        break;
      const char *slash = g_strrstr_len (p, end - p, "/");
      const char *name = slash ? slash + 1 : p;
      for (guint i = 0; i < G_N_ELEMENTS (levels); i++)
        if ((gsize) (end - name) == strlen (levels[i].name) &&
            g_ascii_strncasecmp (name, levels[i].name, end - name) == 0)
          return levels[i].level;
      p = end + 1;
      p += strspn (p, " \t");
    }
  if (launcher)
    return NUVASHA_LOG_LAUNCHER;
  if (g_str_has_prefix (p, "WARNING:") || g_str_has_prefix (p, "Warning:") ||
      strstr (p, " warning:"))
    return NUVASHA_LOG_WARNING;
  if (g_str_has_prefix (p, "Error:") || g_str_has_prefix (p, "Failed to ") ||
      g_str_has_prefix (p, "Exception in thread ") || g_str_has_prefix (p, "Caused by:"))
    return NUVASHA_LOG_ERROR;
  return NUVASHA_LOG_PLAIN;
}

/* Indent chat continuations so they cannot appear to be launcher events. */
static char *
expand_chat (char *message)
{
  const char *chat = strstr (message, "[CHAT] ");
  if (chat == NULL || !strstr (chat, "\\n"))
    return message;

  GString *display = g_string_new_len (message, chat - message);
  for (const char *p = chat; *p; p++)
    {
      if (*p == '\\' && p[1] == 'n')
        {
          g_string_append (display, "\n    ");
          p++;
        }
      else
        {
          if (*p == '\\' && p[1] == '\\')
            g_string_append_c (display, *p++);
          g_string_append_c (display, *p);
        }
    }
  g_free (message);
  return g_string_free (display, FALSE);
}

static gboolean
has_log_timestamp (const char *line)
{
  return (strnlen (line, 9) == 9 && line[2] == ':' && line[5] == ':' && line[8] == ' ');
}

char *
nuvashalauncher_launcher_format_log_entry (const char *line, NuvashaLauncherLogLevel *level)
{
  *level = NUVASHA_LOG_PLAIN;
  if (line == NULL)
    return NULL;

  const char *body = line;
  const char *stream = NULL;
  gboolean launcher = FALSE;
  if (has_log_timestamp (line))
    {
      body += 9;
      if (g_str_has_prefix (body, "[state] "))
        {
          launcher = TRUE;
          body += strlen ("[state] ");
        }
      else if (g_str_has_prefix (body, "[stdout] "))
        {
          stream = "STDOUT";
          body += strlen ("[stdout] ");
        }
      else if (g_str_has_prefix (body, "[stderr] "))
        {
          stream = "STDERR";
          body += strlen ("[stderr] ");
        }
    }

  gboolean had_xml = FALSE, is_error = FALSE;
  g_autofree char *result = log_content (body, &had_xml, &is_error);
  if (result == NULL)
    return NULL;
  *level = is_error ? NUVASHA_LOG_ERROR : message_level (result, launcher);
  if (!launcher)
    result = expand_chat (result);

  /* Preserve stack indentation and existing prefixes on direct game output. */
  if (stream && !had_xml && *result && result[0] != '[' &&
      !g_ascii_isspace (result[0]) && !g_str_has_prefix (result, "- "))
    {
      const char *label = *level == NUVASHA_LOG_ERROR ? "ERROR" :
                          *level == NUVASHA_LOG_WARNING ? "WARN" : stream;
      return g_strdup_printf ("[%.8s] [%s] %s", line, label, result);
    }
  return g_steal_pointer (&result);
}

void
log_loader_fetch (NuvashaLauncher *self, const char *loader, const char *release, const char *version)
{
  log_line (self, TAG_STATE, "  Fetching %s %s for Minecraft %s",
            loader, release, version ? version : "");
}

void
log_launch_mods (NuvashaLauncher *self, GPtrArray *mods)
{
  if (mods->len > 0)
    {
      g_autofree char *title = g_strdup_printf ("Mods (%u)", mods->len);
      log_section (self, title);
      for (guint i = 0; i < mods->len; i++)
        {
          g_autofree char *file = g_filename_display_name (g_ptr_array_index (mods, i));
          gboolean disabled = g_str_has_suffix (file, NUVASHALAUNCHER_CONTENT_DISABLED_SUFFIX);
          if (disabled)
            file[strlen (file) - strlen (NUVASHALAUNCHER_CONTENT_DISABLED_SUFFIX)] = 0;
          g_strdelimit (file, "\r\n", ' ');
          log_line (self, TAG_STATE, "  [%s] %s%s", disabled ? "✘" : "✔",
                    file, disabled ? " (disabled)" : "");
        }
    }
}

void
log_java_runtime (NuvashaLauncher *self, const char *description, int major,
                  const char *executable, const char *natives,
                  guint width, guint height, gboolean fullscreen)
{
  log_section (self, "Java runtime");
  if (description)
    log_line (self, TAG_STATE, "  %s", description);
  else
    log_line (self, TAG_STATE, "  Java %d", major);
  log_line (self, TAG_STATE, "  Path: %s", executable);
  if (natives)
    log_line (self, TAG_STATE, "  Natives path: %s", natives);
  if (fullscreen)
    log_line (self, TAG_STATE, "  Window: fullscreen");
  else if (width && height)
    log_line (self, TAG_STATE, "  Window: %u × %u", width, height);
  else
    log_line (self, TAG_STATE, "  Window: game default");
}

void
log_process_id (NuvashaLauncher *self, const char *ident)
{
  log_line_raw (self, TAG_STATE, "");
  log_line (self, TAG_STATE, "Minecraft process ID: %s", ident);
  log_line_raw (self, TAG_STATE, "");
}
