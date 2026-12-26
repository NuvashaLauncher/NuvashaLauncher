/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* CurseForge Core API v1 async HTTP requests (GET & batch POST). */

#include "config.h"
#include "curseforge.h"
#include "app/errors.h"
#include "download/http-client.h"
#include "util/task.h"

#include <libsoup/soup.h>
#include <string.h>

#ifdef NUVASHALAUNCHER_CURSEFORGE_API_KEY
static const char *default_api_key = NUVASHALAUNCHER_CURSEFORGE_API_KEY;
#else
static const char *default_api_key = NULL;
#endif

#define CF_CACHE_TTL_USEC (5 * 60 * G_USEC_PER_SEC)
#define CF_CACHE_MAX_ENTRIES 128
#define CF_MAX_ATTEMPTS 3
#define CF_BATCH_CHUNK_SIZE 100u

typedef struct {
  GBytes *body;
  gint64 stored_usec;
} CfCacheEntry;

struct _NuvashaLauncherCurseforgeClient {
  GObject parent_instance;

  char *custom_api_key;
  char *custom_base_url;
  SoupSession *session;
  GHashTable *get_cache; /* url -> CfCacheEntry* */
  GHashTable *in_flight; /* url -> CfInFlight* */
};

G_DEFINE_FINAL_TYPE (NuvashaLauncherCurseforgeClient, nuvashalauncher_curseforge_client,
                     G_TYPE_OBJECT)

static NuvashaLauncherCurseforgeClient *default_cf_client = NULL;

static void
nuvashalauncher_curseforge_client_dispose (GObject *object)
{
  NuvashaLauncherCurseforgeClient *self = NUVASHALAUNCHER_CURSEFORGE_CLIENT (object);

  if (self->session != NULL)
    {
      soup_session_abort (self->session);
      g_clear_object (&self->session);
    }
  g_clear_pointer (&self->get_cache, g_hash_table_unref);
  g_clear_pointer (&self->in_flight, g_hash_table_unref);
  g_clear_pointer (&self->custom_api_key, g_free);
  g_clear_pointer (&self->custom_base_url, g_free);

  G_OBJECT_CLASS (nuvashalauncher_curseforge_client_parent_class)->dispose (object);
}

static void
nuvashalauncher_curseforge_client_class_init (NuvashaLauncherCurseforgeClientClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);

  object_class->dispose = nuvashalauncher_curseforge_client_dispose;
}

static void
nuvashalauncher_curseforge_client_init (NuvashaLauncherCurseforgeClient *self G_GNUC_UNUSED)
{
}

NuvashaLauncherCurseforgeClient *
nuvashalauncher_curseforge_client_new (void)
{
  return g_object_new (NUVASHALAUNCHER_TYPE_CURSEFORGE_CLIENT, NULL);
}

NuvashaLauncherCurseforgeClient *
nuvashalauncher_curseforge_client_get_default (void)
{
  if (default_cf_client == NULL)
    default_cf_client = nuvashalauncher_curseforge_client_new ();
  return default_cf_client;
}

void
nuvashalauncher_curseforge_client_clear_cache (NuvashaLauncherCurseforgeClient *self)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_CURSEFORGE_CLIENT (self));

  if (self->get_cache != NULL)
    g_hash_table_remove_all (self->get_cache);
}

void
nuvashalauncher_curseforge_client_set_api_key (NuvashaLauncherCurseforgeClient *self,
                                               const char                      *api_key)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_CURSEFORGE_CLIENT (self));

  nuvashalauncher_curseforge_client_clear_cache (self);
  g_clear_pointer (&self->custom_api_key, g_free);
  if (api_key == NULL)
    return;

  g_autofree char *trimmed = g_strstrip (g_strdup (api_key));
  if (trimmed[0] == '\0')
    return;

  for (const unsigned char *p = (const unsigned char *) trimmed; *p != '\0'; p++)
    {
      if (*p < 0x20 || *p == 0x7f)
        return;
    }

  self->custom_api_key = g_steal_pointer (&trimmed);
}

const char *
nuvashalauncher_curseforge_client_get_api_key (NuvashaLauncherCurseforgeClient *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_CURSEFORGE_CLIENT (self), NULL);

  if (self->custom_api_key != NULL && self->custom_api_key[0] != '\0')
    return self->custom_api_key;
  if (default_api_key != NULL && default_api_key[0] != '\0')
    return default_api_key;
  return NULL;
}

gboolean
nuvashalauncher_curseforge_client_has_api_key (NuvashaLauncherCurseforgeClient *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_CURSEFORGE_CLIENT (self), FALSE);

  return nuvashalauncher_curseforge_client_get_api_key (self) != NULL;
}

void
nuvashalauncher_curseforge_client_set_base_url (NuvashaLauncherCurseforgeClient *self,
                                                const char                      *base_url)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_CURSEFORGE_CLIENT (self));

  nuvashalauncher_curseforge_client_clear_cache (self);
  g_free (self->custom_base_url);
  self->custom_base_url = (base_url != NULL && base_url[0] != '\0') ? g_strdup (base_url) : NULL;
}

const char *
nuvashalauncher_curseforge_client_get_base_url (NuvashaLauncherCurseforgeClient *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_CURSEFORGE_CLIENT (self), NUVASHALAUNCHER_CURSEFORGE_URL);

  return self->custom_base_url != NULL ? self->custom_base_url : NUVASHALAUNCHER_CURSEFORGE_URL;
}

void
nuvashalauncher_curseforge_set_api_key (const char *api_key)
{
  nuvashalauncher_curseforge_client_set_api_key (
    nuvashalauncher_curseforge_client_get_default (), api_key);
}

const char *
nuvashalauncher_curseforge_get_api_key (void)
{
  return nuvashalauncher_curseforge_client_get_api_key (
    nuvashalauncher_curseforge_client_get_default ());
}

gboolean
nuvashalauncher_curseforge_has_api_key (void)
{
  return nuvashalauncher_curseforge_client_has_api_key (
    nuvashalauncher_curseforge_client_get_default ());
}

void
nuvashalauncher_curseforge_set_base_url (const char *base_url)
{
  nuvashalauncher_curseforge_client_set_base_url (
    nuvashalauncher_curseforge_client_get_default (), base_url);
}

const char *
nuvashalauncher_curseforge_get_base_url (void)
{
  return nuvashalauncher_curseforge_client_get_base_url (
    nuvashalauncher_curseforge_client_get_default ());
}

typedef struct {
  NuvashaLauncherCurseforgeClient *client;
  char *url;
  GPtrArray *waiters; /* CfRequest* */
  GCancellable *cancellable;
  guint attempt;
  guint retry_source_id;
} CfInFlight;

static void
cf_cache_entry_free (gpointer data)
{
  CfCacheEntry *e = data;
  if (e == NULL)
    return;
  g_clear_pointer (&e->body, g_bytes_unref);
  g_free (e);
}

static void
cf_cache_evict_oldest_if_full (NuvashaLauncherCurseforgeClient *client)
{
  if (client->get_cache == NULL || g_hash_table_size (client->get_cache) < CF_CACHE_MAX_ENTRIES)
    return;
  GHashTableIter iter;
  gpointer k, v;
  const char *oldest_key = NULL;
  gint64 oldest_time = G_MAXINT64;
  g_hash_table_iter_init (&iter, client->get_cache);
  while (g_hash_table_iter_next (&iter, &k, &v))
    {
      CfCacheEntry *e = v;
      if (e->stored_usec < oldest_time)
        {
          oldest_time = e->stored_usec;
          oldest_key = k;
        }
    }
  if (oldest_key != NULL)
    g_hash_table_remove (client->get_cache, oldest_key);
}

static SoupSession *
get_session (NuvashaLauncherCurseforgeClient *client)
{
  if (client->session == NULL)
    client->session = nuvashalauncher_http_session_new (30, 16, 12);
  return client->session;
}

typedef gpointer (*CfParseFunc) (const char *json, gssize length, gpointer ctx, GError **error);

typedef struct {
  NuvashaLauncherCurseforgeClient *client;
  NuvashaLauncherTaskScope *scope;
  char *method;
  char *url;
  char *json_body;
  char *cache_key; /* non-NULL for cacheable GET requests */
  CfParseFunc parse_func;
  GDestroyNotify result_destroy;
  gpointer parse_ctx;
  GDestroyNotify parse_ctx_destroy;
  guint attempt;
  guint retry_source_id;
} CfRequest;

static void
cf_request_free (CfRequest *req)
{
  if (req == NULL)
    return;
  g_clear_handle_id (&req->retry_source_id, g_source_remove);
  if (req->parse_ctx_destroy != NULL && req->parse_ctx != NULL)
    req->parse_ctx_destroy (req->parse_ctx);
  g_clear_object (&req->client);
  g_free (req->method);
  g_free (req->url);
  g_free (req->json_body);
  g_free (req->cache_key);
  g_clear_pointer (&req->scope, nuvashalauncher_task_scope_unref);
  g_free (req);
}

static void cf_send_attempt (CfRequest *req);
static void cf_flight_send_attempt (CfInFlight *flight);

static gboolean
cf_retry_delay_ms (guint status, SoupMessage *msg, guint attempt, guint *out_delay_ms)
{
  if (attempt >= CF_MAX_ATTEMPTS)
    return FALSE;
  if (status != 0 && status != 429 && status < 500)
    return FALSE;

  guint delay = 250u * (1u << (attempt - 1));
  if (msg != NULL && status == 429)
    {
      gint64 parsed = nuvashalauncher_http_parse_retry_after_ms (msg);
      if (parsed > 0)
        delay = (guint) MIN (parsed, (gint64) 10000);
    }
  *out_delay_ms = MIN (delay, 10000u);
  return TRUE;
}

static gboolean
on_cf_retry_timer (gpointer user_data)
{
  CfRequest *req = user_data;
  req->retry_source_id = 0;
  if (g_cancellable_is_cancelled (nuvashalauncher_task_scope_get_cancellable (req->scope)))
    {
      nuvashalauncher_task_scope_return_error (
        req->scope, g_error_new_literal (G_IO_ERROR, G_IO_ERROR_CANCELLED, "Operation was cancelled"));
      cf_request_free (req);
      return G_SOURCE_REMOVE;
    }
  cf_send_attempt (req);
  return G_SOURCE_REMOVE;
}

static void
cf_complete_request_with_body (CfRequest *req, GBytes *body, GError *err, guint status)
{
  if (body == NULL)
    {
      if (err != NULL && nuvashalauncher_error_is_cancelled (err))
        nuvashalauncher_task_scope_return_error (req->scope, g_error_copy (err));
      else
        nuvashalauncher_task_scope_return_error (
          req->scope,
          g_error_new (NUVASHALAUNCHER_CURSEFORGE_ERROR,
                       NUVASHALAUNCHER_CURSEFORGE_ERROR_NETWORK,
                       "CurseForge request failed: %s",
                       err != NULL ? err->message : "network error"));
      cf_request_free (req);
      return;
    }

  if (status == 429)
    {
      nuvashalauncher_task_scope_return_error (
        req->scope,
        g_error_new_literal (NUVASHALAUNCHER_CURSEFORGE_ERROR,
                             NUVASHALAUNCHER_CURSEFORGE_ERROR_RATE_LIMIT,
                             "CurseForge API rate limit exceeded"));
      cf_request_free (req);
      return;
    }
  if (status == 404)
    {
      nuvashalauncher_task_scope_return_error (
        req->scope,
        g_error_new_literal (NUVASHALAUNCHER_CURSEFORGE_ERROR,
                             NUVASHALAUNCHER_CURSEFORGE_ERROR_NOT_FOUND,
                             "CurseForge resource not found"));
      cf_request_free (req);
      return;
    }
  if (status < 200 || status >= 300)
    {
      nuvashalauncher_task_scope_return_error (
        req->scope,
        g_error_new (NUVASHALAUNCHER_CURSEFORGE_ERROR,
                     NUVASHALAUNCHER_CURSEFORGE_ERROR_HTTP,
                     "CurseForge API returned HTTP %u", status));
      cf_request_free (req);
      return;
    }

  gsize len = 0;
  const char *data = g_bytes_get_data (body, &len);
  g_autoptr (GError) parse_err = NULL;
  gpointer parsed = req->parse_func (data != NULL ? data : "", (gssize) len,
                                     req->parse_ctx, &parse_err);
  if (parsed == NULL)
    nuvashalauncher_task_scope_return_error (req->scope, g_steal_pointer (&parse_err));
  else
    nuvashalauncher_task_scope_return_pointer (req->scope, parsed, req->result_destroy);

  cf_request_free (req);
}

static void
on_cf_response (GObject *source, GAsyncResult *result, gpointer user_data)
{
  CfRequest *req = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GBytes) body =
    soup_session_send_and_read_finish (SOUP_SESSION (source), result, &error);

  SoupMessage *msg = soup_session_get_async_result_message (SOUP_SESSION (source), result);
  guint status = (body != NULL && msg != NULL) ? soup_message_get_status (msg) : 0;

  if (!nuvashalauncher_error_is_cancelled (error))
    {
      guint delay_ms = 0;
      if ((body == NULL || status == 429 || status >= 500) &&
          cf_retry_delay_ms (status, msg, req->attempt, &delay_ms))
        {
          req->retry_source_id = g_timeout_add (delay_ms, on_cf_retry_timer, req);
          return;
        }
    }

  cf_complete_request_with_body (req, body, error, status);
}

static void
cf_send_attempt (CfRequest *req)
{
  const char *api_key = nuvashalauncher_curseforge_client_get_api_key (req->client);
  g_autoptr (SoupMessage) msg = soup_message_new (req->method, req->url);
  if (msg == NULL || api_key == NULL)
    {
      nuvashalauncher_task_scope_return_error (
        req->scope,
        g_error_new (NUVASHALAUNCHER_CURSEFORGE_ERROR,
                     api_key == NULL ? NUVASHALAUNCHER_CURSEFORGE_ERROR_NO_API_KEY
                                     : NUVASHALAUNCHER_CURSEFORGE_ERROR_NETWORK,
                     api_key == NULL ? "No CurseForge API key is configured"
                                     : "Invalid CurseForge URL: %s",
                     req->url));
      cf_request_free (req);
      return;
    }

  SoupMessageHeaders *headers = soup_message_get_request_headers (msg);
  soup_message_headers_replace (headers, "x-api-key", api_key);
  soup_message_headers_replace (headers, "Accept", "application/json");

  if (req->json_body != NULL)
    {
      g_autoptr (GBytes) bytes = g_bytes_new (req->json_body, strlen (req->json_body));
      soup_message_set_request_body_from_bytes (msg, "application/json", bytes);
    }

  req->attempt++;
  soup_session_send_and_read_async (get_session (req->client), msg, G_PRIORITY_DEFAULT,
                                    nuvashalauncher_task_scope_get_cancellable (req->scope),
                                    on_cf_response, req);
}

static void
cf_flight_free (CfInFlight *flight)
{
  if (flight == NULL)
    return;
  g_clear_handle_id (&flight->retry_source_id, g_source_remove);
  g_clear_object (&flight->cancellable);
  g_clear_pointer (&flight->waiters, g_ptr_array_unref);
  g_clear_object (&flight->client);
  g_free (flight->url);
  g_free (flight);
}

static gboolean
on_cf_flight_retry_timer (gpointer user_data)
{
  CfInFlight *flight = user_data;
  flight->retry_source_id = 0;
  cf_flight_send_attempt (flight);
  return G_SOURCE_REMOVE;
}

static void
on_cf_flight_response (GObject *source, GAsyncResult *result, gpointer user_data)
{
  CfInFlight *flight = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GBytes) body =
    soup_session_send_and_read_finish (SOUP_SESSION (source), result, &error);
  SoupMessage *msg = soup_session_get_async_result_message (SOUP_SESSION (source), result);
  guint status = (body != NULL && msg != NULL) ? soup_message_get_status (msg) : 0;

  if (!nuvashalauncher_error_is_cancelled (error))
    {
      guint delay_ms = 0;
      if ((body == NULL || status == 429 || status >= 500) &&
          cf_retry_delay_ms (status, msg, flight->attempt, &delay_ms))
        {
          flight->retry_source_id = g_timeout_add (delay_ms, on_cf_flight_retry_timer, flight);
          return;
        }
    }

  if (flight->client->in_flight != NULL)
    g_hash_table_remove (flight->client->in_flight, flight->url);

  if (body != NULL && status >= 200 && status < 300)
    {
      if (flight->client->get_cache == NULL)
        flight->client->get_cache = g_hash_table_new_full (g_str_hash, g_str_equal,
                                                           g_free, cf_cache_entry_free);
      cf_cache_evict_oldest_if_full (flight->client);
      CfCacheEntry *entry = g_new0 (CfCacheEntry, 1);
      entry->body = g_bytes_ref (body);
      entry->stored_usec = g_get_monotonic_time ();
      g_hash_table_replace (flight->client->get_cache, g_strdup (flight->url), entry);
    }

  for (guint i = 0; i < flight->waiters->len; i++)
    {
      CfRequest *req = g_ptr_array_index (flight->waiters, i);
      if (g_cancellable_is_cancelled (nuvashalauncher_task_scope_get_cancellable (req->scope)))
        {
          nuvashalauncher_task_scope_return_error (
            req->scope, g_error_new_literal (G_IO_ERROR, G_IO_ERROR_CANCELLED,
                                             "Operation was cancelled"));
          cf_request_free (req);
        }
      else
        {
          cf_complete_request_with_body (req, body, error, status);
        }
    }

  cf_flight_free (flight);
}

static void
cf_flight_send_attempt (CfInFlight *flight)
{
  const char *api_key = nuvashalauncher_curseforge_client_get_api_key (flight->client);
  g_autoptr (SoupMessage) msg = soup_message_new ("GET", flight->url);
  if (msg == NULL || api_key == NULL)
    {
      if (flight->client->in_flight != NULL)
        g_hash_table_remove (flight->client->in_flight, flight->url);
      g_autoptr (GError) err = g_error_new (
        NUVASHALAUNCHER_CURSEFORGE_ERROR,
        api_key == NULL ? NUVASHALAUNCHER_CURSEFORGE_ERROR_NO_API_KEY
                        : NUVASHALAUNCHER_CURSEFORGE_ERROR_NETWORK,
        "%s", api_key == NULL ? "No CurseForge API key is configured" : "Invalid CurseForge URL");
      for (guint i = 0; i < flight->waiters->len; i++)
        cf_complete_request_with_body (g_ptr_array_index (flight->waiters, i), NULL, err, 0);
      cf_flight_free (flight);
      return;
    }

  SoupMessageHeaders *headers = soup_message_get_request_headers (msg);
  soup_message_headers_replace (headers, "x-api-key", api_key);
  soup_message_headers_replace (headers, "Accept", "application/json");
  flight->attempt++;

  soup_session_send_and_read_async (get_session (flight->client), msg, G_PRIORITY_DEFAULT,
                                    flight->cancellable,
                                    on_cf_flight_response, flight);
}

static NuvashaLauncherTaskScope *
start_cf_request_with_client (NuvashaLauncherCurseforgeClient *client,
                              const char                      *method,
                              const char                      *url,
                              const char                      *json_body,
                              CfParseFunc                      parse_func,
                              GDestroyNotify                   result_destroy,
                              gpointer                         parse_ctx,
                              GDestroyNotify                   parse_ctx_destroy,
                              GAsyncReadyCallback              callback,
                              gpointer                         user_data)
{
  NuvashaLauncherTaskScope *scope =
    nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);

  const char *api_key = nuvashalauncher_curseforge_client_get_api_key (client);
  if (api_key == NULL)
    {
      if (parse_ctx_destroy != NULL && parse_ctx != NULL)
        parse_ctx_destroy (parse_ctx);
      nuvashalauncher_task_scope_return_error_deferred (
        scope,
        g_error_new_literal (NUVASHALAUNCHER_CURSEFORGE_ERROR,
                             NUVASHALAUNCHER_CURSEFORGE_ERROR_NO_API_KEY,
                             "No CurseForge API key is configured"));
      return scope;
    }

  /* Serve fresh GET responses from the in-memory cache to avoid CurseForge's
   * ~2s TTFB on repeated category/search/file/description lookups. */
  if (g_str_equal (method, "GET") && client->get_cache != NULL)
    {
      CfCacheEntry *cached = g_hash_table_lookup (client->get_cache, url);
      if (cached != NULL &&
          (g_get_monotonic_time () - cached->stored_usec) < CF_CACHE_TTL_USEC)
        {
          gsize len = 0;
          const char *data = g_bytes_get_data (cached->body, &len);
          g_autoptr (GError) parse_err = NULL;
          gpointer parsed = parse_func (data != NULL ? data : "", (gssize) len,
                                        parse_ctx, &parse_err);
          if (parse_ctx_destroy != NULL && parse_ctx != NULL)
            parse_ctx_destroy (parse_ctx);
          if (parsed != NULL)
            nuvashalauncher_task_scope_return_pointer_deferred (scope, parsed, result_destroy);
          else
            nuvashalauncher_task_scope_return_error_deferred (scope, g_steal_pointer (&parse_err));
          return scope;
        }
    }

  CfRequest *req = g_new0 (CfRequest, 1);
  req->client = g_object_ref (client);
  req->scope = nuvashalauncher_task_scope_ref (scope);
  req->method = g_strdup (method);
  req->url = g_strdup (url);
  req->json_body = g_strdup (json_body);
  req->cache_key = g_str_equal (method, "GET") ? g_strdup (url) : NULL;
  req->parse_func = parse_func;
  req->result_destroy = result_destroy;
  req->parse_ctx = parse_ctx;
  req->parse_ctx_destroy = parse_ctx_destroy;

  /* Coalesce identical in-flight GET requests. */
  if (g_str_equal (method, "GET"))
    {
      if (client->in_flight == NULL)
        client->in_flight = g_hash_table_new (g_str_hash, g_str_equal);
      CfInFlight *existing = g_hash_table_lookup (client->in_flight, url);
      if (existing != NULL)
        {
          g_ptr_array_add (existing->waiters, req);
          return scope;
        }
      CfInFlight *flight = g_new0 (CfInFlight, 1);
      flight->client = g_object_ref (client);
      flight->url = g_strdup (url);
      flight->waiters = g_ptr_array_new ();
      flight->cancellable = g_cancellable_new ();
      g_ptr_array_add (flight->waiters, req);
      g_hash_table_insert (client->in_flight, flight->url, flight);
      cf_flight_send_attempt (flight);
      return scope;
    }

  cf_send_attempt (req);
  return scope;
}

static NuvashaLauncherTaskScope *
start_cf_request (const char         *method,
                  const char         *url,
                  const char         *json_body,
                  CfParseFunc         parse_func,
                  GDestroyNotify      result_destroy,
                  gpointer            parse_ctx,
                  GDestroyNotify      parse_ctx_destroy,
                  GAsyncReadyCallback callback,
                  gpointer            user_data)
{
  return start_cf_request_with_client (
    nuvashalauncher_curseforge_client_get_default (),
    method, url, json_body, parse_func, result_destroy,
    parse_ctx, parse_ctx_destroy, callback, user_data);
}

static gpointer
parse_search_cb (const char *json, gssize length, gpointer ctx G_GNUC_UNUSED, GError **error)
{
  return nuvashalauncher_curseforge_parse_search (json, length, error);
}

NuvashaLauncherTaskScope *
nuvashalauncher_curseforge_search_async (const NuvashaLauncherCurseforgeSearchQuery *query,
                                         GAsyncReadyCallback                         callback,
                                         gpointer                                    user_data)
{
  g_return_val_if_fail (query != NULL, NULL);

  guint class_id = nuvashalauncher_curseforge_class_id_for_type (query->type);
  guint page_size = query->page_size > 0 ? MIN (query->page_size, 50U) : 20U;
  guint index = query->index;
  if (index >= NUVASHALAUNCHER_CURSEFORGE_MAX_RESULTS)
    {
      NuvashaLauncherTaskScope *scope =
        nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
      NuvashaLauncherCurseforgeSearchResult *empty =
        g_new0 (NuvashaLauncherCurseforgeSearchResult, 1);
      empty->projects = g_ptr_array_new_with_free_func (
        (GDestroyNotify) nuvashalauncher_curseforge_project_free);
      empty->index = index;
      empty->page_size = page_size;
      nuvashalauncher_task_scope_return_pointer_deferred (
        scope, empty, (GDestroyNotify) nuvashalauncher_curseforge_search_result_free);
      return scope;
    }
  if (index + page_size > NUVASHALAUNCHER_CURSEFORGE_MAX_RESULTS)
    page_size = NUVASHALAUNCHER_CURSEFORGE_MAX_RESULTS - index;

  g_autoptr (GString) url = g_string_new (nuvashalauncher_curseforge_get_base_url ());
  g_string_append_printf (url, "/mods/search?gameId=%u&classId=%u&index=%u&pageSize=%u&sortOrder=desc",
                          NUVASHALAUNCHER_CURSEFORGE_GAME_ID, class_id, index, page_size);

  if (query->sort_field > 0)
    g_string_append_printf (url, "&sortField=%u", query->sort_field);

  if (query->query != NULL && query->query[0] != '\0')
    {
      g_autofree char *escaped = g_uri_escape_string (query->query, NULL, FALSE);
      g_string_append_printf (url, "&searchFilter=%s", escaped);
    }

  if (query->minecraft_version != NULL && query->minecraft_version[0] != '\0')
    {
      g_autofree char *escaped = g_uri_escape_string (query->minecraft_version, NULL, FALSE);
      g_string_append_printf (url, "&gameVersion=%s", escaped);
    }

  /* Only mods and modpacks carry modLoaderType tags on CurseForge.
   * On legacy Minecraft (< 1.14) with Forge, omit modLoaderType because many
   * older Forge mods are untagged in CurseForge metadata. */
  if (query->type == NUVASHALAUNCHER_CONTENT_MOD ||
      query->type == NUVASHALAUNCHER_CONTENT_MODPACK)
    {
      gboolean legacy = nuvashalauncher_curseforge_mc_version_is_legacy (query->minecraft_version);
      gboolean is_1201 = (g_strcmp0 (query->minecraft_version, "1.20.1") == 0);
      g_autoptr (GArray) ids = g_array_new (FALSE, FALSE, sizeof (guint));
      gboolean has_legacy_forge = FALSE;

      if (query->loaders != NULL)
        {
          for (guint i = 0; i < query->loaders->len; i++)
            {
              guint lt = nuvashalauncher_curseforge_loader_type_from_string (
                g_ptr_array_index (query->loaders, i));
              if (lt == 1 && legacy)
                {
                  has_legacy_forge = TRUE;
                  break;
                }
              if (lt > 0)
                {
                  g_array_append_val (ids, lt);
                  if (lt == 5) { guint f = 4; g_array_append_val (ids, f); }
                  if (lt == 6 && is_1201) { guint fg = 1; g_array_append_val (ids, fg); }
                }
            }
        }
      else
        {
          guint lt = nuvashalauncher_curseforge_loader_type_from_string (query->loader);
          if (lt == 1 && legacy)
            has_legacy_forge = TRUE;
          else if (lt > 0)
            {
              g_array_append_val (ids, lt);
              if (lt == 5) { guint f = 4; g_array_append_val (ids, f); }
              if (lt == 6 && is_1201) { guint fg = 1; g_array_append_val (ids, fg); }
            }
        }

      if (!has_legacy_forge)
        {
          /* Deduplicate loader IDs. */
          g_autoptr (GArray) uniq = g_array_new (FALSE, FALSE, sizeof (guint));
          for (guint i = 0; i < ids->len; i++)
            {
              guint v = g_array_index (ids, guint, i);
              gboolean dup = FALSE;
              for (guint j = 0; j < uniq->len; j++)
                if (g_array_index (uniq, guint, j) == v) { dup = TRUE; break; }
              if (!dup)
                g_array_append_val (uniq, v);
            }
          if (uniq->len == 1)
            {
              g_string_append_printf (url, "&modLoaderType=%u", g_array_index (uniq, guint, 0));
            }
          else if (uniq->len > 1)
            {
              g_string_append (url, "&modLoaderTypes=%5B");
              for (guint i = 0; i < uniq->len; i++)
                {
                  if (i > 0)
                    g_string_append_c (url, ',');
                  g_string_append_printf (url, "%u", g_array_index (uniq, guint, i));
                }
              g_string_append (url, "%5D");
            }
        }
    }

  if (query->category_ids != NULL && query->category_ids->len > 0)
    {
      guint added = 0;
      for (guint i = 0; i < query->category_ids->len; i++)
        {
          const char *cid = g_ptr_array_index (query->category_ids, i);
          if (cid == NULL || cid[0] == '\0')
            continue;
          gboolean digits = TRUE;
          for (const char *p = cid; *p != '\0'; p++)
            if (!g_ascii_isdigit (*p)) { digits = FALSE; break; }
          if (!digits)
            continue;
          if (added == 0)
            g_string_append (url, "&categoryIds=%5B");
          else
            g_string_append_c (url, ',');
          g_string_append (url, cid);
          added++;
        }
      if (added > 0)
        g_string_append (url, "%5D");
    }

  return start_cf_request ("GET", url->str, NULL, parse_search_cb,
                           (GDestroyNotify) nuvashalauncher_curseforge_search_result_free,
                           NULL, NULL, callback, user_data);
}

NuvashaLauncherCurseforgeSearchResult *
nuvashalauncher_curseforge_search_finish (GAsyncResult *result, GError **error)
{
  return g_task_propagate_pointer (G_TASK (result), error);
}

typedef struct {
  char *mc_version;
  char *loader;
} FilesCtx;

static void
files_ctx_free (gpointer data)
{
  FilesCtx *c = data;
  g_free (c->mc_version);
  g_free (c->loader);
  g_free (c);
}

static gpointer
parse_files_cb (const char *json, gssize length, gpointer ctx, GError **error)
{
  FilesCtx *c = ctx;
  return nuvashalauncher_curseforge_parse_files (json, length,
                                                 c != NULL ? c->mc_version : NULL,
                                                 c != NULL ? c->loader : NULL,
                                                 error);
}

NuvashaLauncherTaskScope *
nuvashalauncher_curseforge_files_async (guint               mod_id,
                                        const char         *minecraft_version,
                                        const char         *loader,
                                        GAsyncReadyCallback callback,
                                        gpointer            user_data)
{
  g_autoptr (GString) url = g_string_new (nuvashalauncher_curseforge_get_base_url ());
  g_string_append_printf (url, "/mods/%u/files?pageSize=10000", mod_id);

  if (minecraft_version != NULL && minecraft_version[0] != '\0')
    {
      g_autofree char *escaped = g_uri_escape_string (minecraft_version, NULL, FALSE);
      g_string_append_printf (url, "&gameVersion=%s", escaped);
    }

  /* Omit modLoaderType when multiple loaders are compatible (Quilt->Fabric,
   * NeoForge 1.20.1->Forge) or on legacy Forge (<1.14); client-side
   * file_matches_mc_and_loader() performs the exact filter. */
  guint loader_type = nuvashalauncher_curseforge_loader_type_from_string (loader);
  gboolean multi_compat = (loader_type == 5) ||
                          (loader_type == 6 && g_strcmp0 (minecraft_version, "1.20.1") == 0);
  if (loader_type > 0 && !multi_compat &&
      !(loader_type == 1 && nuvashalauncher_curseforge_mc_version_is_legacy (minecraft_version)))
    {
      g_string_append_printf (url, "&modLoaderType=%u", loader_type);
    }

  FilesCtx *ctx = g_new0 (FilesCtx, 1);
  ctx->mc_version = g_strdup (minecraft_version);
  ctx->loader = g_strdup (loader);

  return start_cf_request ("GET", url->str, NULL, parse_files_cb,
                           (GDestroyNotify) g_ptr_array_unref,
                           ctx, files_ctx_free, callback, user_data);
}

GPtrArray *
nuvashalauncher_curseforge_files_finish (GAsyncResult *result, GError **error)
{
  return g_task_propagate_pointer (G_TASK (result), error);
}

static gpointer
parse_categories_cb (const char *json, gssize length, gpointer ctx, GError **error)
{
  guint class_id = GPOINTER_TO_UINT (ctx);
  return nuvashalauncher_curseforge_parse_categories (json, length, class_id, error);
}

NuvashaLauncherTaskScope *
nuvashalauncher_curseforge_categories_async (NuvashaLauncherContentType type,
                                             GAsyncReadyCallback        callback,
                                             gpointer                   user_data)
{
  guint class_id = nuvashalauncher_curseforge_class_id_for_type (type);
  g_autofree char *url = g_strdup_printf ("%s/categories?gameId=%u&classId=%u",
                                          nuvashalauncher_curseforge_get_base_url (),
                                          NUVASHALAUNCHER_CURSEFORGE_GAME_ID, class_id);

  return start_cf_request ("GET", url, NULL, parse_categories_cb,
                           (GDestroyNotify) g_ptr_array_unref,
                           GUINT_TO_POINTER (class_id), NULL, callback, user_data);
}

GPtrArray *
nuvashalauncher_curseforge_categories_finish (GAsyncResult *result, GError **error)
{
  return g_task_propagate_pointer (G_TASK (result), error);
}

typedef struct {
  NuvashaLauncherTaskScope *scope;
  NuvashaLauncherTaskScope *active;
  char *url;
  char *json_key;
  guint32 *ids;
  gsize count;
  gsize offset;
  CfParseFunc parse_func;
  GPtrArray *accum;
} CfChunkedBatch;

static void
cf_chunked_batch_free (CfChunkedBatch *b)
{
  if (b == NULL)
    return;
  g_clear_pointer (&b->active, nuvashalauncher_task_scope_unref);
  g_clear_pointer (&b->scope, nuvashalauncher_task_scope_unref);
  g_clear_pointer (&b->accum, g_ptr_array_unref);
  g_free (b->url);
  g_free (b->json_key);
  g_free (b->ids);
  g_free (b);
}

static void cf_chunked_batch_next (CfChunkedBatch *b);

static void
on_cf_chunk_done (GObject *source G_GNUC_UNUSED, GAsyncResult *res, gpointer user_data)
{
  CfChunkedBatch *b = user_data;
  g_clear_pointer (&b->active, nuvashalauncher_task_scope_unref);

  g_autoptr (GError) err = NULL;
  g_autoptr (GPtrArray) chunk = g_task_propagate_pointer (G_TASK (res), &err);
  if (chunk == NULL)
    {
      nuvashalauncher_task_scope_return_error (b->scope, g_steal_pointer (&err));
      cf_chunked_batch_free (b);
      return;
    }

  for (guint i = 0; i < chunk->len; i++)
    g_ptr_array_add (b->accum, g_steal_pointer (&g_ptr_array_index (chunk, i)));

  cf_chunked_batch_next (b);
}

static void
cf_chunked_batch_next (CfChunkedBatch *b)
{
  if (g_cancellable_is_cancelled (nuvashalauncher_task_scope_get_cancellable (b->scope)))
    {
      nuvashalauncher_task_scope_return_error (
        b->scope, g_error_new_literal (G_IO_ERROR, G_IO_ERROR_CANCELLED,
                                       "Operation was cancelled"));
      cf_chunked_batch_free (b);
      return;
    }

  if (b->offset >= b->count)
    {
      GPtrArray *out = g_steal_pointer (&b->accum);
      nuvashalauncher_task_scope_return_pointer (b->scope, out, (GDestroyNotify) g_ptr_array_unref);
      cf_chunked_batch_free (b);
      return;
    }

  gsize n = MIN ((gsize) CF_BATCH_CHUNK_SIZE, b->count - b->offset);
  g_autoptr (GString) body = g_string_new ("{\"");
  g_string_append (body, b->json_key);
  g_string_append (body, "\":[");
  for (gsize i = 0; i < n; i++)
    {
      if (i > 0)
        g_string_append_c (body, ',');
      g_string_append_printf (body, "%u", b->ids[b->offset + i]);
    }
  g_string_append (body, "]}");
  b->offset += n;

  b->active = start_cf_request ("POST", b->url, body->str, b->parse_func,
                                (GDestroyNotify) g_ptr_array_unref,
                                NULL, NULL, on_cf_chunk_done, b);
  nuvashalauncher_task_scope_follow_cancellable (
    b->active, nuvashalauncher_task_scope_get_cancellable (b->scope));
}

static NuvashaLauncherTaskScope *
start_cf_chunked_batch (const char         *url,
                        const char         *json_key,
                        const guint32      *ids,
                        gsize               count,
                        CfParseFunc         parse_func,
                        GDestroyNotify      elem_free,
                        GAsyncReadyCallback callback,
                        gpointer            user_data)
{
  if (count <= CF_BATCH_CHUNK_SIZE)
    {
      g_autoptr (GString) body = g_string_new ("{\"");
      g_string_append (body, json_key);
      g_string_append (body, "\":[");
      for (gsize i = 0; i < count; i++)
        {
          if (i > 0)
            g_string_append_c (body, ',');
          g_string_append_printf (body, "%u", ids[i]);
        }
      g_string_append (body, "]}");
      return start_cf_request ("POST", url, body->str, parse_func,
                               (GDestroyNotify) g_ptr_array_unref,
                               NULL, NULL, callback, user_data);
    }

  NuvashaLauncherTaskScope *scope =
    nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
  CfChunkedBatch *b = g_new0 (CfChunkedBatch, 1);
  b->scope = nuvashalauncher_task_scope_ref (scope);
  b->url = g_strdup (url);
  b->json_key = g_strdup (json_key);
  b->ids = g_memdup2 (ids, count * sizeof (guint32));
  b->count = count;
  b->parse_func = parse_func;
  b->accum = g_ptr_array_new_with_free_func (elem_free);
  cf_chunked_batch_next (b);
  return scope;
}

static gpointer
parse_fingerprints_cb (const char *json, gssize length, gpointer ctx G_GNUC_UNUSED, GError **error)
{
  return nuvashalauncher_curseforge_parse_fingerprints (json, length, error);
}

NuvashaLauncherTaskScope *
nuvashalauncher_curseforge_fingerprints_async (const guint32      *fingerprints,
                                               gsize               count,
                                               GAsyncReadyCallback callback,
                                               gpointer            user_data)
{
  g_return_val_if_fail (count == 0 || fingerprints != NULL, NULL);

  if (count == 0)
    {
      NuvashaLauncherTaskScope *scope =
        nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
      GPtrArray *empty = g_ptr_array_new_with_free_func (
        (GDestroyNotify) nuvashalauncher_curseforge_fingerprint_match_free);
      nuvashalauncher_task_scope_return_pointer_deferred (
        scope, empty, (GDestroyNotify) g_ptr_array_unref);
      return scope;
    }

  g_autofree char *url = g_strdup_printf ("%s/fingerprints/%u",
                                          nuvashalauncher_curseforge_get_base_url (),
                                          NUVASHALAUNCHER_CURSEFORGE_GAME_ID);
  return start_cf_chunked_batch (url, "fingerprints", fingerprints, count,
                                 parse_fingerprints_cb,
                                 (GDestroyNotify) nuvashalauncher_curseforge_fingerprint_match_free,
                                 callback, user_data);
}

GPtrArray *
nuvashalauncher_curseforge_fingerprints_finish (GAsyncResult *result, GError **error)
{
  return g_task_propagate_pointer (G_TASK (result), error);
}

NuvashaLauncherTaskScope *
nuvashalauncher_curseforge_get_files_batch_async (const guint        *file_ids,
                                                  gsize               count,
                                                  GAsyncReadyCallback callback,
                                                  gpointer            user_data)
{
  g_return_val_if_fail (count == 0 || file_ids != NULL, NULL);

  if (count == 0)
    {
      NuvashaLauncherTaskScope *scope =
        nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
      GPtrArray *empty = g_ptr_array_new_with_free_func (
        (GDestroyNotify) nuvashalauncher_curseforge_file_free);
      nuvashalauncher_task_scope_return_pointer_deferred (
        scope, empty, (GDestroyNotify) g_ptr_array_unref);
      return scope;
    }

  g_autofree char *url = g_strdup_printf ("%s/mods/files",
                                          nuvashalauncher_curseforge_get_base_url ());
  return start_cf_chunked_batch (url, "fileIds", file_ids, count,
                                 parse_files_cb,
                                 (GDestroyNotify) nuvashalauncher_curseforge_file_free,
                                 callback, user_data);
}

GPtrArray *
nuvashalauncher_curseforge_get_files_batch_finish (GAsyncResult *result, GError **error)
{
  return g_task_propagate_pointer (G_TASK (result), error);
}

static gpointer
parse_mods_batch_cb (const char *json, gssize length, gpointer ctx G_GNUC_UNUSED, GError **error)
{
  g_autoptr (NuvashaLauncherCurseforgeSearchResult) res =
    nuvashalauncher_curseforge_parse_search (json, length, error);
  if (res == NULL)
    return NULL;
  return g_steal_pointer (&res->projects);
}

NuvashaLauncherTaskScope *
nuvashalauncher_curseforge_mods_by_ids_async (const guint        *mod_ids,
                                              gsize               count,
                                              GAsyncReadyCallback callback,
                                              gpointer            user_data)
{
  g_return_val_if_fail (count == 0 || mod_ids != NULL, NULL);

  if (count == 0)
    {
      NuvashaLauncherTaskScope *scope =
        nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
      GPtrArray *empty = g_ptr_array_new_with_free_func (
        (GDestroyNotify) nuvashalauncher_curseforge_project_free);
      nuvashalauncher_task_scope_return_pointer_deferred (
        scope, empty, (GDestroyNotify) g_ptr_array_unref);
      return scope;
    }

  g_autofree char *url = g_strdup_printf ("%s/mods",
                                          nuvashalauncher_curseforge_get_base_url ());
  return start_cf_chunked_batch (url, "modIds", mod_ids, count,
                                 parse_mods_batch_cb,
                                 (GDestroyNotify) nuvashalauncher_curseforge_project_free,
                                 callback, user_data);
}

GPtrArray *
nuvashalauncher_curseforge_mods_by_ids_finish (GAsyncResult *result, GError **error)
{
  return g_task_propagate_pointer (G_TASK (result), error);
}

static gpointer
parse_description_cb (const char *json, gssize length, gpointer ctx G_GNUC_UNUSED, GError **error)
{
  g_autoptr (JsonParser) parser = json_parser_new ();
  if (!json_parser_load_from_data (parser, json, length, error))
    return NULL;

  JsonNode *root = json_parser_get_root (parser);
  if (root == NULL || !JSON_NODE_HOLDS_OBJECT (root))
    return g_strdup ("");

  JsonObject *obj = json_node_get_object (root);
  if (!json_object_has_member (obj, "data"))
    return g_strdup ("");

  JsonNode *data_node = json_object_get_member (obj, "data");
  if (data_node == NULL || !JSON_NODE_HOLDS_VALUE (data_node) ||
      json_node_get_value_type (data_node) != G_TYPE_STRING)
    return g_strdup ("");

  const char *html = json_node_get_string (data_node);
  return nuvashalauncher_curseforge_sanitize_html (html);
}

NuvashaLauncherTaskScope *
nuvashalauncher_curseforge_description_async (guint               mod_id,
                                              GAsyncReadyCallback callback,
                                              gpointer            user_data)
{
  g_autofree char *url = g_strdup_printf ("%s/mods/%u/description",
                                          nuvashalauncher_curseforge_get_base_url (),
                                          mod_id);
  return start_cf_request ("GET", url, NULL, parse_description_cb, g_free,
                           NULL, NULL, callback, user_data);
}

char *
nuvashalauncher_curseforge_description_finish (GAsyncResult *result, GError **error)
{
  return g_task_propagate_pointer (G_TASK (result), error);
}

NuvashaLauncherTaskScope *
nuvashalauncher_curseforge_file_changelog_async (guint               mod_id,
                                                 guint               file_id,
                                                 GAsyncReadyCallback callback,
                                                 gpointer            user_data)
{
  g_autofree char *url = g_strdup_printf ("%s/mods/%u/files/%u/changelog",
                                          nuvashalauncher_curseforge_get_base_url (),
                                          mod_id, file_id);
  return start_cf_request ("GET", url, NULL, parse_description_cb, g_free,
                           NULL, NULL, callback, user_data);
}

char *
nuvashalauncher_curseforge_file_changelog_finish (GAsyncResult *result, GError **error)
{
  return g_task_propagate_pointer (G_TASK (result), error);
}
