/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#define _DEFAULT_SOURCE

#include "auth-microsoft-private.h"
#include "download/http-client.h"
#include "accounts-private.h"
#include "util/i18n.h"

#include <libsoup/soup.h>
#include <string.h>

#define MAX_AUTH_RESPONSE_SIZE (4ULL * 1024ULL * 1024ULL)

static void sent (SoupSession *session, GAsyncResult *result, gpointer user_data);
static void auth_read_ready (GObject *source, GAsyncResult *result, gpointer user_data);
static void dispatch_step (AuthRequest *self);
static void device_code_answered (AuthRequest *self);
static void ask_for_token (AuthRequest *self);
static void token_answered (AuthRequest *self);

GQuark
nuvashalauncher_auth_error_quark (void)
{
  return g_quark_from_static_string ("nuvashalauncher-auth-error");
}

static const char *
active_client_id (const AuthRequest *self)
{
  if (self != NULL && self->client_id != NULL)
    return self->client_id;

  return NUVASHALAUNCHER_MICROSOFT_CLIENT_ID;
}

/* Whether an Azure application is configured for sign-in. */
static gboolean
client_id_is_set (const AuthRequest *self)
{
  return active_client_id (self)[0] != '\0';
}

/* Error returned when sign-in is unavailable in this build. */
static GError *
no_client_id_error (void)
{
  return g_error_new (
      NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_NO_CLIENT_ID,
      "signing in is not set up in this build: NUVASHALAUNCHER_MICROSOFT_CLIENT_ID in "
      "src/core/accounts/auth-microsoft.h is empty, and it has to hold the application "
      "(client) ID of an Azure application registered for the device code "
      "flow of a public client");
}

/* Authentication request setup & lifecycle. */

static SoupSession *
auth_session (void)
{
  /* One session for the life of the process, like the download module's,
     which is why every function of this one has to be called from the
     main context it was first called from. */
  static SoupSession *session = NULL;

  if (session == NULL)
    session = nuvashalauncher_http_session_new (
      NUVASHALAUNCHER_AUTH_TIMEOUT_SECONDS, 0, 0);

  return session;
}

static void
auth_request_free (gpointer data)
{
  AuthRequest *self = data;

  /* The scope owns the task this request is the data of, so reaching here
     is the scope going away: it has already released the sources the poll
     was waiting on. */

  g_clear_object (&self->task);
  g_clear_object (&self->session);
  g_clear_object (&self->message);
  g_clear_object (&self->response_stream);
  if (self->response_bytes != NULL)
    {
      if (self->response_bytes->data != NULL && self->response_bytes->len > 0)
        explicit_bzero (self->response_bytes->data, self->response_bytes->len);
      g_clear_pointer (&self->response_bytes, g_byte_array_unref);
    }
  nuvashalauncher_secure_clear_string (&self->body);
  nuvashalauncher_secure_clear_string (&self->device_code);
  nuvashalauncher_secure_clear_string (&self->refresh_token);
  nuvashalauncher_secure_clear_string (&self->microsoft_refresh_token);
  nuvashalauncher_secure_clear_string (&self->xbl_token);
  nuvashalauncher_secure_clear_string (&self->xbl_user_hash);
  nuvashalauncher_secure_clear_string (&self->xsts_token);
  nuvashalauncher_secure_clear_string (&self->mc_access_token);
  g_free (self->client_id);
  g_free (self);
}

/* A sign-in is the task: the request lives as long as the task does, and
   the task is what is answered when it is over. */
static AuthRequest *
request_new (NuvashaLauncherTaskScope         *scope,
             const NuvashaLauncherAuthOptions *options)
{
  AuthRequest *self = g_new0 (AuthRequest, 1);

  /* Borrowed: this request is the task's own data and the scope owns that
     task. The caller keeps the operation alive until its callback. */
  self->task = g_object_ref (nuvashalauncher_task_scope_task (scope));
  self->scope = scope;
  self->now = g_get_real_time () / 1000000;
  if (options != NULL)
    {
      self->transport = options->transport;
      self->transport_data = options->transport_data;
      self->client_id = g_strdup (options->client_id);
      if (options->session != NULL)
        self->session = g_object_ref (options->session);
    }
  if (self->transport == NULL && self->session == NULL)
    self->session = g_object_ref (auth_session ());

  /* The cancellation of the task is this module's own: a sign-in that is
     cancelled stops waiting, and nothing is answered twice. */
  g_task_set_check_cancellable (self->task, FALSE);
  g_task_set_task_data (self->task, self, auth_request_free);

  return self;
}

/* The one way out of a sign-in: an error and no account. */
void
auth_request_fail (AuthRequest *self, GError *error)
{
  g_assert (error != NULL);

  if (self->task == NULL)
    {
      g_error_free (error);
      return;
    }

  /* Deferred: a chain can find out that it has nothing to do before the
     call that started it has returned the handle it must release. */
  nuvashalauncher_task_scope_return_error_deferred (self->scope, error);
  g_clear_object (&self->task);
}

/* Complete the sign-in task and return the resulting account or code. */
void
auth_request_succeed (AuthRequest   *self,
         gpointer       result,
         GDestroyNotify free_result)
{
  if (self->task == NULL)
    {
      free_result (result);
      return;
    }

  nuvashalauncher_task_scope_return_pointer_deferred (self->scope, result, free_result);
  g_clear_object (&self->task);
}

/* Answers the task with the cancellation and says whether it did, which
   is how a cancelled sign-in stops instead of failing to reach a
   service that was never asked. */
static gboolean
answer_if_cancelled (AuthRequest *self)
{
  GTask *task = NULL;

  if (self->task == NULL)
    return FALSE;

  if (!g_cancellable_is_cancelled (g_task_get_cancellable (self->task)))
    return FALSE;

  if (!nuvashalauncher_task_scope_return_error_if_cancelled (self->scope))
    nuvashalauncher_task_scope_return_error (
      self->scope,
      g_error_new_literal (G_IO_ERROR, G_IO_ERROR_CANCELLED, "cancelled"));

  task = g_steal_pointer (&self->task);
  g_object_unref (task);

  return TRUE;
}

/* What a service said when it refused something: the sentence it gave,
   and never the whole answer, which on a success is the token. */
GError *
auth_request_refusal (const char               *body,
         gint                      status,
         NuvashaLauncherAuthError  code,
         const char               *what)
{
  g_autoptr (JsonParser) parser = NULL;
  g_autofree char *said = NULL;
  JsonNode *root = NULL;

  if (body != NULL && *body != '\0')
    {
      parser = json_parser_new ();

      if (json_parser_load_from_data (parser, body, -1, NULL))
        {
          root = json_parser_get_root (parser);

          if (root != NULL && JSON_NODE_HOLDS_OBJECT (root))
            {
              JsonObject *object = json_node_get_object (root);
              const char *members[] = { "error_description", "errorMessage",
                                        "Message", NULL };

              for (guint i = 0; members[i] != NULL; i++)
                {
                  JsonNode *node = json_object_get_member (object, members[i]);

                  if (node != NULL && JSON_NODE_HOLDS_VALUE (node) &&
                      json_node_get_value_type (node) == G_TYPE_STRING)
                    {
                      said = g_strdup (json_node_get_string (node));
                      break;
                    }
                }
            }
        }
    }

  return g_error_new (NUVASHALAUNCHER_AUTH_ERROR, code, "%s (HTTP %d)%s%s", what, status,
                      said != NULL && *said != '\0' ? ": " : "",
                      said != NULL ? said : "");
}

/* HTTP transport & response dispatch. */

static void
dispatch_step (AuthRequest *self)
{
  /* The step that asked for this request is the only thing a sign-in
     keeps between two of them. */
  switch (self->step)
    {
    case STEP_DEVICE_CODE:
      device_code_answered (self);
      break;

    case STEP_TOKEN:
      token_answered (self);
      break;

    case STEP_XBL:
      auth_xbox_xbl_answered (self);
      break;

    case STEP_XSTS:
      auth_xbox_xsts_answered (self);
      break;

    case STEP_MINECRAFT:
      auth_xbox_minecraft_answered (self);
      break;

    case STEP_ENTITLEMENTS:
      auth_xbox_entitlements_answered (self);
      break;

    case STEP_PROFILE:
    default:
      auth_xbox_profile_answered (self);
      break;
    }
}

/* Sends one request and hands what came back to the step that asked for
 * it. The answer is kept as it arrived, whatever the status was: a
 * service that refuses something says why in the body of the refusal,
 * and that sentence is what a user is told. */
void
auth_request_send (AuthRequest  *self,
           const char   *url,
           const char   *method,
           const char   *body,
           const char   *content_type,
           const char  **headers,
           AuthStep      step)
{
  SoupMessageHeaders *request_headers = NULL;

  self->step = step;

  if (self->transport != NULL)
    {
      g_autoptr (GError) transport_error = NULL;
      gint status = 0;
      char *response_body = NULL;

      if (!self->transport (url, method, body, headers, &status, &response_body,
                            self->transport_data, &transport_error))
        {
          if (transport_error == NULL)
            transport_error = g_error_new_literal (
                NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_NETWORK,
                "the sign-in service could not be reached");
          auth_request_fail (self, g_steal_pointer (&transport_error));
          return;
        }

      self->status = status;
      nuvashalauncher_secure_clear_string (&self->body);
      self->body = response_body != NULL ? response_body : g_strdup ("");
      dispatch_step (self);
      return;
    }

  g_assert (self->message == NULL);

  self->message = soup_message_new (method, url);
  if (self->message == NULL)
    {
      auth_request_fail (self, g_error_new (NUVASHALAUNCHER_AUTH_ERROR,
                               NUVASHALAUNCHER_AUTH_ERROR_SERVICE,
                               "Invalid request URL \"%s\"", url));
      return;
    }

  soup_message_add_flags (self->message, SOUP_MESSAGE_NO_REDIRECT);

  if (body != NULL)
    {
      g_autoptr (GBytes) request_body = g_bytes_new (body, strlen (body));

      soup_message_set_request_body_from_bytes (
          self->message,
          content_type != NULL ? content_type : "application/json",
          request_body);
    }

  request_headers = soup_message_get_request_headers (self->message);

  for (guint i = 0; headers != NULL && headers[i] != NULL; i += 2)
    soup_message_headers_replace (request_headers, headers[i], headers[i + 1]);

  soup_session_send_async (
       self->session, self->message, G_PRIORITY_DEFAULT,
       g_task_get_cancellable (self->task), (GAsyncReadyCallback) sent, self);
}

static void
sent (SoupSession  *session,
      GAsyncResult *result,
      gpointer      user_data)
{
  /* The request belongs to the task: the last thing this callback does is
     answer the task, and nothing here touches the request after that. */
  AuthRequest *self = user_data;
  g_autoptr (GError) transport_error = NULL;

  self->status = soup_message_get_status (self->message);
  self->response_stream = soup_session_send_finish (session, result,
                                                    &transport_error);

  /* A request that never came back is not a service that said no. */
  if (self->response_stream == NULL)
    {
      if (g_error_matches (transport_error, G_IO_ERROR, G_IO_ERROR_CANCELLED) &&
          answer_if_cancelled (self))
        return;

      auth_request_fail (self,
            g_error_new (NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_NETWORK,
                         "the sign-in service could not be reached: %s",
                         transport_error != NULL ? transport_error->message : "no response stream"));
      return;
    }

  self->response_bytes = g_byte_array_new ();
  if (soup_message_headers_get_content_length (
        soup_message_get_response_headers (self->message)) >
      (goffset) MAX_AUTH_RESPONSE_SIZE)
    {
      auth_request_fail (self, g_error_new_literal (NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_PARSE,
                                       "the sign-in response is too large"));
      return;
    }
  g_input_stream_read_bytes_async (self->response_stream, 64 * 1024,
                                   G_PRIORITY_DEFAULT,
                                   g_task_get_cancellable (self->task),
                                   auth_read_ready, self);
}

static void
auth_read_ready (GObject *source, GAsyncResult *result, gpointer user_data)
{
  AuthRequest *self = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GBytes) chunk =
    g_input_stream_read_bytes_finish (G_INPUT_STREAM (source), result, &error);
  gsize size = 0;

  if (chunk == NULL)
    {
      if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED) &&
          answer_if_cancelled (self))
        return;

      if (error != NULL && error->domain == NUVASHALAUNCHER_AUTH_ERROR)
        auth_request_fail (self, g_steal_pointer (&error));
      else
        auth_request_fail (
          self,
          g_error_new (NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_NETWORK,
                       "could not read sign-in response: %s",
                       error != NULL ? error->message : "I/O error"));
      return;
    }

  size = g_bytes_get_size (chunk);
  if (self->response_bytes->len + size > MAX_AUTH_RESPONSE_SIZE)
    {
      auth_request_fail (self, g_error_new_literal (NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_PARSE,
                                       "the sign-in response is too large"));
      return;
    }

  if (size != 0)
    {
      g_byte_array_append (self->response_bytes, g_bytes_get_data (chunk, NULL),
                           size);
      g_input_stream_read_bytes_async (self->response_stream, 64 * 1024,
                                       G_PRIORITY_DEFAULT,
                                       g_task_get_cancellable (self->task),
                                       auth_read_ready, self);
      return;
    }

  nuvashalauncher_secure_clear_string (&self->body);
  self->body = self->response_bytes->data != NULL
                 ? g_strndup ((const char *) self->response_bytes->data,
                              self->response_bytes->len)
                 : g_strdup ("");
  if (self->response_bytes != NULL)
    {
      if (self->response_bytes->data != NULL && self->response_bytes->len > 0)
        explicit_bzero (self->response_bytes->data, self->response_bytes->len);
      g_clear_pointer (&self->response_bytes, g_byte_array_unref);
    }
  g_clear_object (&self->response_stream);
  g_clear_object (&self->message);

  dispatch_step (self);
}

/* ---------------------------------------------------------- *
 * Step 1: Device code grant
 * ---------------------------------------------------------- */

static void
device_code_answered (AuthRequest *self)
{
  g_autoptr (NuvashaLauncherDeviceCode) code = NULL;
  g_autoptr (GError) error = NULL;

  if (!SOUP_STATUS_IS_SUCCESSFUL (self->status))
    {
      auth_request_fail (self,
            auth_request_refusal (self->body, self->status, NUVASHALAUNCHER_AUTH_ERROR_DEVICE_CODE,
                     _("Microsoft would not give a code to sign in with")));
      return;
    }

  code = nuvashalauncher_auth_device_code_from_json (self->body, -1, &error);

  if (code == NULL)
    auth_request_fail (self, g_steal_pointer (&error));
  else
    auth_request_succeed (self, g_steal_pointer (&code),
             (GDestroyNotify) nuvashalauncher_device_code_free);
}

NuvashaLauncherTaskScope *
nuvashalauncher_auth_device_code_async_with_options (const NuvashaLauncherAuthOptions *options,
                                                     GAsyncReadyCallback               callback,
                                                     gpointer                          user_data)
{
  g_autoptr (NuvashaLauncherTaskScope) scope =
    nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
  g_autofree char *form = NULL;
  AuthRequest *self = NULL;

  self = request_new (scope, options);

  if (!client_id_is_set (self))
    {
      auth_request_fail (self, no_client_id_error ());
      return g_steal_pointer (&scope);
    }

  form = soup_form_encode ("client_id", active_client_id (self), "scope",
                           NUVASHALAUNCHER_MICROSOFT_SCOPE, NULL);

  auth_request_send (self, NUVASHALAUNCHER_MICROSOFT_DEVICE_CODE_URL, SOUP_METHOD_POST, form,
             "application/x-www-form-urlencoded", NULL, STEP_DEVICE_CODE);

  return g_steal_pointer (&scope);
}

NuvashaLauncherTaskScope *
nuvashalauncher_auth_device_code_async (GAsyncReadyCallback callback, gpointer user_data)
{
  return nuvashalauncher_auth_device_code_async_with_options (NULL, callback, user_data);
}

NuvashaLauncherDeviceCode *
nuvashalauncher_auth_device_code_finish (GAsyncResult *result, GError **error)
{
  g_return_val_if_fail (nuvashalauncher_task_result_is_valid (result, "nuvashalauncher-task-scope"), NULL);
  g_return_val_if_fail (error == NULL || *error == NULL, NULL);

  return (NuvashaLauncherDeviceCode *) g_task_propagate_pointer (G_TASK (result), error);
}

/* ---------------------------------------------------------- *
 * Step 2: Token polling & refresh
 * ---------------------------------------------------------- */

static char *
token_form (AuthRequest *self)
{
  const char *client_id = active_client_id (self);

  if (self->refresh_token != NULL)
    return soup_form_encode ("client_id", client_id,
                             "grant_type", "refresh_token", "refresh_token",
                             self->refresh_token, "scope",
                             NUVASHALAUNCHER_MICROSOFT_SCOPE, NULL);

  return soup_form_encode ("client_id", client_id, "grant_type",
                           "urn:ietf:params:oauth:grant-type:device_code",
                           "device_code", self->device_code, "scope",
                           NUVASHALAUNCHER_MICROSOFT_SCOPE, NULL);
}

static void
ask_for_token (AuthRequest *self)
{
  char *form = token_form (self);

  auth_request_send (self, NUVASHALAUNCHER_MICROSOFT_TOKEN_URL, SOUP_METHOD_POST, form,
             "application/x-www-form-urlencoded", NULL, STEP_TOKEN);
  nuvashalauncher_secure_clear_string (&form);
}

/* The next poll, once the interval the service asked for has passed. */
static gboolean
poll_again (gpointer user_data)
{
  AuthRequest *self = user_data;
  guint source_id = self->poll_source;

  self->poll_source = 0;
  if (self->poll_cancel_source != 0)
    {
      nuvashalauncher_task_scope_remove_source (self->scope, self->poll_cancel_source);
      self->poll_cancel_source = 0;
    }
  nuvashalauncher_task_scope_forget_source (self->scope, source_id);

  if (self->task == NULL || answer_if_cancelled (self))
    return G_SOURCE_REMOVE;

  ask_for_token (self);

  return G_SOURCE_REMOVE;
}

static gboolean
poll_cancelled (gpointer user_data)
{
  AuthRequest *self = user_data;

  self->poll_cancel_source = 0;
  if (self->poll_source != 0)
    {
      nuvashalauncher_task_scope_remove_source (self->scope, self->poll_source);
      self->poll_source = 0;
    }
  answer_if_cancelled (self);
  return G_SOURCE_REMOVE;
}

static void
token_answered (AuthRequest *self)
{
  g_autoptr (NuvashaLauncherOAuthToken) token = NULL;
  g_autoptr (GError) error = NULL;
  gboolean slow_down = FALSE;

  if (self->status == SOUP_STATUS_OK)
    {
      token = nuvashalauncher_auth_oauth_token_from_json (self->body, -1, g_get_real_time () / 1000000, &error);

      if (token == NULL)
        {
          auth_request_fail (self, g_steal_pointer (&error));
          return;
        }

      /* The refresh token is what the account keeps, so that the sign-in
         outlives the token it starts with. */
      if (token->refresh_token != NULL)
        {
          nuvashalauncher_secure_clear_string (&self->microsoft_refresh_token);
          self->microsoft_refresh_token = g_strdup (token->refresh_token);
        }

      auth_xbox_ask_xbl (self, token->access_token);
      return;
    }

  /* Every poll answers that the user has not signed in yet until they
     have, and that is the wait rather than a failure. */
  if (nuvashalauncher_auth_polling_error (self->body, -1, &slow_down, &error))
    {
      if (error == NULL)
        error = g_error_new_literal (NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_PARSE,
                                     "the service refused the sign-in without "
                                     "saying why");

      if (error != NULL && error->domain == NUVASHALAUNCHER_AUTH_ERROR)
        auth_request_fail (self, g_steal_pointer (&error));
      else
        auth_request_fail (
          self,
          g_error_new (NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_NETWORK,
                       "could not read sign-in response: %s",
                       error != NULL ? error->message : "I/O error"));
      return;
    }

  /* A refresh request has no device code and must not poll. */
  if (self->device_code == NULL)
    {
      auth_request_fail (self,
            auth_request_refusal (self->body, self->status, NUVASHALAUNCHER_AUTH_ERROR_REAUTH,
                     "the sign-in expired"));
      return;
    }

  /* Respect the service's request to slow down polling. */
  if (slow_down)
    self->interval += 5;

  /* The code is good for a quarter of an hour and no longer, so a user
     who walked away is told rather than left waiting. */
  if (self->deadline > 0 &&
      g_get_monotonic_time () / G_USEC_PER_SEC >= self->deadline)
    {
      auth_request_fail (self,
            g_error_new_literal (NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_EXPIRED,
                                 "the code ran out before the sign-in was "
                                 "finished: ask for a new one"));
      return;
    }

  GSource *timer = g_timeout_source_new_seconds (self->interval);
  g_source_set_callback (timer, poll_again, self, NULL);
  g_source_set_name (timer, "nuvashalauncher-auth-token-poll");
  self->poll_source = g_source_attach (timer, g_task_get_context (self->task));
  g_source_unref (timer);
  nuvashalauncher_task_scope_track_source (self->scope, self->poll_source);
  if (self->poll_cancel_source == 0)
    {
      self->poll_cancel_source = nuvashalauncher_cancellable_watch (
        g_task_get_cancellable (self->task), poll_cancelled, self, NULL);
      if (self->poll_cancel_source != 0)
        nuvashalauncher_task_scope_track_source (self->scope, self->poll_cancel_source);
    }
}


/* ---------------------------------------------------------- *
 * Public sign-in and refresh entry points
 * ---------------------------------------------------------- */

NuvashaLauncherTaskScope *
nuvashalauncher_auth_sign_in_async_with_options (const NuvashaLauncherDeviceCode  *code,
                                                 const NuvashaLauncherAuthOptions *options,
                                                 GAsyncReadyCallback               callback,
                                                 gpointer                          user_data)
{
  g_return_val_if_fail (code != NULL, NULL);
  g_return_val_if_fail (code->device_code != NULL, NULL);

  g_autoptr (NuvashaLauncherTaskScope) scope =
    nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
  AuthRequest *self = NULL;

  nuvashalauncher_task_scope_set_source_tag (scope, "nuvashalauncher_auth_sign_in_async");

  self = request_new (scope, options);

  if (!client_id_is_set (self))
    {
      auth_request_fail (self, no_client_id_error ());
      return g_steal_pointer (&scope);
    }

  self->device_code = g_strdup (code->device_code);
  self->interval = code->interval > 0 ? code->interval : 5;
  self->deadline = g_get_monotonic_time () / G_USEC_PER_SEC + code->expires_in;

  ask_for_token (self);

  return g_steal_pointer (&scope);
}

NuvashaLauncherTaskScope *
nuvashalauncher_auth_sign_in_async (const NuvashaLauncherDeviceCode *code,
                                    GAsyncReadyCallback              callback,
                                    gpointer                         user_data)
{
  return nuvashalauncher_auth_sign_in_async_with_options (code, NULL, callback, user_data);
}

NuvashaLauncherAccount *
nuvashalauncher_auth_sign_in_finish (GAsyncResult *result, GError **error)
{
  g_return_val_if_fail (nuvashalauncher_task_result_is_valid (result,
                                                               "nuvashalauncher_auth_sign_in_async"), NULL);
  g_return_val_if_fail (error == NULL || *error == NULL, NULL);

  return (NuvashaLauncherAccount *) g_task_propagate_pointer (G_TASK (result), error);
}

NuvashaLauncherTaskScope *
nuvashalauncher_auth_refresh_async_with_options (const NuvashaLauncherAccount     *account,
                                                 const NuvashaLauncherAuthOptions *options,
                                                 GAsyncReadyCallback               callback,
                                                 gpointer                          user_data)
{
  g_return_val_if_fail (account != NULL, NULL);

  g_autoptr (NuvashaLauncherTaskScope) scope =
    nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
  AuthRequest *self = NULL;

  nuvashalauncher_task_scope_set_source_tag (scope, "nuvashalauncher_auth_refresh_async");

  self = request_new (scope, options);

  if (!client_id_is_set (self))
    {
      auth_request_fail (self, no_client_id_error ());
      return g_steal_pointer (&scope);
    }

  /* An account with no refresh token has nothing to be refreshed with,
     and the only thing to be done about it is for the user to sign in
     again: what the caller is told. */
  if (account->refresh_token == NULL || *account->refresh_token == '\0')
    {
      auth_request_fail (self,
            g_error_new (NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_REAUTH,
                         "\"%s\" has to sign in again before it can play",
                         account->name != NULL ? account->name
                                               : "this account"));
      return g_steal_pointer (&scope);
    }

  self->refresh_token = g_strdup (account->refresh_token);
  /* Microsoft does not always return a new refresh token on a refresh;
     keep the one the account already holds when it does not. */
  self->microsoft_refresh_token = g_strdup (account->refresh_token);

  ask_for_token (self);

  return g_steal_pointer (&scope);
}

NuvashaLauncherTaskScope *
nuvashalauncher_auth_refresh_async (const NuvashaLauncherAccount *account,
                                    GAsyncReadyCallback           callback,
                                    gpointer                      user_data)
{
  return nuvashalauncher_auth_refresh_async_with_options (account, NULL, callback, user_data);
}

NuvashaLauncherAccount *
nuvashalauncher_auth_refresh_finish (GAsyncResult *result, GError **error)
{
  g_return_val_if_fail (nuvashalauncher_task_result_is_valid (result,
                                                               "nuvashalauncher_auth_refresh_async"), NULL);
  g_return_val_if_fail (error == NULL || *error == NULL, NULL);

  return (NuvashaLauncherAccount *) g_task_propagate_pointer (G_TASK (result), error);
}
