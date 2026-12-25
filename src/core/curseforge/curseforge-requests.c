/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* CurseForge Core API v1 async HTTP requests (GET & batch POST). */

#include "curseforge.h"
#include "download/http-client.h"
#include "util/task-private.h"

#include <libsoup/soup.h>
#include <string.h>

#ifdef NUVASHALAUNCHER_CURSEFORGE_API_KEY
static const char *default_api_key = NUVASHALAUNCHER_CURSEFORGE_API_KEY;
#else
static const char *default_api_key = NULL;
#endif

static char *custom_api_key = NULL;
static char *custom_base_url = NULL;
static SoupSession *cf_session = NULL;
static GHashTable *cf_get_cache = NULL;

static void
cf_cache_clear (void)
{
  if (cf_get_cache != NULL)
    g_hash_table_remove_all (cf_get_cache);
}

void
nuvashalauncher_curseforge_set_api_key (const char *api_key)
{
  cf_cache_clear ();
  g_clear_pointer (&custom_api_key, g_free);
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

  custom_api_key = g_steal_pointer (&trimmed);
}

const char *
nuvashalauncher_curseforge_get_api_key (void)
{
  if (custom_api_key != NULL && custom_api_key[0] != '\0')
    return custom_api_key;
  if (default_api_key != NULL && default_api_key[0] != '\0')
    return default_api_key;
  return NULL;
}

gboolean
nuvashalauncher_curseforge_has_api_key (void)
{
  return nuvashalauncher_curseforge_get_api_key () != NULL;
}

void
nuvashalauncher_curseforge_set_base_url (const char *base_url)
{
  cf_cache_clear ();
  g_free (custom_base_url);
  custom_base_url = (base_url != NULL && base_url[0] != '\0') ? g_strdup (base_url) : NULL;
}

const char *
nuvashalauncher_curseforge_get_base_url (void)
{
  return custom_base_url != NULL ? custom_base_url : NUVASHALAUNCHER_CURSEFORGE_URL;
}

#define CF_CACHE_TTL_USEC (5 * 60 * G_USEC_PER_SEC)
#define CF_CACHE_MAX_ENTRIES 128

typedef struct {
  GBytes *body;
  gint64 stored_usec;
} CfCacheEntry;

static void
cf_cache_entry_free (gpointer data)
{
  CfCacheEntry *e = data;
  if (e == NULL)
    return;
  g_clear_pointer (&e->body, g_bytes_unref);
  g_free (e);
}

static SoupSession *
get_session (void)
{
  if (cf_session == NULL)
    cf_session = nuvashalauncher_http_session_new (30, 16, 12);
  return cf_session;
}

typedef gpointer (*CfParseFunc) (const char *json, gssize length, gpointer ctx, GError **error);

typedef struct {
  NuvashaLauncherTaskScope *scope;
  char *cache_key; /* non-NULL for cacheable GET requests */
  CfParseFunc parse_func;
  GDestroyNotify result_destroy;
  gpointer parse_ctx;
  GDestroyNotify parse_ctx_destroy;
} CfRequest;

static void
cf_request_free (CfRequest *req)
{
  if (req == NULL)
    return;
  if (req->parse_ctx_destroy != NULL && req->parse_ctx != NULL)
    req->parse_ctx_destroy (req->parse_ctx);
  g_free (req->cache_key);
  g_clear_pointer (&req->scope, nuvashalauncher_task_scope_unref);
  g_free (req);
}

static void
on_cf_response (GObject *source, GAsyncResult *result, gpointer user_data)
{
  CfRequest *req = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GBytes) body =
    soup_session_send_and_read_finish (SOUP_SESSION (source), result, &error);

  if (body == NULL)
    {
      if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        nuvashalauncher_task_scope_return_error (req->scope, g_steal_pointer (&error));
      else
        nuvashalauncher_task_scope_return_error (
          req->scope,
          g_error_new (NUVASHALAUNCHER_CURSEFORGE_ERROR,
                       NUVASHALAUNCHER_CURSEFORGE_ERROR_NETWORK,
                       "CurseForge request failed: %s", error->message));
      cf_request_free (req);
      return;
    }

  SoupMessage *msg = soup_session_get_async_result_message (SOUP_SESSION (source), result);
  guint status = msg != NULL ? soup_message_get_status (msg) : 0;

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
  gpointer parsed = req->parse_func (data != NULL ? data : "", (gssize) len,
                                     req->parse_ctx, &error);
  if (parsed == NULL)
    nuvashalauncher_task_scope_return_error (req->scope, g_steal_pointer (&error));
  else
    {
      if (req->cache_key != NULL)
        {
          if (cf_get_cache == NULL)
            cf_get_cache = g_hash_table_new_full (g_str_hash, g_str_equal,
                                                  g_free, cf_cache_entry_free);
          if (g_hash_table_size (cf_get_cache) >= CF_CACHE_MAX_ENTRIES)
            g_hash_table_remove_all (cf_get_cache);
          CfCacheEntry *entry = g_new0 (CfCacheEntry, 1);
          entry->body = g_bytes_ref (body);
          entry->stored_usec = g_get_monotonic_time ();
          g_hash_table_replace (cf_get_cache, g_strdup (req->cache_key), entry);
        }
      nuvashalauncher_task_scope_return_pointer (req->scope, parsed, req->result_destroy);
    }

  cf_request_free (req);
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
  NuvashaLauncherTaskScope *scope =
    nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);

  const char *api_key = nuvashalauncher_curseforge_get_api_key ();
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
  if (g_str_equal (method, "GET") && cf_get_cache != NULL)
    {
      CfCacheEntry *cached = g_hash_table_lookup (cf_get_cache, url);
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

  g_autoptr (SoupMessage) msg = soup_message_new (method, url);
  if (msg == NULL)
    {
      if (parse_ctx_destroy != NULL && parse_ctx != NULL)
        parse_ctx_destroy (parse_ctx);
      nuvashalauncher_task_scope_return_error_deferred (
        scope,
        g_error_new (NUVASHALAUNCHER_CURSEFORGE_ERROR,
                     NUVASHALAUNCHER_CURSEFORGE_ERROR_NETWORK,
                     "Invalid CurseForge URL: %s", url));
      return scope;
    }

  SoupMessageHeaders *headers = soup_message_get_request_headers (msg);
  soup_message_headers_replace (headers, "x-api-key", api_key);
  soup_message_headers_replace (headers, "Accept", "application/json");

  if (json_body != NULL)
    {
      g_autoptr (GBytes) bytes = g_bytes_new (json_body, strlen (json_body));
      soup_message_set_request_body_from_bytes (msg, "application/json", bytes);
    }

  CfRequest *req = g_new0 (CfRequest, 1);
  req->scope = nuvashalauncher_task_scope_ref (scope);
  req->cache_key = g_str_equal (method, "GET") ? g_strdup (url) : NULL;
  req->parse_func = parse_func;
  req->result_destroy = result_destroy;
  req->parse_ctx = parse_ctx;
  req->parse_ctx_destroy = parse_ctx_destroy;

  soup_session_send_and_read_async (get_session (), msg, G_PRIORITY_DEFAULT,
                                    nuvashalauncher_task_scope_get_cancellable (scope),
                                    on_cf_response, req);
  return scope;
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
      if (query->loaders != NULL)
        {
          gboolean legacy = nuvashalauncher_curseforge_mc_version_is_legacy (query->minecraft_version);
          gboolean has_legacy_forge = FALSE;
          g_autoptr (GArray) ids = g_array_new (FALSE, FALSE, sizeof (guint));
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
                g_array_append_val (ids, lt);
            }
          if (!has_legacy_forge)
            {
              if (ids->len == 1)
                {
                  g_string_append_printf (url, "&modLoaderType=%u", g_array_index (ids, guint, 0));
                }
              else if (ids->len > 1)
                {
                  g_string_append (url, "&modLoaderTypes=%5B");
                  for (guint i = 0; i < ids->len; i++)
                    {
                      if (i > 0)
                        g_string_append_c (url, ',');
                      g_string_append_printf (url, "%u", g_array_index (ids, guint, i));
                    }
                  g_string_append (url, "%5D");
                }
            }
        }
      else
        {
          guint loader_type = nuvashalauncher_curseforge_loader_type_from_string (query->loader);
          if (loader_type > 0 &&
              !(loader_type == 1 &&
                nuvashalauncher_curseforge_mc_version_is_legacy (query->minecraft_version)))
            {
              g_string_append_printf (url, "&modLoaderType=%u", loader_type);
            }
        }
    }

  if (query->category_ids != NULL && query->category_ids->len > 0)
    {
      g_string_append (url, "&categoryIds=%5B");
      for (guint i = 0; i < query->category_ids->len; i++)
        {
          if (i > 0)
            g_string_append_c (url, ',');
          g_string_append (url, g_ptr_array_index (query->category_ids, i));
        }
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
  g_string_append_printf (url, "/mods/%u/files?pageSize=50", mod_id);

  if (minecraft_version != NULL && minecraft_version[0] != '\0')
    {
      g_autofree char *escaped = g_uri_escape_string (minecraft_version, NULL, FALSE);
      g_string_append_printf (url, "&gameVersion=%s", escaped);
    }

  guint loader_type = nuvashalauncher_curseforge_loader_type_from_string (loader);
  if (loader_type > 0 &&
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
  g_autoptr (GString) body = g_string_new ("{\"fingerprints\":[");
  for (gsize i = 0; i < count; i++)
    {
      if (i > 0)
        g_string_append_c (body, ',');
      g_string_append_printf (body, "%u", fingerprints[i]);
    }
  g_string_append (body, "]}");

  return start_cf_request ("POST", url, body->str, parse_fingerprints_cb,
                           (GDestroyNotify) g_ptr_array_unref,
                           NULL, NULL, callback, user_data);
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
  g_autoptr (GString) body = g_string_new ("{\"fileIds\":[");
  for (gsize i = 0; i < count; i++)
    {
      if (i > 0)
        g_string_append_c (body, ',');
      g_string_append_printf (body, "%u", file_ids[i]);
    }
  g_string_append (body, "]}");

  return start_cf_request ("POST", url, body->str, parse_files_cb,
                           (GDestroyNotify) g_ptr_array_unref,
                           NULL, NULL, callback, user_data);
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
  g_autoptr (GString) body = g_string_new ("{\"modIds\":[");
  for (gsize i = 0; i < count; i++)
    {
      if (i > 0)
        g_string_append_c (body, ',');
      g_string_append_printf (body, "%u", mod_ids[i]);
    }
  g_string_append (body, "]}");

  return start_cf_request ("POST", url, body->str, parse_mods_batch_cb,
                           (GDestroyNotify) g_ptr_array_unref,
                           NULL, NULL, callback, user_data);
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
