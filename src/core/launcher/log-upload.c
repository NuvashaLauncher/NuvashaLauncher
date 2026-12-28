/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "log-upload.h"
#include "download/http-client.h"
#include "util/i18n.h"
#include "util/json.h"

#include <string.h>

#define LOG_UPLOAD_MAX_CONNECTIONS 2
#define LOG_UPLOAD_MAX_BYTES (5 * 1024 * 1024)
#define DPASTE_MAX_BYTES (900 * 1024)

static gboolean
plain_text_service (const char *service)
{
  return g_strcmp0 (service, "0x0st") == 0 || g_strcmp0 (service, "dpaste") == 0;
}

static char *
paste_response_url (const char *service, GBytes *body, GError **error)
{
  gsize len = 0;
  const char *data = g_bytes_get_data (body, &len);
  if (plain_text_service (service))
    {
      g_autofree char *raw = g_strndup (data != NULL ? data : "", len);
      g_strstrip (raw);
      if (g_str_has_prefix (raw, "http://") || g_str_has_prefix (raw, "https://"))
        return g_steal_pointer (&raw);
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                           *raw ? raw : _("The paste service rejected the log upload."));
      return NULL;
    }

  g_autoptr (JsonNode) root = nuvashalauncher_json_parse_root (data, (gssize) len, error);
  if (!root && error && *error)
    return NULL;
  JsonObject *obj = nuvashalauncher_json_object_of (root);
  const char *url = nuvashalauncher_json_nonempty_string (obj, "url");
  if (url && nuvashalauncher_json_object_get_boolean (obj, "success", FALSE))
    return g_strdup (url);

  const char *message = nuvashalauncher_json_nonempty_string (obj, "error");
  g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                       message ? message : _("mclo.gs rejected the log upload."));
  return NULL;
}

static void
upload_done (GObject *source, GAsyncResult *result, gpointer user_data)
{
  g_autoptr (NuvashaLauncherTaskScope) scope = user_data;
  const char *service = g_task_get_task_data (nuvashalauncher_task_scope_task (scope));
  g_autoptr (GError) error = NULL;
  SoupMessage *soup_msg = soup_session_get_async_result_message (SOUP_SESSION (source), result);
  guint status = soup_msg != NULL ? soup_message_get_status (soup_msg) : 0;
  g_autoptr (GBytes) body =
    soup_session_send_and_read_finish (SOUP_SESSION (source), result, &error);

  if (body && status >= 400)
    g_set_error (&error, G_IO_ERROR, G_IO_ERROR_FAILED, "HTTP %u: %s", status,
                 soup_status_get_phrase (status) ? soup_status_get_phrase (status) : "Error");

  char *url = error ? NULL : paste_response_url (service, body, &error);
  if (url)
    nuvashalauncher_task_scope_return_pointer (scope, url, g_free);
  else
    nuvashalauncher_task_scope_return_error (scope, g_steal_pointer (&error));
}

static char *
upload_content (const char *service, const char *raw_content)
{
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
  if (plain_text_service (service))
    {
      const char *home = g_get_home_dir ();
      if (home != NULL && home[0] != '\0')
        {
          g_auto (GStrv) parts = g_strsplit (slice, home, -1);
          return g_strjoinv ("~", parts);
        }
    }
  return g_strdup (slice);
}

NuvashaLauncherTaskScope *
nuvashalauncher_log_upload_async (const char *service, const char *raw_content,
                                 GAsyncReadyCallback callback, gpointer user_data)
{
  g_autofree char *content = upload_content (service, raw_content);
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
  else
    {
      gboolean dpaste = g_strcmp0 (service, "dpaste") == 0;
      g_autofree char *form = dpaste
        ? soup_form_encode ("content", content, "format", "url", "lexer", "text", NULL)
        : soup_form_encode ("content", content, NULL);
      gsize form_len = strlen (form);
      g_autoptr (GBytes) payload = g_bytes_new_take (g_steal_pointer (&form), form_len);
      message = soup_message_new ("POST", dpaste ? "https://dpaste.org/api/" : "https://api.mclo.gs/1/log");
      soup_message_set_request_body_from_bytes (message, "application/x-www-form-urlencoded", payload);
    }

  NuvashaLauncherTaskScope *scope = nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
  g_task_set_task_data (nuvashalauncher_task_scope_task (scope), g_strdup (service), g_free);
  soup_session_send_and_read_async (session, message, G_PRIORITY_DEFAULT,
                                    nuvashalauncher_task_scope_get_cancellable (scope),
                                    upload_done, nuvashalauncher_task_scope_ref (scope));
  return scope;
}

char *
nuvashalauncher_log_upload_finish (GAsyncResult *result, GError **error)
{
  g_return_val_if_fail (nuvashalauncher_task_result_is_valid (
    result, "nuvashalauncher_log_upload_async"), NULL);
  return g_task_propagate_pointer (G_TASK (result), error);
}
