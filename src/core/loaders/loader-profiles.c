/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "loaders.h"
#include "loaders-private.h"

#include "download/download.h"
#include "download/downloads.h"
#include "minecraft/minecraft-resolve.h"
#include "util/task-private.h"

#include <json-glib/json-glib.h>
#include <string.h>

/* ---------------------------------------------------------- *
 * The document of one loader version
 * ---------------------------------------------------------- */

/* The libraries of a loader profile publish a maven address instead of a
 * download: a name and the repository the jar lives in. Turning that into
 * the download the address means is what lets the one resolve module
 * fetch everything from the library list of the merged document.
 *
 * @root is the parsed profile and is modified in place. */
gboolean
give_libraries_their_downloads (JsonNode *root, GError **error)
{
  JsonObject *object = json_node_get_object (root);
  JsonNode *libraries = json_object_get_member (object, "libraries");

  if (libraries == NULL || !JSON_NODE_HOLDS_ARRAY (libraries))
    return TRUE;

  {
    JsonArray *array = json_node_get_array (libraries);

    for (guint i = 0; i < json_array_get_length (array); i++)
      {
        JsonNode *entry = json_array_get_element (array, i);
        JsonObject *library = NULL;
        JsonNode *name = NULL;
        JsonNode *address = NULL;
        JsonObject *artifact = NULL;
        g_autofree char *path = NULL;
        g_autofree char *url = NULL;
        const char *coordinate = NULL;
        const char *repository = NULL;

        if (!JSON_NODE_HOLDS_OBJECT (entry))
          continue;

        library = json_node_get_object (entry);

        /* A library that already says where its jar comes from is left
           exactly as it is. */
        if (json_object_has_member (library, "downloads"))
          continue;

        name = json_object_get_member (library, "name");
        address = json_object_get_member (library, "url");

        if (name == NULL || !JSON_NODE_HOLDS_VALUE (name) ||
            json_node_get_value_type (name) != G_TYPE_STRING)
          {
            g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR, NUVASHALAUNCHER_LOADERS_ERROR_NO_MAVEN,
                         "a library of the loader profile names no jar to "
                         "download");
            return FALSE;
          }

        coordinate = json_node_get_string (name);
        if (address == NULL || JSON_NODE_HOLDS_NULL (address))
          {
            repository = "https://libraries.minecraft.net/";
          }
        else if (JSON_NODE_HOLDS_VALUE (address) &&
                 json_node_get_value_type (address) == G_TYPE_STRING)
          {
            repository = json_node_get_string (address);
          }
        else
          {
            g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR, NUVASHALAUNCHER_LOADERS_ERROR_NO_MAVEN,
                         "a library of the loader profile names no jar to "
                         "download");
            return FALSE;
          }

        if (!g_str_has_prefix (repository, "https://"))
          {
            g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR,
                         NUVASHALAUNCHER_LOADERS_ERROR_NO_MAVEN,
                         "the loader repository is not an HTTPS address");
            return FALSE;
          }

        path = nuvashalauncher_resolve_maven_path (coordinate);

        /* The path is written into the library directory later on, so it
           has to be a name and nothing else. */
        if (path == NULL || !nuvashalauncher_resolve_entry_name_is_safe (path))
          {
            g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR, NUVASHALAUNCHER_LOADERS_ERROR_NO_MAVEN,
                         "the coordinates \"%s\" are no library path", coordinate);
            return FALSE;
          }

        url = g_str_has_suffix (repository, "/")
                ? g_strconcat (repository, path, NULL)
                : g_strconcat (repository, "/", path, NULL);

        artifact = json_object_new ();
        json_object_set_string_member (artifact, "path", path);
        json_object_set_string_member (artifact, "url", url);

        /* What the profile published about the bytes, when it published
           anything: sha1 is what the resolve module verifies. */
        {
          JsonNode *sha1 = json_object_get_member (library, "sha1");

          if (sha1 != NULL && JSON_NODE_HOLDS_VALUE (sha1) &&
              json_node_get_value_type (sha1) == G_TYPE_STRING)
            json_object_set_string_member (artifact, "sha1",
                                           json_node_get_string (sha1));
        }

        {
          JsonObject *downloads = json_object_new ();

          json_object_set_object_member (downloads, "artifact", artifact);
          json_object_set_object_member (library, "downloads", downloads);
        }
      }
  }

  return TRUE;
}

typedef struct {
  GTask *task;
  NuvashaLauncherTaskScope *scope;
} ProfileRequest;

static void
profile_request_free (gpointer data)
{
  ProfileRequest *request = data;

  g_clear_object (&request->task);
  g_clear_pointer (&request->scope, nuvashalauncher_task_scope_unref);
  g_free (request);
}

/* The document a profile is, with the downloads its libraries mean, in
   the shape nuvashalauncher resolves. */
static NuvashaLauncherVersionDescription *
profile_from_root (JsonNode *root, GError **error)
{
  if (root == NULL || !JSON_NODE_HOLDS_OBJECT (root))
    {
      g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR, NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER,
                   "the loader did not answer with a version document");
      return NULL;
    }

  if (!give_libraries_their_downloads (root, error))
    return NULL;

  return nuvashalauncher_version_description_new_from_node (root, error);
}

NuvashaLauncherVersionDescription *
nuvashalauncher_loaders_profile_from_json (const char *json, gssize length,
                               GError **error)
{
  g_autoptr (JsonParser) parser = NULL;

  g_return_val_if_fail (json != NULL, NULL);
  g_return_val_if_fail (error == NULL || *error == NULL, NULL);

  parser = json_parser_new ();

  if (!json_parser_load_from_data (parser, json, length, error))
    return NULL;

  return profile_from_root (json_parser_get_root (parser), error);
}

static void
profile_loaded (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                gpointer user_data)
{
  ProfileRequest *request = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (JsonParser) parser = NULL;
  NuvashaLauncherVersionDescription *description = NULL;

  parser = nuvashalauncher_download_json_finish (result, &error);

  if (error == NULL)
    description = profile_from_root (json_parser_get_root (parser), &error);

  if (error != NULL)
    nuvashalauncher_task_scope_return_error (request->scope, g_steal_pointer (&error));
  else
    nuvashalauncher_task_scope_return_pointer (request->scope, description, g_object_unref);

  profile_request_free (request);
}

NuvashaLauncherTaskScope *
nuvashalauncher_loaders_profile_async (NuvashaLauncherLoader           loader,
                           const char         *game_version,
                           const char         *loader_version,
                           GAsyncReadyCallback callback,
                           gpointer            user_data)
{
  g_return_val_if_fail (game_version != NULL, NULL);
  g_return_val_if_fail (loader_version != NULL, NULL);

  g_autoptr (NuvashaLauncherTaskScope) scope =
    nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
  ProfileRequest *request = NULL;
  const char *base = NULL;
  g_autofree char *url = NULL;
  g_autofree char *quoted_game = NULL;
  g_autofree char *quoted_loader = NULL;

  base = loader_meta (loader);
  quoted_game = g_uri_escape_string (game_version, NULL, FALSE);
  quoted_loader = g_uri_escape_string (loader_version, NULL, FALSE);

  request = g_new0 (ProfileRequest, 1);

  request->task = g_object_ref (nuvashalauncher_task_scope_task (scope));
  request->scope = nuvashalauncher_task_scope_ref (scope);

  nuvashalauncher_task_scope_set_check_cancellable (request->scope, FALSE);

  if (base == NULL)
    {
      nuvashalauncher_task_scope_return_error_deferred (
        request->scope,
        g_error_new (NUVASHALAUNCHER_LOADERS_ERROR, NUVASHALAUNCHER_LOADERS_ERROR_UNSUPPORTED,
                     "%s publishes an installer instead of a version "
                     "document: nuvashalauncher_loaders_install_async() is what "
                     "installs it", nuvashalauncher_loader_display_name (loader)));
      profile_request_free (request);
      return g_steal_pointer (&scope);
    }

  /* The profile is a version document of its own that inherits from the
     Minecraft version: merging it over that version is what a loader
     instance runs. */
  url = g_strdup_printf ("%s/versions/loader/%s/%s/profile/json", base,
                         quoted_game, quoted_loader);

  nuvashalauncher_task_scope_release_when_done (
    nuvashalauncher_download_json_metadata_cached_async (nuvashalauncher_downloads_get_service (), url, profile_loaded, request),
    nuvashalauncher_task_scope_get_cancellable (scope));

  return g_steal_pointer (&scope);
}

NuvashaLauncherVersionDescription *
nuvashalauncher_loaders_profile_finish (GAsyncResult *result, GError **error)
{
  g_return_val_if_fail (nuvashalauncher_task_result_is_valid (result, "nuvashalauncher-task-scope"), NULL);

  return g_task_propagate_pointer (G_TASK (result), error);
}
