/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Modrinth request scheduling, deduplication, and error handling. */

#include "modrinth.h"
#include "modrinth-private.h"
#include "util/task.h"
#include "download/download.h"
#include "download/downloads.h"
#include "util/i18n.h"

#include <json-glib/json-glib.h>
#include <string.h>

/* ---------------------------------------------------------- *
 * The requests
 * ---------------------------------------------------------- */

typedef struct {
  GTask *task;
  GCancellable *cancellable;
  gulong cancel_id;
} FlightWaiter;

typedef struct {
  gint refcount;
  NuvashaLauncherModrinthClient *client;
  char *key;
  GPtrArray *waiters; /* FlightWaiter * */
  NuvashaLauncherTaskScope *download_scope;
  gboolean finished;
} JsonFlight;

struct _NuvashaLauncherModrinthClient {
  GObject parent_instance;

  char *custom_base_url;
  NuvashaLauncherDownloadService *download_service; /* borrowed or NULL (uses default) */
  GHashTable *json_flights; /* key -> JsonFlight* */
};

G_DEFINE_FINAL_TYPE (NuvashaLauncherModrinthClient, nuvashalauncher_modrinth_client,
                     G_TYPE_OBJECT)

static NuvashaLauncherModrinthClient *default_modrinth_client = NULL;

static void
nuvashalauncher_modrinth_client_dispose (GObject *object)
{
  NuvashaLauncherModrinthClient *self = NUVASHALAUNCHER_MODRINTH_CLIENT (object);

  g_clear_pointer (&self->json_flights, g_hash_table_unref);
  g_clear_pointer (&self->custom_base_url, g_free);
  self->download_service = NULL;

  G_OBJECT_CLASS (nuvashalauncher_modrinth_client_parent_class)->dispose (object);
}

static void
nuvashalauncher_modrinth_client_class_init (NuvashaLauncherModrinthClientClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);

  object_class->dispose = nuvashalauncher_modrinth_client_dispose;
}

static void
nuvashalauncher_modrinth_client_init (NuvashaLauncherModrinthClient *self G_GNUC_UNUSED)
{
}

NuvashaLauncherModrinthClient *
nuvashalauncher_modrinth_client_new (NuvashaLauncherDownloadService *download_service)
{
  NuvashaLauncherModrinthClient *self =
    g_object_new (NUVASHALAUNCHER_TYPE_MODRINTH_CLIENT, NULL);
  self->download_service = download_service;
  return self;
}

NuvashaLauncherModrinthClient *
nuvashalauncher_modrinth_client_get_default (void)
{
  if (default_modrinth_client == NULL)
    default_modrinth_client = nuvashalauncher_modrinth_client_new (NULL);
  return default_modrinth_client;
}

void
nuvashalauncher_modrinth_client_set_base_url (NuvashaLauncherModrinthClient *self,
                                              const char                    *base_url)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_MODRINTH_CLIENT (self));

  g_free (self->custom_base_url);
  self->custom_base_url = (base_url != NULL && base_url[0] != '\0')
    ? g_strdup (base_url) : NULL;
}

const char *
nuvashalauncher_modrinth_client_get_base_url (NuvashaLauncherModrinthClient *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_MODRINTH_CLIENT (self), NUVASHALAUNCHER_MODRINTH_URL);

  return self->custom_base_url != NULL
    ? self->custom_base_url : NUVASHALAUNCHER_MODRINTH_URL;
}

NuvashaLauncherDownloadService *
nuvashalauncher_modrinth_client_get_download_service (NuvashaLauncherModrinthClient *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_MODRINTH_CLIENT (self),
                        nuvashalauncher_downloads_get_service ());

  return self->download_service != NULL
    ? self->download_service : nuvashalauncher_downloads_get_service ();
}

static void
flight_waiter_free (gpointer data)
{
  FlightWaiter *waiter = data;

  if (waiter == NULL)
    return;
  if (waiter->cancellable != NULL && waiter->cancel_id != 0)
    g_cancellable_disconnect (waiter->cancellable, waiter->cancel_id);
  g_clear_object (&waiter->cancellable);
  g_clear_object (&waiter->task);
  g_free (waiter);
}

static JsonFlight *
json_flight_ref (JsonFlight *flight)
{
  g_atomic_int_inc (&flight->refcount);
  return flight;
}

static void
json_flight_unref (JsonFlight *flight)
{
  if (flight == NULL)
    return;
  if (!g_atomic_int_dec_and_test (&flight->refcount))
    return;
  g_free (flight->key);
  g_clear_pointer (&flight->waiters, g_ptr_array_unref);
  g_clear_pointer (&flight->download_scope, nuvashalauncher_task_scope_unref);
  g_clear_object (&flight->client);
  g_free (flight);
}

static void
json_flight_detach_from_table (JsonFlight *flight)
{
  if (flight->client != NULL && flight->client->json_flights != NULL &&
      g_hash_table_lookup (flight->client->json_flights, flight->key) == flight)
    g_hash_table_remove (flight->client->json_flights, flight->key);
}

typedef struct {
  JsonFlight *flight;
  GTask *task;
} WaiterCancelIdle;

static gboolean
waiter_cancel_on_main (gpointer user_data)
{
  WaiterCancelIdle *idle = user_data;
  JsonFlight *flight = idle->flight;

  if (!flight->finished && flight->waiters != NULL)
    {
      for (guint i = 0; i < flight->waiters->len; i++)
        {
          FlightWaiter *w = g_ptr_array_index (flight->waiters, i);

          if (w->task == idle->task)
            {
              g_autoptr (GTask) cancelled_task = g_object_ref (w->task);
              g_object_set_data (G_OBJECT (cancelled_task),
                                 "nuvashalauncher-modrinth-flight", NULL);
              g_ptr_array_remove_index (flight->waiters, i);
              nuvashalauncher_modrinth_request_return_error (
                cancelled_task,
                g_error_new_literal (G_IO_ERROR, G_IO_ERROR_CANCELLED,
                                     "cancelled"));
              break;
            }
        }

      if (flight->waiters->len == 0)
        {
          flight->finished = TRUE;
          json_flight_detach_from_table (flight);
          if (flight->download_scope != NULL)
            nuvashalauncher_task_scope_cancel (flight->download_scope);
        }
    }

  g_object_unref (idle->task);
  json_flight_unref (flight);
  g_free (idle);
  return G_SOURCE_REMOVE;
}

static void
on_waiter_cancelled (GCancellable *cancellable G_GNUC_UNUSED, gpointer user_data)
{
  FlightWaiter *waiter = user_data;
  JsonFlight *flight = g_object_get_data (G_OBJECT (waiter->task),
                                          "nuvashalauncher-modrinth-flight");

  if (flight == NULL || flight->finished)
    return;

  WaiterCancelIdle *idle = g_new0 (WaiterCancelIdle, 1);
  idle->flight = json_flight_ref (flight);
  idle->task = g_object_ref (waiter->task);
  g_idle_add (waiter_cancel_on_main, idle);
}

static void
flight_add_waiter (JsonFlight *flight, GTask *task)
{
  FlightWaiter *waiter = g_new0 (FlightWaiter, 1);
  GCancellable *cancellable = g_task_get_cancellable (task);

  waiter->task = g_object_ref (task);
  g_object_set_data (G_OBJECT (task), "nuvashalauncher-modrinth-flight", flight);
  if (cancellable != NULL)
    {
      waiter->cancellable = g_object_ref (cancellable);
      waiter->cancel_id = g_cancellable_connect (
        cancellable, G_CALLBACK (on_waiter_cancelled), waiter, NULL);
    }
  g_ptr_array_add (flight->waiters, waiter);
}

static void
request_free (gpointer data)
{
  Request *request = data;

  if (request->data != NULL && request->free_data != NULL)
    request->free_data (request->data);

  g_clear_pointer (&request->scope, nuvashalauncher_task_scope_unref);
  g_free (request);
}

void
nuvashalauncher_modrinth_request_return_error (GTask *task, GError *error)
{
  Request *request = g_task_get_task_data (task);
  g_autoptr (NuvashaLauncherTaskScope) scope = g_steal_pointer (&request->scope);

  if (scope == NULL)
    {
      g_clear_error (&error);
      return;
    }

  nuvashalauncher_task_scope_return_error (scope, error);
}

void
nuvashalauncher_modrinth_request_return_pointer (GTask *task, gpointer value, GDestroyNotify free_value)
{
  Request *request = g_task_get_task_data (task);
  g_autoptr (NuvashaLauncherTaskScope) scope = g_steal_pointer (&request->scope);

  if (scope == NULL)
    {
      if (free_value != NULL && value != NULL)
        free_value (value);
      return;
    }

  nuvashalauncher_task_scope_return_pointer (scope, value, free_value);
}

NuvashaLauncherTaskScope *
nuvashalauncher_modrinth_request_new (GAsyncReadyCallback callback, gpointer user_data,
             AnswerFunc answer, NuvashaLauncherNotFoundRule not_found, void *data,
             GDestroyNotify free_data)
{
  NuvashaLauncherTaskScope *scope = nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
  GTask *task = nuvashalauncher_task_scope_task (scope);
  Request *request = g_new0 (Request, 1);

  /* Hold a strong ref until request_return_* completes (broken on return). */
  request->scope = nuvashalauncher_task_scope_ref (scope);

  request->answer = answer;
  request->not_found = not_found;
  request->data = data;
  request->free_data = free_data;

  /* Defer cancellation handling to nuvashalauncher_modrinth_fail() and
   * json_flight_done() so G_IO_ERROR_CANCELLED and NOT_FOUND_IS_ABSENT
   * are handled consistently without GTask auto-overwriting errors. */
  g_task_set_check_cancellable (task, FALSE);
  g_task_set_task_data (task, request, request_free);

  return scope;
}

/* Return an error in this module's domain while preserving the nuvashalauncher_modrinth_failed URL
 * and download error details. */
void
nuvashalauncher_modrinth_fail (GTask *task, GError *error)
{
  GError *wrapped = NULL;

  if (g_cancellable_is_cancelled (g_task_get_cancellable (task)))
    {
      g_clear_error (&error);

      nuvashalauncher_modrinth_request_return_error (
        task,
        g_error_new_literal (G_IO_ERROR, G_IO_ERROR_CANCELLED,
                             "the request was cancelled"));
      return;
    }

  if (error == NULL)
    {
      nuvashalauncher_modrinth_request_return_error (
        task,
        g_error_new_literal (NUVASHALAUNCHER_MODRINTH_ERROR,
                             NUVASHALAUNCHER_MODRINTH_ERROR_NETWORK,
                             "the request failed"));
      return;
    }

  if (error->domain == NUVASHALAUNCHER_DOWNLOAD_ERROR)
    {
      if (error->code == NUVASHALAUNCHER_DOWNLOAD_ERROR_RATE_LIMITED)
        wrapped = g_error_new_literal (
            NUVASHALAUNCHER_MODRINTH_ERROR, NUVASHALAUNCHER_MODRINTH_ERROR_RATE_LIMIT,
            _("Modrinth is asking Nuvasha Launcher to slow down, too many requests"));
      else if (error->code == NUVASHALAUNCHER_DOWNLOAD_ERROR_HTTP)
        wrapped = g_error_new (NUVASHALAUNCHER_MODRINTH_ERROR, NUVASHALAUNCHER_MODRINTH_ERROR_HTTP,
                               "%s", error->message);
      else if (error->code == NUVASHALAUNCHER_DOWNLOAD_ERROR_INVALID)
        wrapped = g_error_new (NUVASHALAUNCHER_MODRINTH_ERROR, NUVASHALAUNCHER_MODRINTH_ERROR_PARSE,
                               "%s", error->message);
      else if (error->code == NUVASHALAUNCHER_DOWNLOAD_ERROR_IO ||
               error->code == NUVASHALAUNCHER_DOWNLOAD_ERROR_CANCELLED)
        wrapped = g_steal_pointer (&error);
      else
        wrapped = g_error_new (NUVASHALAUNCHER_MODRINTH_ERROR, NUVASHALAUNCHER_MODRINTH_ERROR_NETWORK,
                               "%s", error->message);
    }
  else
    wrapped = g_error_new (NUVASHALAUNCHER_MODRINTH_ERROR, NUVASHALAUNCHER_MODRINTH_ERROR_PARSE,
                           "%s", error->message);

  g_clear_error (&error);
  nuvashalauncher_modrinth_request_return_error (task, wrapped);
}

/* Check whether a download error represents HTTP 404. */
gboolean
nuvashalauncher_modrinth_error_is_not_found (const GError *error)
{
  return nuvashalauncher_download_error_is_http_not_found (error);
}

static void
json_flight_done (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                  gpointer user_data)
{
  JsonFlight *flight = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (JsonParser) parser = nuvashalauncher_download_json_finish (result, &error);
  JsonNode *root = parser != NULL ? json_parser_get_root (parser) : NULL;

  /* Remove before delivering callbacks: a callback may immediately request
   * the same URL again, and that request must start a fresh flight. */
  flight->finished = TRUE;
  json_flight_detach_from_table (flight);

  for (guint i = 0; i < flight->waiters->len; i++)
    {
      FlightWaiter *waiter = g_ptr_array_index (flight->waiters, i);
      GTask *task = waiter->task;
      Request *request = g_task_get_task_data (task);

      g_object_set_data (G_OBJECT (task), "nuvashalauncher-modrinth-flight", NULL);

      if (g_cancellable_is_cancelled (g_task_get_cancellable (task)))
        {
          nuvashalauncher_modrinth_request_return_error (
            task,
            g_error_new_literal (G_IO_ERROR, G_IO_ERROR_CANCELLED,
                                 "cancelled"));
          continue;
        }

      if (parser == NULL)
        {
          if (nuvashalauncher_modrinth_error_is_not_found (error) &&
              request->not_found == NUVASHALAUNCHER_NOT_FOUND_IS_ABSENT)
            {
              nuvashalauncher_modrinth_request_return_pointer (task, NULL, NULL);
              continue;
            }

          if (nuvashalauncher_modrinth_error_is_not_found (error))
            {
              nuvashalauncher_modrinth_request_return_error (
                task,
                g_error_new_literal (NUVASHALAUNCHER_MODRINTH_ERROR,
                                     NUVASHALAUNCHER_MODRINTH_ERROR_NOT_FOUND,
                                     _("Modrinth does not know this file")));
              continue;
            }

          nuvashalauncher_modrinth_fail (task, g_error_copy (error));
          continue;
        }

      if (root == NULL)
        {
          nuvashalauncher_modrinth_request_return_error (
            task,
            g_error_new_literal (NUVASHALAUNCHER_MODRINTH_ERROR,
                                 NUVASHALAUNCHER_MODRINTH_ERROR_PARSE,
                                 "the answer holds no JSON"));
          continue;
        }

      request->answer (task, root);
      /* Valid JSON can still have the wrong shape. A retry must fetch
       * a fresh answer instead of replaying that same invalid document. */
      if (g_task_had_error (task) && !g_cancellable_is_cancelled (g_task_get_cancellable (task)))
        nuvashalauncher_download_discard_cached_json_for_provider (
          NUVASHALAUNCHER_CACHE_PROVIDER_MODRINTH, flight->key, NULL, NULL, NULL);
    }

  json_flight_unref (flight);
}

void
nuvashalauncher_modrinth_json_ready (GObject *source G_GNUC_UNUSED,
                                     GAsyncResult *result, gpointer user_data)
{
  /* The flight stores this task as callback data without owning another
     reference. Keep one while this callback uses the task, but do not treat
     the borrowed callback pointer itself as an owned reference. */
  g_autoptr (GTask) task = g_object_ref (user_data);
  Request *request = g_task_get_task_data (task);
  g_autoptr (JsonParser) parser = NULL;
  g_autoptr (GError) error = NULL;
  JsonNode *root = NULL;

  parser = nuvashalauncher_download_json_finish (result, &error);

  if (parser == NULL)
    {
      if (nuvashalauncher_modrinth_error_is_not_found (error) &&
          request->not_found == NUVASHALAUNCHER_NOT_FOUND_IS_ABSENT)
        {
          g_clear_error (&error);
          nuvashalauncher_modrinth_request_return_pointer (task, NULL, NULL);
          return;
        }

      if (nuvashalauncher_modrinth_error_is_not_found (error))
        {
          g_clear_error (&error);
          nuvashalauncher_modrinth_request_return_error (
            task,
            g_error_new_literal (NUVASHALAUNCHER_MODRINTH_ERROR,
                                 NUVASHALAUNCHER_MODRINTH_ERROR_NOT_FOUND,
                                  _("Modrinth does not know this file")));
          return;
        }

      nuvashalauncher_modrinth_fail (task, g_steal_pointer (&error));
      return;
    }

  root = json_parser_get_root (parser);

  if (root == NULL)
    {
      nuvashalauncher_modrinth_request_return_error (
        task,
        g_error_new_literal (NUVASHALAUNCHER_MODRINTH_ERROR, NUVASHALAUNCHER_MODRINTH_ERROR_PARSE,
                             "the answer holds no JSON"));
      return;
    }

  request->answer (task, root);
}

NuvashaLauncherTaskScope *
nuvashalauncher_modrinth_get_with_data_async (const char *url, GAsyncReadyCallback callback, gpointer user_data,
           AnswerFunc answer, NuvashaLauncherNotFoundRule not_found,
           gpointer data, GDestroyNotify free_data)
{
  NuvashaLauncherModrinthClient *client = nuvashalauncher_modrinth_client_get_default ();
  g_autoptr (NuvashaLauncherTaskScope) scope =
    nuvashalauncher_modrinth_request_new (callback, user_data, answer, not_found, data, free_data);
  GTask *task = nuvashalauncher_task_scope_task (scope);
  JsonFlight *flight = NULL;

  if (client->json_flights == NULL)
    client->json_flights = g_hash_table_new_full (g_str_hash, g_str_equal, NULL,
                                                  (GDestroyNotify) json_flight_unref);

  flight = g_hash_table_lookup (client->json_flights, url);
  if (flight != NULL)
    {
      flight_add_waiter (flight, task);
      return g_steal_pointer (&scope);
    }

  flight = g_new0 (JsonFlight, 1);
  flight->refcount = 1;
  flight->client = g_object_ref (client);
  flight->key = g_strdup (url);
  flight->waiters = g_ptr_array_new_with_free_func (flight_waiter_free);
  flight_add_waiter (flight, task);
  /* The flight owns its key. Stealing the entry before callbacks lets the
   * flight be freed immediately; using the same allocation for the table key
   * ensures that ownership is released exactly once. */
  g_hash_table_insert (client->json_flights, flight->key, flight);

  flight->download_scope = nuvashalauncher_download_json_api_cached_async (
    nuvashalauncher_modrinth_client_get_download_service (client),
    NUVASHALAUNCHER_CACHE_PROVIDER_MODRINTH, url, NULL, NULL, NULL, NULL,
    json_flight_done, json_flight_ref (flight));

  return g_steal_pointer (&scope);
}

NuvashaLauncherTaskScope *
nuvashalauncher_modrinth_get_async (const char *url, GAsyncReadyCallback callback, gpointer user_data,
           AnswerFunc answer, NuvashaLauncherNotFoundRule not_found)
{
  return nuvashalauncher_modrinth_get_with_data_async (
    url, callback, user_data, answer, not_found, NULL, NULL);
}
