/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* CurseForge Core API v1 async HTTP requests (GET & batch POST). */

#include "config.h"
#include "curseforge.h"
#include "app/errors.h"
#include "download/cache.h"
#include "download/download.h"
#include "download/downloads.h"
#include "util/fs.h"
#include "util/json.h"
#include "util/task.h"

#include <string.h>

#ifdef NUVASHALAUNCHER_CURSEFORGE_API_KEY
static const char *default_api_key = NUVASHALAUNCHER_CURSEFORGE_API_KEY;
#else
static const char *default_api_key = NULL;
#endif

#define CF_BATCH_CHUNK_SIZE 100u

struct _NuvashaLauncherCurseforgeClient {
  GObject parent_instance;

  char *custom_api_key;
  char *custom_base_url;
  GHashTable *in_flight; /* flight key -> CfInFlight* */
};

G_DEFINE_FINAL_TYPE (NuvashaLauncherCurseforgeClient, nuvashalauncher_curseforge_client,
                     G_TYPE_OBJECT)

static NuvashaLauncherCurseforgeClient *default_cf_client = NULL;

static void
nuvashalauncher_curseforge_client_dispose (GObject *object)
{
  NuvashaLauncherCurseforgeClient *self = NUVASHALAUNCHER_CURSEFORGE_CLIENT (object);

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

  g_autofree char *api_dir =
    nuvashalauncher_cache_get_provider_api_directory (NUVASHALAUNCHER_CACHE_PROVIDER_CURSEFORGE);
  nuvashalauncher_fs_remove_tree (api_dir);
}

void
nuvashalauncher_curseforge_client_set_api_key (NuvashaLauncherCurseforgeClient *self,
                                               const char                      *api_key)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_CURSEFORGE_CLIENT (self));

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

typedef gpointer (*CfParseFunc) (const char *json, gssize length, gpointer ctx, GError **error);

typedef struct _CfInFlight CfInFlight;

typedef struct {
  NuvashaLauncherTaskScope *scope;
  GCancellable *cancellable;
  gulong cancel_id;
  CfInFlight *flight;
  CfParseFunc parse_func;
  GDestroyNotify result_destroy;
  gpointer parse_ctx;
  GDestroyNotify parse_ctx_destroy;
} CfRequest;

struct _CfInFlight {
  NuvashaLauncherCurseforgeClient *client;
  char *key;
  char *url;
  char *json_body;
  char *api_key;
  GPtrArray *waiters; /* CfRequest* */
  NuvashaLauncherTaskScope *download_scope;
  gboolean finished;
};

static void
cf_request_free (CfRequest *req)
{
  if (req == NULL)
    return;
  if (req->cancellable != NULL && req->cancel_id != 0)
    g_cancellable_disconnect (req->cancellable, req->cancel_id);
  g_clear_object (&req->cancellable);
  if (req->parse_ctx_destroy != NULL && req->parse_ctx != NULL)
    req->parse_ctx_destroy (req->parse_ctx);
  g_clear_pointer (&req->scope, nuvashalauncher_task_scope_unref);
  g_free (req);
}

static void
cf_flight_free (CfInFlight *flight)
{
  if (flight == NULL)
    return;
  g_clear_pointer (&flight->download_scope, nuvashalauncher_task_scope_unref);
  g_clear_pointer (&flight->waiters, g_ptr_array_unref);
  g_clear_object (&flight->client);
  g_free (flight->key);
  g_free (flight->url);
  g_free (flight->json_body);
  g_free (flight->api_key);
  g_free (flight);
}

static void
on_cf_waiter_cancelled (GCancellable *cancellable G_GNUC_UNUSED, gpointer user_data)
{
  CfRequest *req = user_data;
  CfInFlight *flight = req->flight;

  if (flight == NULL || flight->finished || flight->download_scope == NULL)
    return;

  for (guint i = 0; i < flight->waiters->len; i++)
    {
      CfRequest *w = g_ptr_array_index (flight->waiters, i);
      if (!g_cancellable_is_cancelled (w->cancellable))
        return;
    }

  nuvashalauncher_task_scope_cancel (flight->download_scope);
}

static GError *
cf_wrap_download_error (const GError *error)
{
  if (error == NULL)
    return g_error_new_literal (NUVASHALAUNCHER_CURSEFORGE_ERROR,
                                NUVASHALAUNCHER_CURSEFORGE_ERROR_NETWORK,
                                "CurseForge request failed");

  if (nuvashalauncher_error_is_cancelled (error) ||
      g_error_matches (error, NUVASHALAUNCHER_DOWNLOAD_ERROR,
                       NUVASHALAUNCHER_DOWNLOAD_ERROR_CANCELLED))
    return g_error_new_literal (G_IO_ERROR, G_IO_ERROR_CANCELLED,
                                "Operation was cancelled");

  if (g_error_matches (error, NUVASHALAUNCHER_DOWNLOAD_ERROR,
                       NUVASHALAUNCHER_DOWNLOAD_ERROR_RATE_LIMITED))
    return g_error_new_literal (NUVASHALAUNCHER_CURSEFORGE_ERROR,
                                NUVASHALAUNCHER_CURSEFORGE_ERROR_RATE_LIMIT,
                                "CurseForge API rate limit exceeded");

  if (nuvashalauncher_download_error_is_http_not_found (error))
    return g_error_new_literal (NUVASHALAUNCHER_CURSEFORGE_ERROR,
                                NUVASHALAUNCHER_CURSEFORGE_ERROR_NOT_FOUND,
                                "CurseForge resource not found");

  if (g_error_matches (error, NUVASHALAUNCHER_DOWNLOAD_ERROR,
                       NUVASHALAUNCHER_DOWNLOAD_ERROR_HTTP))
    return g_error_new (NUVASHALAUNCHER_CURSEFORGE_ERROR,
                        NUVASHALAUNCHER_CURSEFORGE_ERROR_HTTP,
                        "%s", error->message);

  if (error->domain == JSON_PARSER_ERROR ||
      g_error_matches (error, NUVASHALAUNCHER_DOWNLOAD_ERROR,
                       NUVASHALAUNCHER_DOWNLOAD_ERROR_INVALID))
    return g_error_new (NUVASHALAUNCHER_CURSEFORGE_ERROR,
                        NUVASHALAUNCHER_CURSEFORGE_ERROR_PARSE,
                        "%s", error->message);

  return g_error_new (NUVASHALAUNCHER_CURSEFORGE_ERROR,
                      NUVASHALAUNCHER_CURSEFORGE_ERROR_NETWORK,
                      "CurseForge request failed: %s", error->message);
}

static void
on_cf_flight_done (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer user_data)
{
  CfInFlight *flight = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (JsonParser) parser = nuvashalauncher_download_json_finish (result, &error);
  g_autofree char *json_str = NULL;
  gsize json_len = 0;
  gboolean discard_cache = FALSE;

  flight->finished = TRUE;
  if (flight->client->in_flight != NULL &&
      g_hash_table_lookup (flight->client->in_flight, flight->key) == flight)
    g_hash_table_remove (flight->client->in_flight, flight->key);

  if (parser != NULL)
    {
      JsonNode *root = json_parser_get_root (parser);
      if (root != NULL)
        {
          json_str = json_to_string (root, FALSE);
          if (json_str != NULL)
            json_len = strlen (json_str);
        }
    }

  for (guint i = 0; i < flight->waiters->len; i++)
    {
      CfRequest *req = g_ptr_array_index (flight->waiters, i);
      req->flight = NULL;

      if (g_cancellable_is_cancelled (req->cancellable))
        {
          nuvashalauncher_task_scope_return_error (
            req->scope, g_error_new_literal (G_IO_ERROR, G_IO_ERROR_CANCELLED,
                                             "Operation was cancelled"));
          cf_request_free (req);
          continue;
        }

      if (parser == NULL)
        {
          nuvashalauncher_task_scope_return_error (req->scope, cf_wrap_download_error (error));
          cf_request_free (req);
          continue;
        }

      if (json_str == NULL)
        {
          discard_cache = TRUE;
          nuvashalauncher_task_scope_return_error (
            req->scope,
            g_error_new_literal (NUVASHALAUNCHER_CURSEFORGE_ERROR,
                                 NUVASHALAUNCHER_CURSEFORGE_ERROR_PARSE,
                                 "CurseForge response holds no JSON"));
          cf_request_free (req);
          continue;
        }

      g_autoptr (GError) parse_err = NULL;
      gpointer parsed = req->parse_func (json_str, (gssize) json_len, req->parse_ctx, &parse_err);
      if (parsed == NULL)
        {
          discard_cache = TRUE;
          nuvashalauncher_task_scope_return_error (
            req->scope,
            parse_err != NULL
              ? g_steal_pointer (&parse_err)
              : g_error_new_literal (NUVASHALAUNCHER_CURSEFORGE_ERROR,
                                     NUVASHALAUNCHER_CURSEFORGE_ERROR_PARSE,
                                     "CurseForge response could not be parsed"));
        }
      else
        {
          nuvashalauncher_task_scope_return_pointer (req->scope, parsed, req->result_destroy);
        }

      cf_request_free (req);
    }

  if (discard_cache)
    nuvashalauncher_download_discard_cached_json_for_provider (
      NUVASHALAUNCHER_CACHE_PROVIDER_CURSEFORGE, flight->url, flight->json_body,
      NUVASHALAUNCHER_CURSEFORGE_API_KEY_HEADER, flight->api_key);

  cf_flight_free (flight);
}

static char *
cf_build_flight_key (const char *method, const char *url,
                     const char *json_body, const char *api_key)
{
  g_autofree char *key_digest =
    g_compute_checksum_for_string (G_CHECKSUM_SHA256, api_key, -1);
  return g_strdup_printf ("%s\n%s\n%s\n%s",
                          method, url, key_digest,
                          json_body != NULL ? json_body : "");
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

  CfRequest *req = g_new0 (CfRequest, 1);
  req->scope = nuvashalauncher_task_scope_ref (scope);
  req->cancellable = g_object_ref (nuvashalauncher_task_scope_get_cancellable (scope));
  req->parse_func = parse_func;
  req->result_destroy = result_destroy;
  req->parse_ctx = parse_ctx;
  req->parse_ctx_destroy = parse_ctx_destroy;

  g_autofree char *flight_key = cf_build_flight_key (method, url, json_body, api_key);

  if (client->in_flight == NULL)
    client->in_flight = g_hash_table_new (g_str_hash, g_str_equal);

  CfInFlight *existing = g_hash_table_lookup (client->in_flight, flight_key);
  if (existing != NULL)
    {
      req->flight = existing;
      req->cancel_id = g_cancellable_connect (
        req->cancellable, G_CALLBACK (on_cf_waiter_cancelled), req, NULL);
      g_ptr_array_add (existing->waiters, req);
      return scope;
    }

  CfInFlight *flight = g_new0 (CfInFlight, 1);
  flight->client = g_object_ref (client);
  flight->key = g_steal_pointer (&flight_key);
  flight->url = g_strdup (url);
  flight->json_body = g_strdup (json_body);
  flight->api_key = g_strdup (api_key);
  flight->waiters = g_ptr_array_new ();

  req->flight = flight;
  req->cancel_id = g_cancellable_connect (
    req->cancellable, G_CALLBACK (on_cf_waiter_cancelled), req, NULL);
  g_ptr_array_add (flight->waiters, req);

  g_hash_table_insert (client->in_flight, flight->key, flight);
  flight->download_scope = nuvashalauncher_download_json_api_cached_async (
    nuvashalauncher_downloads_get_service (),
    NUVASHALAUNCHER_CACHE_PROVIDER_CURSEFORGE,
    url, json_body, NULL, NUVASHALAUNCHER_CURSEFORGE_API_KEY_HEADER, api_key,
    on_cf_flight_done, flight);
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

static void
append_text_filter (GString *url, const char *key, const char *value)
{
  if (value == NULL || !*value)
    return;
  g_string_append_printf (url, "&%s=", key);
  g_string_append_uri_escaped (url, value, NULL, FALSE);
}

static void
add_loader_id (GPtrArray *ids, guint id)
{
  if (id != 0 && !g_ptr_array_find (ids, GUINT_TO_POINTER (id), NULL))
    g_ptr_array_add (ids, GUINT_TO_POINTER (id));
}

/* Search supports several IDs. File listings only support one, so leave
 * broader queries to the client-side compatibility check. */
static void
append_loader_filter (GString *url, const char *minecraft, const char *loader,
                      GPtrArray *loaders, gboolean allow_multiple)
{
  g_autoptr (GPtrArray) ids = g_ptr_array_new ();
  guint count = loaders != NULL ? loaders->len : 1;
  for (guint i = 0; i < count; i++)
    {
      const char *name = loaders != NULL ? g_ptr_array_index (loaders, i) : loader;
      guint id = nuvashalauncher_curseforge_loader_type_from_string (name);
      /* Older Forge mods frequently have no loader tag. */
      if (id == CF_LOADER_FORGE && nuvashalauncher_curseforge_mc_version_is_legacy (minecraft))
        return;
      add_loader_id (ids, id);
      if (id == CF_LOADER_QUILT)
        add_loader_id (ids, CF_LOADER_FABRIC);
      if (id == CF_LOADER_NEOFORGE && g_strcmp0 (minecraft, "1.20.1") == 0)
        add_loader_id (ids, CF_LOADER_FORGE);
    }

  if (ids->len == 1)
    g_string_append_printf (url, "&modLoaderType=%u", GPOINTER_TO_UINT (ids->pdata[0]));
  else if (allow_multiple && ids->len > 1)
    {
      g_string_append (url, "&modLoaderTypes=%5B");
      for (guint i = 0; i < ids->len; i++)
        g_string_append_printf (url, "%s%u", i ? "," : "", GPOINTER_TO_UINT (ids->pdata[i]));
      g_string_append (url, "%5D");
    }
}

static void
append_category_filter (GString *url, GPtrArray *categories)
{
  gboolean added = FALSE;
  for (guint i = 0; categories != NULL && i < categories->len; i++)
    {
      const char *id = g_ptr_array_index (categories, i);
      if (id == NULL || !*id || id[strspn (id, "0123456789")])
        continue;
      g_string_append (url, added ? "," : "&categoryIds=%5B");
      g_string_append (url, id);
      added = TRUE;
    }
  if (added)
    g_string_append (url, "%5D");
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
  page_size = MIN (page_size, NUVASHALAUNCHER_CURSEFORGE_MAX_RESULTS - index);

  g_autoptr (GString) url = g_string_new (nuvashalauncher_curseforge_get_base_url ());
  g_string_append_printf (url, "/mods/search?gameId=%u&classId=%u&index=%u&pageSize=%u&sortOrder=desc",
                          NUVASHALAUNCHER_CURSEFORGE_GAME_ID, class_id, index, page_size);

  if (query->sort_field > 0)
    g_string_append_printf (url, "&sortField=%u", query->sort_field);

  append_text_filter (url, "searchFilter", query->query);
  append_text_filter (url, "gameVersion", query->minecraft_version);
  if (query->type == NUVASHALAUNCHER_CONTENT_MOD || query->type == NUVASHALAUNCHER_CONTENT_MODPACK)
    append_loader_filter (url, query->minecraft_version, query->loader, query->loaders, TRUE);
  append_category_filter (url, query->category_ids);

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

  append_text_filter (url, "gameVersion", minecraft_version);
  append_loader_filter (url, minecraft_version, loader, NULL, FALSE);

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

static NuvashaLauncherTaskScope *
start_cf_batch_request (const char         *url,
                        const char         *json_key,
                        const guint32      *ids,
                        gsize               count,
                        CfParseFunc         parse_func,
                        GAsyncReadyCallback callback,
                        gpointer            user_data)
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
  const guint32 *chunk = b->ids + b->offset;
  b->offset += n;
  b->active = start_cf_batch_request (b->url, b->json_key, chunk, n, b->parse_func,
                                      on_cf_chunk_done, b);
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
  g_return_val_if_fail (count == 0 || ids != NULL, NULL);
  if (count > 0 && count <= CF_BATCH_CHUNK_SIZE)
    return start_cf_batch_request (url, json_key, ids, count, parse_func, callback, user_data);

  NuvashaLauncherTaskScope *scope =
    nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
  GPtrArray *items = g_ptr_array_new_with_free_func (elem_free);
  if (count == 0)
    {
      nuvashalauncher_task_scope_return_pointer_deferred (
        scope, items, (GDestroyNotify) g_ptr_array_unref);
      return scope;
    }

  CfChunkedBatch *b = g_new0 (CfChunkedBatch, 1);
  b->scope = nuvashalauncher_task_scope_ref (scope);
  b->url = g_strdup (url);
  b->json_key = g_strdup (json_key);
  b->ids = g_memdup2 (ids, count * sizeof (guint32));
  b->count = count;
  b->parse_func = parse_func;
  b->accum = items;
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

  JsonObject *obj = nuvashalauncher_json_object_of (json_parser_get_root (parser));
  return nuvashalauncher_curseforge_sanitize_html (
    nuvashalauncher_json_object_get_string (obj, "data"));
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
