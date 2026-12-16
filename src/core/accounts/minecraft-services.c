/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Minecraft Services HTTP policy shared by profile, skin and cape requests. */
#include "minecraft-services.h"
#include "accounts-private.h"
#include "download/http-client.h"
#include "util/i18n.h"

#include <errno.h>
#include <stdlib.h>

#define MINECRAFT_SERVICES_MAX_ERROR_DETAIL 512

GQuark
nuvashalauncher_minecraft_services_error_quark (void)
{
  return g_quark_from_static_string ("nuvashalauncher-minecraft-services-error");
}

SoupSession *
nuvashalauncher_minecraft_services_session (void)
{
  static SoupSession *session;

  if (session == NULL)
    session = nuvashalauncher_http_session_new (30, 0, 0);
  return g_object_ref (session);
}

SoupMessage *
nuvashalauncher_minecraft_services_message (const char *method,
                                     const char *path,
                                     const char *access_token)
{
  SoupMessage *message;
  g_autofree char *authorization = NULL;
  g_autofree char *url = NULL;

  g_return_val_if_fail (method != NULL, NULL);
  g_return_val_if_fail (path != NULL, NULL);

  url = g_strconcat ("https://api.minecraftservices.com", path, NULL);
  message = soup_message_new (method, url);
  if (message == NULL)
    return NULL;

  soup_message_add_flags (message, SOUP_MESSAGE_NO_REDIRECT);
  soup_message_headers_replace (soup_message_get_request_headers (message),
                                "Accept", "application/json");
  if (access_token != NULL && *access_token != '\0')
    {
      authorization = g_strconcat ("Bearer ", access_token, NULL);
      soup_message_headers_replace (soup_message_get_request_headers (message),
                                    "Authorization", authorization);
      nuvashalauncher_secure_clear_string (&authorization);
    }
  return message;
}

guint
nuvashalauncher_minecraft_services_retry_delay (SoupMessage *message, guint attempt)
{
  const char *retry_after;
  char *end = NULL;
  guint64 seconds;

  g_return_val_if_fail (message == NULL || SOUP_IS_MESSAGE (message), 1);

  retry_after = message != NULL
    ? soup_message_headers_get_one (soup_message_get_response_headers (message),
                                    "Retry-After") : NULL;
  if (retry_after != NULL && *retry_after != '\0')
    {
      errno = 0;
      seconds = g_ascii_strtoull (retry_after, &end, 10);
      if (errno == 0 && end != retry_after && *end == '\0')
        return (guint) MIN (seconds, 300);

      g_autoptr (GDateTime) retry_date = soup_date_time_new_from_http_string (retry_after);
      if (retry_date != NULL)
        {
          g_autoptr (GDateTime) now = g_date_time_new_now_utc ();
          GTimeSpan diff = g_date_time_difference (retry_date, now);
          if (diff > 0)
            return (guint) MIN ((guint64) (diff / G_USEC_PER_SEC), 300);
          return 1;
        }
    }

  return (guint) MIN (1u << MIN (attempt, 7), 120u);
}

GError *
nuvashalauncher_minecraft_services_response_error (SoupMessage *message, GBytes *body)
{
  guint status = message != NULL ? soup_message_get_status (message) : 0;
  gsize length = 0;
  const char *data = body != NULL ? g_bytes_get_data (body, &length) : NULL;
  gsize capped_length = MIN (length, (gsize) MINECRAFT_SERVICES_MAX_ERROR_DETAIL);
  g_autofree char *detail = data != NULL ? g_strndup (data, capped_length) : NULL;

  /* Edge proxies often return an HTML block page. Do not put that markup in
   * a localized GTK error dialog; retain only API-style text responses. */
  if (detail != NULL && g_str_has_prefix (g_strstrip (detail), "<"))
    g_clear_pointer (&detail, g_free);

  if (status == 429)
    return g_error_new (NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR,
                        NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR_RATE_LIMITED,
                        "rate limited");
  if (!SOUP_STATUS_IS_SUCCESSFUL (status))
    return g_error_new (NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR,
                        NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR_HTTP,
                        _("Minecraft Services rejected the request (HTTP %u)%s%s"),
                        status, detail != NULL && *detail != '\0' ? ": " : "",
                        detail != NULL ? detail : "");
  return NULL;
}

GBytes *
nuvashalauncher_minecraft_services_skin_multipart (GBytes *skin,
                                           const char *variant,
                                           char **content_type)
{
  if (variant == NULL || *variant == '\0')
    variant = "CLASSIC";
  g_return_val_if_fail (skin != NULL, NULL);
  g_return_val_if_fail (content_type != NULL, NULL);

  g_autoptr (SoupMultipart) multipart = soup_multipart_new ("multipart/form-data");
  soup_multipart_append_form_file (multipart, "file", "skin.png", "image/png", skin);
  soup_multipart_append_form_string (multipart, "variant", variant);

  g_autoptr (SoupMessageHeaders) headers = soup_message_headers_new (SOUP_MESSAGE_HEADERS_MULTIPART);
  GBytes *body = NULL;
  soup_multipart_to_message (multipart, headers, &body);

  const char *ct = soup_message_headers_get_one (headers, "Content-Type");
  *content_type = g_strdup (ct != NULL ? ct : "multipart/form-data");
  return body;
}

#define MINECRAFT_SERVICES_MAX_RESPONSE_BYTES (4 * 1024 * 1024)

typedef struct {
  SoupSession *session;
  SoupMessage *message;
  NuvashaLauncherTaskScope *scope;
  GInputStream *stream;
  GByteArray *buf;
} MinecraftSend;

static void
minecraft_send_free (MinecraftSend *send)
{
  g_clear_object (&send->stream);
  g_clear_pointer (&send->buf, g_byte_array_unref);
  g_clear_object (&send->message);
  g_clear_object (&send->session);
  g_free (send);
}

static void
minecraft_send_complete_bytes (MinecraftSend *send, GBytes *bytes_in)
{
  g_autoptr (GBytes) bytes = bytes_in;
  g_autoptr (GError) response_error =
    nuvashalauncher_minecraft_services_response_error (send->message, bytes);

  if (response_error != NULL)
    nuvashalauncher_task_scope_return_error (send->scope,
                                     g_steal_pointer (&response_error));
  else
    nuvashalauncher_task_scope_return_pointer (send->scope,
                                       g_steal_pointer (&bytes),
                                       (GDestroyNotify) g_bytes_unref);
  nuvashalauncher_task_scope_unref (send->scope);
  minecraft_send_free (send);
}

static void
minecraft_send_read_chunk (GObject *source, GAsyncResult *result, gpointer user_data)
{
  MinecraftSend *send = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GBytes) chunk = g_input_stream_read_bytes_finish (
    G_INPUT_STREAM (source), result, &error);

  if (chunk == NULL)
    {
      if (error == NULL)
        error = g_error_new_literal (NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR,
                                     NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR_NETWORK,
                                     "Minecraft Services request failed");
      nuvashalauncher_task_scope_return_error (send->scope, g_steal_pointer (&error));
      nuvashalauncher_task_scope_unref (send->scope);
      minecraft_send_free (send);
      return;
    }

  gsize n = g_bytes_get_size (chunk);
  if (n == 0)
    {
      minecraft_send_complete_bytes (
        send, g_byte_array_free_to_bytes (g_steal_pointer (&send->buf)));
      return;
    }

  if ((gsize) send->buf->len + n > MINECRAFT_SERVICES_MAX_RESPONSE_BYTES)
    {
      nuvashalauncher_task_scope_return_error (
        send->scope,
        g_error_new_literal (NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR,
                             NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR_NETWORK,
                             "Minecraft Services response exceeded 4 MiB limit"));
      nuvashalauncher_task_scope_unref (send->scope);
      minecraft_send_free (send);
      return;
    }

  g_byte_array_append (send->buf, g_bytes_get_data (chunk, NULL), (guint) n);
  g_input_stream_read_bytes_async (
    send->stream,
    MIN (65536u, (gsize) (MINECRAFT_SERVICES_MAX_RESPONSE_BYTES + 1) - send->buf->len),
    G_PRIORITY_DEFAULT,
    nuvashalauncher_task_scope_get_cancellable (send->scope),
    minecraft_send_read_chunk, send);
}

static void
minecraft_send_stream_ready (GObject *source, GAsyncResult *result, gpointer user_data)
{
  MinecraftSend *send = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GInputStream) stream = soup_session_send_finish (
    SOUP_SESSION (source), result, &error);

  if (stream == NULL)
    {
      if (error == NULL)
        error = g_error_new_literal (NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR,
                                     NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR_NETWORK,
                                     "Minecraft Services request failed");
      nuvashalauncher_task_scope_return_error (send->scope, g_steal_pointer (&error));
      nuvashalauncher_task_scope_unref (send->scope);
      minecraft_send_free (send);
      return;
    }

  goffset content_length = soup_message_headers_get_content_length (
    soup_message_get_response_headers (send->message));
  if (content_length > MINECRAFT_SERVICES_MAX_RESPONSE_BYTES)
    {
      nuvashalauncher_task_scope_return_error (
        send->scope,
        g_error_new_literal (NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR,
                             NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR_NETWORK,
                             "Minecraft Services response exceeded 4 MiB limit"));
      nuvashalauncher_task_scope_unref (send->scope);
      minecraft_send_free (send);
      return;
    }

  send->stream = g_steal_pointer (&stream);
  send->buf = g_byte_array_new ();
  g_input_stream_read_bytes_async (
    send->stream,
    MIN (65536u, (gsize) (MINECRAFT_SERVICES_MAX_RESPONSE_BYTES + 1) - send->buf->len),
    G_PRIORITY_DEFAULT,
    nuvashalauncher_task_scope_get_cancellable (send->scope),
    minecraft_send_read_chunk, send);
}

NuvashaLauncherTaskScope *
nuvashalauncher_minecraft_services_send_async (SoupMessage *message,
                                       GCancellable *cancellable,
                                       GAsyncReadyCallback callback,
                                       gpointer user_data)
{
  MinecraftSend *send;
  g_autoptr (NuvashaLauncherTaskScope) scope = NULL;

  g_return_val_if_fail (SOUP_IS_MESSAGE (message), NULL);
  scope = nuvashalauncher_task_scope_new (NULL, cancellable, callback, user_data);
  nuvashalauncher_task_scope_set_source_tag (scope, "nuvashalauncher_minecraft_services_send_async");
  send = g_new0 (MinecraftSend, 1);
  send->message = g_object_ref (message);
  send->session = nuvashalauncher_minecraft_services_session ();
  send->scope = nuvashalauncher_task_scope_ref (scope);
  soup_session_send_async (send->session, send->message,
                           G_PRIORITY_DEFAULT,
                           nuvashalauncher_task_scope_get_cancellable (scope),
                           minecraft_send_stream_ready, send);
  return g_steal_pointer (&scope);
}
