/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Modrinth API v2 support, using asynchronous requests from the download
 * module.
 *
 * The endpoints this uses, all of them GET unless said otherwise:
 *
 *   /search                       Browse results
 *   /project/<id>                 project details
 *   /project/<id>/version         project versions,
 *                                 already narrowed by game_versions
 *                                 and loaders
 *   /version_file/<sha1>          which version a file on disk is
 *   /version_file/<sha1>/update   POST, whether that file has something
 *                                 newer that fits this instance
 *
 * Server-side filtering is checked again here. The shared
 * nuvashalauncher_modrinth_version_fits() rule prevents incompatible versions from
 * reaching any list.
 *
 * Callbacks run in the caller's thread-default main context. Parsing happens
 * after the download completes; this module does not block the main loop. */

#include "modrinth.h"
#include "modrinth-private.h"
#include "loaders/loaders.h"
#include "modrinth-json-private.h"
#include "util/task-private.h"

#include "download/download.h"
#include "download/downloads.h"
#include "util/i18n.h"
#include "util/json.h"

static char *modrinth_custom_base_url = NULL;

void
nuvashalauncher_modrinth_set_base_url (const char *base_url)
{
  g_free (modrinth_custom_base_url);
  modrinth_custom_base_url = (base_url != NULL && base_url[0] != '\0')
    ? g_strdup (base_url) : NULL;
}

const char *
nuvashalauncher_modrinth_get_base_url (void)
{
  return modrinth_custom_base_url != NULL
    ? modrinth_custom_base_url : NUVASHALAUNCHER_MODRINTH_URL;
}

#include <json-glib/json-glib.h>
#include <string.h>

/* ---------------------------------------------------------- *
 * Searches
 * ---------------------------------------------------------- */

static void
search_answer (GTask *task, JsonNode *root)
{
  g_autoptr (GError) error = NULL;
  NuvashaLauncherModrinthResults *results = NULL;

  results = nuvashalauncher_modrinth_results_from_node (root, &error);

  if (results == NULL)
    {
      nuvashalauncher_modrinth_request_return_error (task, g_steal_pointer (&error));
      return;
    }

  nuvashalauncher_modrinth_request_return_pointer (task, results,
                         (GDestroyNotify) nuvashalauncher_modrinth_results_free);
}

NuvashaLauncherTaskScope *
nuvashalauncher_modrinth_search_async (const NuvashaLauncherModrinthSearch *search,
                           GAsyncReadyCallback callback, gpointer user_data)
{
  g_autofree char *url = NULL;

  g_return_val_if_fail (search != NULL, NULL);

  url = nuvashalauncher_modrinth_search_url (search);
  return nuvashalauncher_modrinth_get_async (url, callback, user_data, search_answer,
                    NUVASHALAUNCHER_NOT_FOUND_IS_ERROR);
}

NuvashaLauncherModrinthResults *
nuvashalauncher_modrinth_search_finish (GAsyncResult *result, GError **error)
{
  g_return_val_if_fail (nuvashalauncher_task_result_is_valid (result, "nuvashalauncher-task-scope"), NULL);

  return g_task_propagate_pointer (G_TASK (result), error);
}

static void
details_answer (GTask *task, JsonNode *root)
{
  g_autoptr (GError) error = NULL;
  NuvashaLauncherModrinthDetails *details = NULL;

  details = nuvashalauncher_modrinth_details_from_node (root, &error);

  if (details == NULL)
    {
      nuvashalauncher_modrinth_request_return_error (task, g_steal_pointer (&error));
      return;
    }

  nuvashalauncher_modrinth_request_return_pointer (task, details,
                         (GDestroyNotify) nuvashalauncher_modrinth_details_free);
}

NuvashaLauncherTaskScope *
nuvashalauncher_modrinth_details_async (const char *project_id, GAsyncReadyCallback callback,
                            gpointer user_data)
{
  g_autofree char *url = NULL;

  g_return_val_if_fail (project_id != NULL, NULL);

  {
    g_autofree char *escaped_id =
      g_uri_escape_string (project_id, NULL, FALSE);

    url = g_strdup_printf ("%s/project/%s", nuvashalauncher_modrinth_get_base_url (), escaped_id);
  }
  return nuvashalauncher_modrinth_get_async (url, callback, user_data, details_answer,
                    NUVASHALAUNCHER_NOT_FOUND_IS_ERROR);
}
NuvashaLauncherModrinthDetails *
nuvashalauncher_modrinth_details_finish (GAsyncResult *result, GError **error)
{
  g_return_val_if_fail (nuvashalauncher_task_result_is_valid (result, "nuvashalauncher-task-scope"), NULL);

  return g_task_propagate_pointer (G_TASK (result), error);
}

/* ---------------------------------------------------------- *
 * The versions of a project
 * ---------------------------------------------------------- */

/* Instance context used to validate a request's response. */
typedef struct {
  NuvashaLauncherContentType type;
  char *minecraft_version;
  char *loader;
} InstanceAsk;

static void
instance_ask_free (gpointer data)
{
  InstanceAsk *ask = data;

  g_free (ask->minecraft_version);
  g_free (ask->loader);
  g_free (ask);
}

static InstanceAsk *
instance_ask_new (NuvashaLauncherContentType type, const char *minecraft_version,
                  const char *loader)
{
  InstanceAsk *ask = g_new0 (InstanceAsk, 1);

  ask->type = type;
  ask->minecraft_version = g_strdup (minecraft_version);
  ask->loader = loader != NULL ? g_strdup (loader) : NULL;

  return ask;
}

static void
versions_answer (GTask *task, JsonNode *root)
{
  NuvashaLauncherModrinthRequest *request = g_task_get_task_data (task);
  InstanceAsk *asked = request->data;
  g_autoptr (GError) error = NULL;
  GPtrArray *versions = NULL;

  versions = nuvashalauncher_modrinth_versions_from_node (root, asked->type,
                                              asked->minecraft_version,
                                              asked->loader, &error);

  if (versions == NULL)
    {
      nuvashalauncher_modrinth_request_return_error (task, g_steal_pointer (&error));
      return;
    }

  nuvashalauncher_modrinth_request_return_pointer (task, versions, (GDestroyNotify) g_ptr_array_unref);
}

NuvashaLauncherTaskScope *
nuvashalauncher_modrinth_versions_async (const char *project_id, NuvashaLauncherContentType type,
                             const char *minecraft_version, const char *loader,
                             GAsyncReadyCallback callback, gpointer user_data)
{
  g_autofree char *game_versions = NULL;
  g_autofree char *loaders = NULL;
  g_autofree char *escaped_id = NULL;
  g_autofree char *escaped_game = NULL;
  g_autofree char *escaped_loaders = NULL;
  g_autofree char *url = NULL;

  g_return_val_if_fail (project_id != NULL, NULL);
  g_return_val_if_fail (minecraft_version != NULL, NULL);

  game_versions = nuvashalauncher_modrinth_string_array_json (minecraft_version);
  escaped_id = g_uri_escape_string (project_id, NULL, FALSE);
  escaped_game = g_uri_escape_string (game_versions, NULL, FALSE);

  /* Only a mod is asked for by loader.
   *
   * A resource pack and a shader pack are not filtered by it at all, and
   * they must not be: a shader version publishes the loaders that can
   * read it, which are "iris", "optifine" and such, and no shader version
   * publishes "minecraft". Asking Modrinth for a shader with
   * loaders=minecraft answers with an empty list, which is how a shader
   * that plainly supports the Minecraft version came to be reported as
   * having no compatible version. */
  if (type == NUVASHALAUNCHER_CONTENT_DATAPACK)
    {
      loaders = nuvashalauncher_modrinth_loaders_json ("datapack");
      escaped_loaders = g_uri_escape_string (loaders, NULL, FALSE);
    }
  else if (nuvashalauncher_content_type_needs_loader (type) && loader != NULL &&
           *loader != '\0')
    {
      if (nuvashalauncher_loader_modrinth_name_is_neoforge_1201 (loader, minecraft_version))
        loaders = g_strdup ("[\"neoforge\",\"forge\"]");
      else
        loaders = nuvashalauncher_modrinth_loaders_json (loader);
      escaped_loaders = g_uri_escape_string (loaders, NULL, FALSE);
    }

  if (escaped_loaders != NULL)
    url = g_strdup_printf (
        "%s/project/%s/version?game_versions=%s&loaders=%s",
        nuvashalauncher_modrinth_get_base_url (), escaped_id, escaped_game, escaped_loaders);
  else
    url = g_strdup_printf (
        "%s/project/%s/version?game_versions=%s",
        nuvashalauncher_modrinth_get_base_url (), escaped_id, escaped_game);

  return nuvashalauncher_modrinth_get_with_data_async (
    url, callback, user_data, versions_answer,
    NUVASHALAUNCHER_NOT_FOUND_IS_ERROR,
    instance_ask_new (type, minecraft_version, loader),
    instance_ask_free);
}

GPtrArray *
nuvashalauncher_modrinth_versions_finish (GAsyncResult *result, GError **error)
{
  g_return_val_if_fail (nuvashalauncher_task_result_is_valid (result, "nuvashalauncher-task-scope"), NULL);

  return g_task_propagate_pointer (G_TASK (result), error);
}

static void
on_dependency_versions (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                        gpointer user_data)
{
  g_autoptr (GTask) task = user_data;
  NuvashaLauncherTaskScope *scope = g_object_get_data (G_OBJECT (task), "nuvashalauncher-task-scope");
  g_autoptr (GError) error = NULL;
  GPtrArray *versions = nuvashalauncher_modrinth_versions_finish (result, &error);

  if (versions != NULL)
    nuvashalauncher_task_scope_return_pointer (scope, versions, (GDestroyNotify) g_ptr_array_unref);
  else
    nuvashalauncher_task_scope_return_error (scope, g_steal_pointer (&error));
}

static void
on_dependency_project (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                       gpointer user_data)
{
  g_autoptr (GTask) task = user_data;
  NuvashaLauncherTaskScope *scope = g_object_get_data (G_OBJECT (task), "nuvashalauncher-task-scope");
  InstanceAsk *ask = g_task_get_task_data (task);
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherModrinthDetails) project =
    nuvashalauncher_modrinth_details_finish (result, &error);
  g_autofree char *expected = nuvashalauncher_modrinth_project_type_for_content (ask->type);

  if (project == NULL)
    nuvashalauncher_task_scope_return_error (scope, g_steal_pointer (&error));
  else if (g_strcmp0 (project->project_type, expected) != 0)
    nuvashalauncher_task_scope_return_error (scope, g_error_new_literal (
      G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, "Dependency belongs to another project type"));
  else
    nuvashalauncher_task_scope_release_when_done (
      nuvashalauncher_modrinth_versions_async (project->project_id, ask->type,
                                               ask->minecraft_version, ask->loader,
                                               on_dependency_versions, g_object_ref (task)),
      nuvashalauncher_task_scope_get_cancellable (scope));
}

NuvashaLauncherTaskScope *
nuvashalauncher_modrinth_dependency_versions_async (
  const char *project_id, NuvashaLauncherContentType type, const char *minecraft_version,
  const char *loader, GAsyncReadyCallback callback, gpointer user_data)
{
  g_autoptr (GTask) task = g_task_new (NULL, NULL, callback, user_data);
  nuvashalauncher_task_scope_attach_task (task);
  NuvashaLauncherTaskScope *scope = g_object_get_data (G_OBJECT (task), "nuvashalauncher-task-scope");
  g_task_set_task_data (task, instance_ask_new (type, minecraft_version, loader), instance_ask_free);

  nuvashalauncher_task_scope_release_when_done (
    nuvashalauncher_modrinth_details_async (project_id, on_dependency_project, g_object_ref (task)),
    nuvashalauncher_task_scope_get_cancellable (scope));
  return nuvashalauncher_task_scope_ref (scope);
}

static void
modrinth_post_json_ready (GObject *source, GAsyncResult *result, gpointer user_data)
{
  g_autoptr (GTask) task = G_TASK (user_data);
  nuvashalauncher_modrinth_json_ready (source, result, task);
}

static JsonNode *cached_categories_root = NULL;

__attribute__ ((destructor))
static void
modrinth_cleanup_cached_categories (void)
{
  g_clear_pointer (&cached_categories_root, json_node_unref);
}

static void
categories_answer (GTask *task, JsonNode *root)
{
  g_autoptr (GError) error = NULL;
  NuvashaLauncherModrinthRequest *request = g_task_get_task_data (task);
  GPtrArray *categories = NULL;

  categories = nuvashalauncher_modrinth_categories_from_node (
      root, (const char *) request->data, &error);

  if (categories == NULL)
    {
      nuvashalauncher_modrinth_request_return_error (task, g_steal_pointer (&error));
      return;
    }

  g_clear_pointer (&cached_categories_root, json_node_unref);
  cached_categories_root = json_node_ref (root);

  nuvashalauncher_modrinth_request_return_pointer (task, categories, (GDestroyNotify) g_ptr_array_unref);
}

NuvashaLauncherTaskScope *
nuvashalauncher_modrinth_categories_async (const char        *project_type,
                               GAsyncReadyCallback callback,
                               gpointer           user_data)
{
  if (cached_categories_root != NULL)
    {
      g_autoptr (NuvashaLauncherTaskScope) scope =
        nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
      g_autoptr (GError) error = NULL;
      GPtrArray *categories =
        nuvashalauncher_modrinth_categories_from_node (cached_categories_root,
                                                       project_type, &error);

      if (categories == NULL)
        nuvashalauncher_task_scope_return_error_deferred (scope, g_steal_pointer (&error));
      else
        nuvashalauncher_task_scope_return_pointer_deferred (
          scope, categories, (GDestroyNotify) g_ptr_array_unref);

      return g_steal_pointer (&scope);
    }

  g_autofree char *url = g_strdup_printf ("%s/tag/category", nuvashalauncher_modrinth_get_base_url ());

  return nuvashalauncher_modrinth_get_with_data_async (
    url, callback, user_data, categories_answer,
    NUVASHALAUNCHER_NOT_FOUND_IS_ERROR, g_strdup (project_type), g_free);
}

GPtrArray *
nuvashalauncher_modrinth_categories_finish (GAsyncResult *result, GError **error)
{
  g_return_val_if_fail (nuvashalauncher_task_result_is_valid (result, "nuvashalauncher-task-scope"), NULL);

  return g_task_propagate_pointer (G_TASK (result), error);
}

/* ---------------------------------------------------------- *
 * One version out of the hash of a file
 * ---------------------------------------------------------- */

static void
version_answer (GTask *task, JsonNode *root)
{
  g_autoptr (GError) error = NULL;
  NuvashaLauncherModrinthVersion *version = NULL;

  version = nuvashalauncher_modrinth_version_from_node (root, &error);

  if (version == NULL)
    {
      nuvashalauncher_modrinth_request_return_error (task, g_steal_pointer (&error));
      return;
    }

  nuvashalauncher_modrinth_request_return_pointer (task, version,
                         (GDestroyNotify) nuvashalauncher_modrinth_version_free);
}

NuvashaLauncherTaskScope *
nuvashalauncher_modrinth_version_by_hash_async (const char *sha1,
                                    GAsyncReadyCallback callback,
                                    gpointer user_data)
{
  g_autofree char *url = NULL;

  g_return_val_if_fail (sha1 != NULL, NULL);

  {
    g_autofree char *escaped_sha1 =
      g_uri_escape_string (sha1, NULL, FALSE);

    url = g_strdup_printf ("%s/version_file/%s?algorithm=sha1",
                           nuvashalauncher_modrinth_get_base_url (), escaped_sha1);
  }
  return nuvashalauncher_modrinth_get_async (url, callback, user_data, version_answer,
                    NUVASHALAUNCHER_NOT_FOUND_IS_ERROR);
}

NuvashaLauncherModrinthVersion *
nuvashalauncher_modrinth_version_by_hash_finish (GAsyncResult *result, GError **error)
{
  g_return_val_if_fail (nuvashalauncher_task_result_is_valid (result, "nuvashalauncher-task-scope"), NULL);

  return g_task_propagate_pointer (G_TASK (result), error);
}

NuvashaLauncherTaskScope *
nuvashalauncher_modrinth_version_by_id_async (const char *version_id,
                                  GAsyncReadyCallback callback,
                                  gpointer user_data)
{
  g_autofree char *escaped = g_uri_escape_string (version_id, NULL, FALSE);
  g_autofree char *url = g_strdup_printf ("%s/version/%s",
                                          nuvashalauncher_modrinth_get_base_url (), escaped);

  return nuvashalauncher_modrinth_get_async (url, callback, user_data, version_answer,
                    NUVASHALAUNCHER_NOT_FOUND_IS_ERROR);
}

static void
modpack_versions_answer (GTask *task, JsonNode *root)
{
  if (root == NULL || !JSON_NODE_HOLDS_ARRAY (root))
    {
      nuvashalauncher_modrinth_request_return_error (task,
        g_error_new_literal (G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "invalid modpack version list"));
      return;
    }

  GPtrArray *versions = g_ptr_array_new_with_free_func (
    (GDestroyNotify) nuvashalauncher_modrinth_version_free);
  JsonArray *array = json_node_get_array (root);
  for (guint i = 0; i < json_array_get_length (array); i++)
    {
      NuvashaLauncherModrinthVersion *version = nuvashalauncher_modrinth_version_from_node (
        json_array_get_element (array, i), NULL);
      if (version != NULL)
        g_ptr_array_add (versions, version);
    }

  nuvashalauncher_modrinth_request_return_pointer (task, versions, (GDestroyNotify) g_ptr_array_unref);
}

NuvashaLauncherTaskScope *
nuvashalauncher_modrinth_modpack_versions_async (const char *project_id,
                                               GAsyncReadyCallback callback,
                                               gpointer user_data)
{
  g_autofree char *escaped = g_uri_escape_string (project_id, NULL, FALSE);
  g_autofree char *url = g_strdup_printf ("%s/project/%s/version",
                                          nuvashalauncher_modrinth_get_base_url (), escaped);

  return nuvashalauncher_modrinth_get_async (url, callback, user_data, modpack_versions_answer,
                                           NUVASHALAUNCHER_NOT_FOUND_IS_ERROR);
}

static void
updates_answer (GTask *task, JsonNode *root)
{
  NuvashaLauncherModrinthRequest *request = g_task_get_task_data (task);
  InstanceAsk *asked = request->data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GHashTable) updates = NULL;
  GHashTableIter iter;
  gpointer key, value;

  updates = nuvashalauncher_modrinth_updates_from_node (root, &error);
  if (updates == NULL)
    {
      nuvashalauncher_modrinth_request_return_error (task, g_steal_pointer (&error));
      return;
    }

  g_hash_table_iter_init (&iter, updates);
  while (g_hash_table_iter_next (&iter, &key, &value))
    {
      NuvashaLauncherModrinthVersion *version = value;

      if (!nuvashalauncher_modrinth_version_fits (version, asked->type,
                                                asked->minecraft_version,
                                                asked->loader))
        g_hash_table_iter_remove (&iter);
    }

  nuvashalauncher_modrinth_request_return_pointer (task, g_steal_pointer (&updates),
                                                   (GDestroyNotify) g_hash_table_unref);
}

static char *
build_batch_update_body (GPtrArray *hashes, NuvashaLauncherContentType type,
                         const char *minecraft_version, const char *loader,
                         const char *channel)
{
  g_autoptr (JsonBuilder) builder = json_builder_new ();
  g_autoptr (JsonNode) root = NULL;

  json_builder_begin_object (builder);

  json_builder_set_member_name (builder, "hashes");
  json_builder_begin_array (builder);
  for (guint i = 0; i < hashes->len; i++)
    {
      const char *hash = g_ptr_array_index (hashes, i);

      if (hash != NULL && *hash != '\0')
        json_builder_add_string_value (builder, hash);
    }
  json_builder_end_array (builder);

  json_builder_set_member_name (builder, "algorithm");
  json_builder_add_string_value (builder, "sha1");

  json_builder_set_member_name (builder, "loaders");
  json_builder_begin_array (builder);
  if (type == NUVASHALAUNCHER_CONTENT_DATAPACK)
    {
      json_builder_add_string_value (builder, "datapack");
    }
  else if (type == NUVASHALAUNCHER_CONTENT_SHADER_PACK)
    {
      static const char *const shader_loaders[] = {
        "iris", "optifine", "canvas", "vanilla"
      };
      for (gsize i = 0; i < G_N_ELEMENTS (shader_loaders); i++)
        json_builder_add_string_value (builder, shader_loaders[i]);
    }
  else if (type == NUVASHALAUNCHER_CONTENT_MODPACK)
    {
      if (loader != NULL && *loader != '\0')
        {
          json_builder_add_string_value (builder, loader);
          if (g_strcmp0 (loader, "quilt") == 0)
            json_builder_add_string_value (builder, "fabric");
          else if (nuvashalauncher_loader_modrinth_name_is_neoforge_1201 (loader, minecraft_version))
            json_builder_add_string_value (builder, "forge");
        }
      else
        {
          static const char *const pack_loaders[] = {
            "fabric", "forge", "neoforge", "quilt", "minecraft"
          };
          for (gsize i = 0; i < G_N_ELEMENTS (pack_loaders); i++)
            json_builder_add_string_value (builder, pack_loaders[i]);
        }
    }
  else if (nuvashalauncher_content_type_needs_loader (type) &&
           loader != NULL && *loader != '\0')
    {
      json_builder_add_string_value (builder, loader);
      if (g_strcmp0 (loader, "quilt") == 0)
        json_builder_add_string_value (builder, "fabric");
      else if (nuvashalauncher_loader_modrinth_name_is_neoforge_1201 (loader, minecraft_version))
        json_builder_add_string_value (builder, "forge");
    }
  else
    {
      json_builder_add_string_value (builder, "minecraft");
    }
  json_builder_end_array (builder);

  json_builder_set_member_name (builder, "game_versions");
  json_builder_begin_array (builder);
  json_builder_add_string_value (builder, minecraft_version);
  json_builder_end_array (builder);

  if (channel != NULL)
    {
      json_builder_set_member_name (builder, "version_types");
      json_builder_begin_array (builder);
      json_builder_add_string_value (builder, channel);
      json_builder_end_array (builder);
    }

  json_builder_end_object (builder);

  root = json_builder_get_root (builder);
  return json_to_string (root, FALSE);
}

#define MODRINTH_HASH_BATCH_MAX 200u
#define MODRINTH_PROJECT_BATCH_MAX 100u

typedef struct {
  NuvashaLauncherTaskScope *scope;
  GHashTable *merged;
  GError *first_error;
  guint pending;
  gboolean is_projects;
} BatchMerge;

static void
batch_merge_free (BatchMerge *merge)
{
  g_clear_pointer (&merge->scope, nuvashalauncher_task_scope_unref);
  g_clear_pointer (&merge->merged, g_hash_table_unref);
  g_clear_error (&merge->first_error);
  g_free (merge);
}

static void
on_batch_chunk_done (GObject *source G_GNUC_UNUSED,
                     GAsyncResult *result,
                     gpointer user_data)
{
  BatchMerge *merge = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GHashTable) part = NULL;

  part = merge->is_projects
           ? nuvashalauncher_modrinth_projects_by_ids_finish (result, &error)
           : nuvashalauncher_modrinth_versions_by_hashes_finish (result, &error);

  if (part != NULL)
    {
      GHashTableIter iter;
      gpointer k = NULL, v = NULL;
      g_hash_table_iter_init (&iter, part);
      while (g_hash_table_iter_next (&iter, &k, &v))
        {
          g_hash_table_iter_steal (&iter);
          g_hash_table_replace (merge->merged, k, v);
        }
    }
  else if (error != NULL && merge->first_error == NULL)
    {
      merge->first_error = g_steal_pointer (&error);
    }

  merge->pending--;
  if (merge->pending > 0)
    return;

  if (g_cancellable_is_cancelled (nuvashalauncher_task_scope_get_cancellable (merge->scope)))
    {
      nuvashalauncher_task_scope_return_error (
        merge->scope,
        g_error_new_literal (G_IO_ERROR, G_IO_ERROR_CANCELLED, "cancelled"));
    }
  else if (merge->first_error != NULL)
    {
      nuvashalauncher_task_scope_return_error (
        merge->scope, g_steal_pointer (&merge->first_error));
    }
  else
    {
      nuvashalauncher_task_scope_return_pointer (
        merge->scope, g_steal_pointer (&merge->merged),
        (GDestroyNotify) g_hash_table_unref);
    }

  batch_merge_free (merge);
}

static NuvashaLauncherTaskScope *
updates_by_hashes_url_async (
  const char                 *url,
  NuvashaLauncherContentType  type,
  GPtrArray                  *hashes,
  const char                 *minecraft_version,
  const char                 *loader,
  const char                 *channel,
  GAsyncReadyCallback         callback,
  gpointer                    user_data)
{
  g_autoptr (NuvashaLauncherTaskScope) scope = NULL;
  g_autofree char *body = NULL;

  g_return_val_if_fail (url != NULL, NULL);
  g_return_val_if_fail (minecraft_version != NULL, NULL);

  if (hashes != NULL && hashes->len > MODRINTH_HASH_BATCH_MAX)
    {
      NuvashaLauncherTaskScope *outer =
        nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
      GCancellable *cancellable = nuvashalauncher_task_scope_get_cancellable (outer);
      BatchMerge *merge = g_new0 (BatchMerge, 1);
      merge->scope = nuvashalauncher_task_scope_ref (outer);
      merge->merged = g_hash_table_new_full (
        g_str_hash, g_str_equal, g_free,
        (GDestroyNotify) nuvashalauncher_modrinth_version_free);
      merge->pending = (hashes->len + MODRINTH_HASH_BATCH_MAX - 1) / MODRINTH_HASH_BATCH_MAX;

      for (guint off = 0; off < hashes->len; off += MODRINTH_HASH_BATCH_MAX)
        {
          g_autoptr (GPtrArray) slice = g_ptr_array_new ();
          guint end = MIN (off + MODRINTH_HASH_BATCH_MAX, hashes->len);
          for (guint i = off; i < end; i++)
            g_ptr_array_add (slice, g_ptr_array_index (hashes, i));
          nuvashalauncher_task_scope_release_when_done (
            updates_by_hashes_url_async (
              url, type, slice, minecraft_version, loader, channel,
              on_batch_chunk_done, merge),
            cancellable);
        }
      return outer;
    }

  scope = nuvashalauncher_modrinth_request_new (callback, user_data, updates_answer,
                                                NUVASHALAUNCHER_NOT_FOUND_IS_ABSENT,
                                                instance_ask_new (type, minecraft_version, loader),
                                                instance_ask_free);

  if (hashes == NULL || hashes->len == 0)
    {
      GHashTable *empty = g_hash_table_new_full (
        g_str_hash, g_str_equal, g_free,
        (GDestroyNotify) nuvashalauncher_modrinth_version_free);

      nuvashalauncher_modrinth_request_return_pointer (
        nuvashalauncher_task_scope_task (scope), empty,
        (GDestroyNotify) g_hash_table_unref);
      return g_steal_pointer (&scope);
    }

  body = build_batch_update_body (hashes, type, minecraft_version, loader, channel);

  nuvashalauncher_task_scope_release_when_done (
    nuvashalauncher_download_json_post_cached_async (
      nuvashalauncher_downloads_get_service (), url, body,
      NUVASHALAUNCHER_MODRINTH_USER_AGENT,
      modrinth_post_json_ready,
      g_object_ref (nuvashalauncher_task_scope_task (scope))),
    nuvashalauncher_task_scope_get_cancellable (scope));

  return g_steal_pointer (&scope);
}

NuvashaLauncherTaskScope *
nuvashalauncher_modrinth_updates_by_hashes_url_async (
  const char *url, NuvashaLauncherContentType type, GPtrArray *hashes,
  const char *minecraft_version, const char *loader, GAsyncReadyCallback callback,
  gpointer user_data)
{
  return updates_by_hashes_url_async (url, type, hashes, minecraft_version, loader,
                                     NULL, callback, user_data);
}

NuvashaLauncherTaskScope *
nuvashalauncher_modrinth_channel_updates_async (
  NuvashaLauncherContentType type, GPtrArray *hashes, const char *minecraft_version,
  const char *loader, const char *channel, GAsyncReadyCallback callback, gpointer user_data)
{
  g_autofree char *url = g_strdup_printf ("%s/version_files/update",
                                          nuvashalauncher_modrinth_get_base_url ());
  return updates_by_hashes_url_async (url,
                                     type, hashes, minecraft_version, loader,
                                     channel, callback, user_data);
}

GHashTable *
nuvashalauncher_modrinth_updates_by_hashes_finish (GAsyncResult *result, GError **error)
{
  g_return_val_if_fail (nuvashalauncher_task_result_is_valid (result, "nuvashalauncher-task-scope"), NULL);

  return g_task_propagate_pointer (G_TASK (result), error);
}

static char *
build_batch_hashes_body (GPtrArray *hashes)
{
  g_autoptr (JsonBuilder) builder = json_builder_new ();
  g_autoptr (JsonNode) root = NULL;

  json_builder_begin_object (builder);
  json_builder_set_member_name (builder, "hashes");
  json_builder_begin_array (builder);
  for (guint i = 0; i < hashes->len; i++)
    {
      const char *hash = g_ptr_array_index (hashes, i);

      if (hash != NULL && *hash != '\0')
        json_builder_add_string_value (builder, hash);
    }
  json_builder_end_array (builder);
  json_builder_set_member_name (builder, "algorithm");
  json_builder_add_string_value (builder, "sha1");
  json_builder_end_object (builder);

  root = json_builder_get_root (builder);
  return json_to_string (root, FALSE);
}

static void
versions_by_hashes_answer (GTask *task, JsonNode *root)
{
  g_autoptr (GError) error = NULL;
  GHashTable *versions = nuvashalauncher_modrinth_updates_from_node (root, &error);

  if (versions == NULL)
    {
      nuvashalauncher_modrinth_request_return_error (task, g_steal_pointer (&error));
      return;
    }

  nuvashalauncher_modrinth_request_return_pointer (
    task, versions, (GDestroyNotify) g_hash_table_unref);
}

NuvashaLauncherTaskScope *
nuvashalauncher_modrinth_versions_by_hashes_async (GPtrArray          *hashes,
                                                   GAsyncReadyCallback callback,
                                                   gpointer            user_data)
{
  if (hashes != NULL && hashes->len > MODRINTH_HASH_BATCH_MAX)
    {
      NuvashaLauncherTaskScope *outer =
        nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
      GCancellable *cancellable = nuvashalauncher_task_scope_get_cancellable (outer);
      BatchMerge *merge = g_new0 (BatchMerge, 1);
      merge->scope = nuvashalauncher_task_scope_ref (outer);
      merge->merged = g_hash_table_new_full (
        g_str_hash, g_str_equal, g_free,
        (GDestroyNotify) nuvashalauncher_modrinth_version_free);
      merge->pending = (hashes->len + MODRINTH_HASH_BATCH_MAX - 1) / MODRINTH_HASH_BATCH_MAX;

      for (guint off = 0; off < hashes->len; off += MODRINTH_HASH_BATCH_MAX)
        {
          g_autoptr (GPtrArray) slice = g_ptr_array_new ();
          guint end = MIN (off + MODRINTH_HASH_BATCH_MAX, hashes->len);
          for (guint i = off; i < end; i++)
            g_ptr_array_add (slice, g_ptr_array_index (hashes, i));
          nuvashalauncher_task_scope_release_when_done (
            nuvashalauncher_modrinth_versions_by_hashes_async (
              slice, on_batch_chunk_done, merge),
            cancellable);
        }
      return outer;
    }

  g_autoptr (NuvashaLauncherTaskScope) scope =
    nuvashalauncher_modrinth_request_new (callback, user_data,
                                          versions_by_hashes_answer,
                                          NUVASHALAUNCHER_NOT_FOUND_IS_ABSENT,
                                          NULL, NULL);
  g_autofree char *body = NULL;

  if (hashes == NULL || hashes->len == 0)
    {
      GHashTable *empty = g_hash_table_new_full (
        g_str_hash, g_str_equal, g_free,
        (GDestroyNotify) nuvashalauncher_modrinth_version_free);

      nuvashalauncher_modrinth_request_return_pointer (
        nuvashalauncher_task_scope_task (scope), empty,
        (GDestroyNotify) g_hash_table_unref);
      return g_steal_pointer (&scope);
    }

  body = build_batch_hashes_body (hashes);

  g_autofree char *vf_url = g_strdup_printf ("%s/version_files",
                                             nuvashalauncher_modrinth_get_base_url ());
  nuvashalauncher_task_scope_release_when_done (
    nuvashalauncher_download_json_post_cached_async (
      nuvashalauncher_downloads_get_service (),
      vf_url, body,
      NUVASHALAUNCHER_MODRINTH_USER_AGENT,
      modrinth_post_json_ready,
      g_object_ref (nuvashalauncher_task_scope_task (scope))),
    nuvashalauncher_task_scope_get_cancellable (scope));

  return g_steal_pointer (&scope);
}

GHashTable *
nuvashalauncher_modrinth_versions_by_hashes_finish (GAsyncResult *result,
                                                    GError      **error)
{
  g_return_val_if_fail (nuvashalauncher_task_result_is_valid (result, "nuvashalauncher-task-scope"), NULL);

  return g_task_propagate_pointer (G_TASK (result), error);
}

static void
projects_by_ids_answer (GTask *task, JsonNode *root)
{
  GHashTable *projects = NULL;
  JsonArray *array = NULL;

  if (root == NULL || !JSON_NODE_HOLDS_ARRAY (root))
    {
      nuvashalauncher_modrinth_request_return_error (
        task, g_error_new_literal (NUVASHALAUNCHER_MODRINTH_ERROR,
                                   NUVASHALAUNCHER_MODRINTH_ERROR_PARSE,
                                   "the projects answer is not a list"));
      return;
    }

  projects = g_hash_table_new_full (
    g_str_hash, g_str_equal, g_free,
    (GDestroyNotify) nuvashalauncher_modrinth_details_free);
  array = json_node_get_array (root);

  for (guint i = 0; i < json_array_get_length (array); i++)
    {
      JsonNode *element = json_array_get_element (array, i);
      NuvashaLauncherModrinthDetails *details =
        nuvashalauncher_modrinth_details_from_node (element, NULL);

      if (details != NULL && details->project_id != NULL)
        g_hash_table_replace (projects, g_strdup (details->project_id), details);
      else if (details != NULL)
        nuvashalauncher_modrinth_details_free (details);
    }

  nuvashalauncher_modrinth_request_return_pointer (
    task, projects, (GDestroyNotify) g_hash_table_unref);
}

NuvashaLauncherTaskScope *
nuvashalauncher_modrinth_projects_by_ids_async (GPtrArray          *project_ids,
                                                GAsyncReadyCallback callback,
                                                gpointer            user_data)
{
  g_autoptr (JsonBuilder) builder = NULL;
  g_autofree char *ids_json = NULL;
  g_autofree char *escaped = NULL;
  g_autofree char *url = NULL;
  g_autoptr (JsonNode) root = NULL;

  if (project_ids != NULL && project_ids->len > MODRINTH_PROJECT_BATCH_MAX)
    {
      NuvashaLauncherTaskScope *outer =
        nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
      GCancellable *cancellable = nuvashalauncher_task_scope_get_cancellable (outer);
      BatchMerge *merge = g_new0 (BatchMerge, 1);
      merge->scope = nuvashalauncher_task_scope_ref (outer);
      merge->merged = g_hash_table_new_full (
        g_str_hash, g_str_equal, g_free,
        (GDestroyNotify) nuvashalauncher_modrinth_details_free);
      merge->pending = (project_ids->len + MODRINTH_PROJECT_BATCH_MAX - 1) / MODRINTH_PROJECT_BATCH_MAX;
      merge->is_projects = TRUE;

      for (guint off = 0; off < project_ids->len; off += MODRINTH_PROJECT_BATCH_MAX)
        {
          g_autoptr (GPtrArray) slice = g_ptr_array_new ();
          guint end = MIN (off + MODRINTH_PROJECT_BATCH_MAX, project_ids->len);
          for (guint i = off; i < end; i++)
            g_ptr_array_add (slice, g_ptr_array_index (project_ids, i));
          nuvashalauncher_task_scope_release_when_done (
            nuvashalauncher_modrinth_projects_by_ids_async (
              slice, on_batch_chunk_done, merge),
            cancellable);
        }
      return outer;
    }

  if (project_ids == NULL || project_ids->len == 0)
    {
      g_autoptr (NuvashaLauncherTaskScope) scope =
        nuvashalauncher_modrinth_request_new (callback, user_data,
                                              projects_by_ids_answer,
                                              NUVASHALAUNCHER_NOT_FOUND_IS_ABSENT,
                                              NULL, NULL);
      GHashTable *empty = g_hash_table_new_full (
        g_str_hash, g_str_equal, g_free,
        (GDestroyNotify) nuvashalauncher_modrinth_details_free);

      nuvashalauncher_modrinth_request_return_pointer (
        nuvashalauncher_task_scope_task (scope), empty,
        (GDestroyNotify) g_hash_table_unref);
      return g_steal_pointer (&scope);
    }

  builder = json_builder_new ();
  json_builder_begin_array (builder);
  for (guint i = 0; i < project_ids->len; i++)
    {
      const char *id = g_ptr_array_index (project_ids, i);

      if (id != NULL && *id != '\0')
        json_builder_add_string_value (builder, id);
    }
  json_builder_end_array (builder);
  root = json_builder_get_root (builder);
  ids_json = json_to_string (root, FALSE);
  escaped = g_uri_escape_string (ids_json, NULL, FALSE);
  url = g_strdup_printf ("%s/projects?ids=%s",
                         nuvashalauncher_modrinth_get_base_url (), escaped);

  return nuvashalauncher_modrinth_get_async (url, callback, user_data,
                                             projects_by_ids_answer,
                                             NUVASHALAUNCHER_NOT_FOUND_IS_ABSENT);
}

GHashTable *
nuvashalauncher_modrinth_projects_by_ids_finish (GAsyncResult *result,
                                                 GError      **error)
{
  g_return_val_if_fail (nuvashalauncher_task_result_is_valid (result, "nuvashalauncher-task-scope"), NULL);

  return g_task_propagate_pointer (G_TASK (result), error);
}

/* ---------------------------------------------------------- *
 * Dependencies required to install a version
 * ---------------------------------------------------------- */

char *
nuvashalauncher_modrinth_no_compatible_message (NuvashaLauncherContentType type,
                                    const char *minecraft_version,
                                    const char *loader)
{
  const char *version = minecraft_version != NULL ? minecraft_version : "";

  if (nuvashalauncher_content_type_needs_loader (type))
    return g_strdup_printf (_("No compatible version found for Minecraft %s and %s."),
                            version, loader != NULL ? loader : "");

  return g_strdup_printf (_("No compatible version found for Minecraft %s."),
                          version);
}

GPtrArray *
nuvashalauncher_modrinth_resolve_install (NuvashaLauncherModrinthVersion *version,
                              GHashTable *installed, GPtrArray **conflicts,
                              GError **error)
{
  GPtrArray *pending = NULL;

  g_return_val_if_fail (version != NULL, NULL);

  if (conflicts != NULL)
    *conflicts = g_ptr_array_new_with_free_func (
        (GDestroyNotify) nuvashalauncher_modrinth_dependency_free);

  if (version->dependencies == NULL)
    return g_ptr_array_new_with_free_func (
        (GDestroyNotify) nuvashalauncher_modrinth_dependency_free);

  /* Check conflicts only against content installed in this instance. */
  if (conflicts != NULL)
    {
      for (guint i = 0; i < version->dependencies->len; i++)
        {
          NuvashaLauncherModrinthDependency *dependency =
            g_ptr_array_index (version->dependencies, i);

          if (dependency->type != NUVASHALAUNCHER_DEPENDENCY_INCOMPATIBLE ||
              dependency->project_id == NULL || installed == NULL)
            continue;

          if (!g_hash_table_contains (installed, dependency->project_id))
            continue;

          g_ptr_array_add (*conflicts, nuvashalauncher_modrinth_dependency_copy (dependency));
        }
    }

  pending = g_ptr_array_new_with_free_func (
      (GDestroyNotify) nuvashalauncher_modrinth_dependency_free);

  for (guint i = 0; i < version->dependencies->len; i++)
    {
      NuvashaLauncherModrinthDependency *dependency =
        g_ptr_array_index (version->dependencies, i);
      gboolean already = FALSE;

      /* Embedded is inside the file, optional is a choice and
       * incompatible is a conflict: only dependencies the version cannot run
       * without is fetched. */
      if (dependency->type != NUVASHALAUNCHER_DEPENDENCY_REQUIRED)
        continue;

      /* A dependency that names neither a project nor a version cannot be fetched. */
      if (dependency->project_id == NULL && dependency->version_id == NULL)
        {
          g_set_error_literal (error, NUVASHALAUNCHER_MODRINTH_ERROR,
                               NUVASHALAUNCHER_MODRINTH_ERROR_PARSE,
                               "this version requires a dependency that "
                               "names no project");
          g_ptr_array_unref (pending);
          if (conflicts != NULL)
            g_clear_pointer (conflicts, g_ptr_array_unref);
          return NULL;
        }

      /* Ignore self-dependencies. */
      if (dependency->project_id != NULL && version->project_id != NULL &&
          *version->project_id != '\0' &&
          g_strcmp0 (dependency->project_id, version->project_id) == 0)
        continue;

      if (dependency->project_id != NULL && installed != NULL &&
          g_hash_table_contains (installed, dependency->project_id))
        continue;

      /* A pin is stricter than a project-only requirement. Keep distinct pins
       * so the planner can reject an incompatible pair. */
      for (guint j = 0; j < pending->len && !already; j++)
        {
          NuvashaLauncherModrinthDependency *one = g_ptr_array_index (pending, j);

          if (dependency->project_id != NULL && one->project_id != NULL)
            {
              if (g_strcmp0 (one->project_id, dependency->project_id) != 0)
                continue;
              if (one->version_id == NULL && dependency->version_id != NULL)
                one->version_id = g_strdup (dependency->version_id);
              already = dependency->version_id == NULL ||
                        g_strcmp0 (one->version_id, dependency->version_id) == 0;
            }
          else if (dependency->version_id != NULL && one->version_id != NULL)
            already = g_strcmp0 (one->version_id, dependency->version_id) == 0;
        }

      if (already)
        continue;

      g_ptr_array_add (pending, nuvashalauncher_modrinth_dependency_copy (dependency));
    }

  return pending;
}
