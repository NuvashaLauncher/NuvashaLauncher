/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Minecraft Services HTTP policy shared by profile, skin and cape requests. */
#include "minecraft-services.h"
#include "auth-microsoft.h"
#include "download/http-client.h"
#include "accounts-private.h"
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
    session = nuvashalauncher_http_session_new (0, 0, 0);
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

  url = g_strconcat (NUVASHALAUNCHER_MINECRAFT_SERVICES_URL, path, NULL);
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
  gint64 ms;

  g_return_val_if_fail (message == NULL || SOUP_IS_MESSAGE (message), 1);

  ms = nuvashalauncher_http_parse_retry_after_ms (message);
  if (ms >= 0)
    {
      guint64 seconds = (guint64) (ms / 1000);
      return ms > 0 && seconds == 0 ? 1u : (guint) MIN (seconds, 300u);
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
  char *retry_url;
  guint attempt;
} MinecraftSend;

static void
minecraft_send_free (MinecraftSend *send)
{
  g_clear_object (&send->stream);
  g_clear_pointer (&send->buf, g_byte_array_unref);
  g_clear_object (&send->message);
  g_clear_object (&send->session);
  g_free (send->retry_url);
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
minecraft_send_fail (MinecraftSend *send, GError *error)
{
  if (error == NULL)
    error = g_error_new_literal (NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR,
                                 NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR_NETWORK,
                                 "Minecraft Services request failed");
  nuvashalauncher_task_scope_return_error (send->scope, error);
  nuvashalauncher_task_scope_unref (send->scope);
  minecraft_send_free (send);
}

static void
minecraft_response_too_large (MinecraftSend *send)
{
  minecraft_send_fail (send, g_error_new_literal (
    NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR,
    NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR_NETWORK,
    "Minecraft Services response exceeded 4 MiB limit"));
}

static void minecraft_send_read_chunk (GObject *source, GAsyncResult *result, gpointer user_data);

static void
minecraft_read_next_chunk (MinecraftSend *send)
{
  g_input_stream_read_bytes_async (
    send->stream,
    MIN (65536u, (gsize) (MINECRAFT_SERVICES_MAX_RESPONSE_BYTES + 1) - send->buf->len),
    G_PRIORITY_DEFAULT,
    nuvashalauncher_task_scope_get_cancellable (send->scope),
    minecraft_send_read_chunk, send);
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
      minecraft_send_fail (send, g_steal_pointer (&error));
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
      minecraft_response_too_large (send);
      return;
    }

  g_byte_array_append (send->buf, g_bytes_get_data (chunk, NULL), (guint) n);
  minecraft_read_next_chunk (send);
}

static void minecraft_send_start (MinecraftSend *send);

static gboolean
retry_texture (gpointer data)
{
  MinecraftSend *send = data;
  g_clear_object (&send->message);
  send->message = soup_message_new ("GET", send->retry_url);
  minecraft_send_start (send);
  return G_SOURCE_REMOVE;
}

static void
minecraft_send_stream_ready (GObject *source, GAsyncResult *result, gpointer user_data)
{
  MinecraftSend *send = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GInputStream) stream = soup_session_send_finish (
    SOUP_SESSION (source), result, &error);

  /* Retry preview GETs only. Never replay account changes or avatar requests. */
  guint status = soup_message_get_status (send->message);
  if (send->retry_url && send->attempt < 2 &&
      (status == 429 || status >= 500 || (status == 0 && !stream)) &&
      !g_cancellable_is_cancelled (nuvashalauncher_task_scope_get_cancellable (send->scope)))
    {
      guint delay = nuvashalauncher_minecraft_services_retry_delay (send->message, send->attempt++);
      g_timeout_add_seconds (MIN (delay, 10u), retry_texture, send);
      return;
    }

  if (stream == NULL)
    {
      minecraft_send_fail (send, g_steal_pointer (&error));
      return;
    }

  goffset content_length = soup_message_headers_get_content_length (
    soup_message_get_response_headers (send->message));
  if (content_length > MINECRAFT_SERVICES_MAX_RESPONSE_BYTES)
    {
      minecraft_response_too_large (send);
      return;
    }

  send->stream = g_steal_pointer (&stream);
  send->buf = g_byte_array_new ();
  minecraft_read_next_chunk (send);
}

static void
minecraft_send_start (MinecraftSend *send)
{
  soup_session_send_async (send->session, send->message,
                           G_PRIORITY_DEFAULT,
                           nuvashalauncher_task_scope_get_cancellable (send->scope),
                           minecraft_send_stream_ready, send);
}

static NuvashaLauncherTaskScope *
send_request (SoupMessage *message, const char *retry_url, GCancellable *cancellable,
              GAsyncReadyCallback callback, gpointer user_data)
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
  send->retry_url = g_strdup (retry_url);
  minecraft_send_start (send);
  return g_steal_pointer (&scope);
}

GBytes *
nuvashalauncher_minecraft_services_send_finish (GAsyncResult *result,
                                                GError      **error)
{
  g_return_val_if_fail (
    nuvashalauncher_task_result_is_valid (
      result, "nuvashalauncher_minecraft_services_send_async"),
    NULL);

  return g_task_propagate_pointer (G_TASK (result), error);
}

NuvashaLauncherTaskScope *
nuvashalauncher_minecraft_services_send_async (SoupMessage *message,
                                       GCancellable *cancellable,
                                       GAsyncReadyCallback callback,
                                       gpointer user_data)
{
  return send_request (message, NULL, cancellable, callback, user_data);
}

gboolean
nuvashalauncher_minecraft_services_load_texture (const char *url, gboolean retry,
                                                GCancellable *cancellable,
                                                GAsyncReadyCallback callback, gpointer user_data)
{
  g_autoptr (SoupMessage) message = soup_message_new ("GET", url);
  if (!message)
    return FALSE;
  nuvashalauncher_task_scope_unref_when_done (
    send_request (message, retry ? url : NULL, cancellable, callback, user_data));
  return TRUE;
}
