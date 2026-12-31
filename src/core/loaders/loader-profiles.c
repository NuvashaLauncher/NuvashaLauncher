/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "util/json.h"
#include "loaders.h"
#include "loaders-private.h"

#include "download/download.h"
#include "download/downloads.h"
#include "minecraft/minecraft-resolve.h"
#include "util/task.h"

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
  JsonArray *array = nuvashalauncher_json_object_get_array (json_node_get_object (root), "libraries");
  for (guint i = 0; array && i < json_array_get_length (array); i++)
    {
      JsonObject *library = nuvashalauncher_json_object_of (json_array_get_element (array, i));
      if (!library || json_object_has_member (library, "downloads"))
        continue;

      const char *coordinate = nuvashalauncher_json_object_get_string (library, "name");
      JsonNode *address = json_object_get_member (library, "url");
      const char *repository = !address || JSON_NODE_HOLDS_NULL (address)
        ? "https://libraries.minecraft.net/" : nuvashalauncher_json_string_of (address);
      if (!coordinate || !repository)
        {
          g_set_error_literal (error, NUVASHALAUNCHER_LOADERS_ERROR,
                               NUVASHALAUNCHER_LOADERS_ERROR_NO_MAVEN,
                               "a library of the loader profile names no jar to download");
          return FALSE;
        }

      if (!g_str_has_prefix (repository, "https://"))
        {
          g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR,
                       NUVASHALAUNCHER_LOADERS_ERROR_NO_MAVEN,
                       "the loader repository is not an HTTPS address");
          return FALSE;
        }

      g_autofree char *path = nuvashalauncher_resolve_maven_path (coordinate);

      /* The path is written into the library directory later on, so it
         has to be a name and nothing else. */
      if (path == NULL)
        {
          g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR, NUVASHALAUNCHER_LOADERS_ERROR_NO_MAVEN,
                       "the coordinates \"%s\" are no library path", coordinate);
          return FALSE;
        }

      g_autofree char *url = g_str_has_suffix (repository, "/")
              ? g_strconcat (repository, path, NULL)
              : g_strconcat (repository, "/", path, NULL);

      JsonObject *artifact = json_object_new ();
      json_object_set_string_member (artifact, "path", path);
      json_object_set_string_member (artifact, "url", url);

      const char *sha1 = nuvashalauncher_json_object_get_string (library, "sha1");
      if (sha1)
        json_object_set_string_member (artifact, "sha1", sha1);

      JsonObject *downloads = json_object_new ();
      json_object_set_object_member (downloads, "artifact", artifact);
      json_object_set_object_member (library, "downloads", downloads);
    }

  return TRUE;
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
  g_autoptr (JsonNode) root = NULL;
  if (!loader_parse_document (json, length, &root, error))
    return NULL;
  return profile_from_root (root, error);
}

static void
profile_loaded (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                gpointer user_data)
{
  g_autoptr (NuvashaLauncherTaskScope) scope = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (JsonParser) parser = NULL;
  NuvashaLauncherVersionDescription *description = NULL;

  parser = nuvashalauncher_download_json_finish (result, &error);

  if (error == NULL)
    description = profile_from_root (json_parser_get_root (parser), &error);

  if (error != NULL)
    nuvashalauncher_task_scope_return_error (scope, g_steal_pointer (&error));
  else
    nuvashalauncher_task_scope_return_pointer (scope, description, g_object_unref);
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
  g_autofree char *base = loader_meta_versions_url (loader, game_version);
  g_autofree char *url = NULL;
  g_autofree char *quoted_loader = NULL;

  nuvashalauncher_task_scope_set_check_cancellable (scope, FALSE);

  if (base == NULL)
    {
      nuvashalauncher_task_scope_return_error_deferred (
        scope,
        g_error_new (NUVASHALAUNCHER_LOADERS_ERROR, NUVASHALAUNCHER_LOADERS_ERROR_UNSUPPORTED,
                     "%s publishes an installer instead of a version "
                     "document: nuvashalauncher_loaders_install_async() is what "
                     "installs it", nuvashalauncher_loader_display_name (loader)));
      return g_steal_pointer (&scope);
    }

  /* The profile is a version document of its own that inherits from the
     Minecraft version: merging it over that version is what a loader
     instance runs. */
  quoted_loader = g_uri_escape_string (loader_version, NULL, FALSE);
  url = g_strdup_printf ("%s/%s/profile/json", base, quoted_loader);

  nuvashalauncher_task_scope_release_when_done (
    nuvashalauncher_download_json_metadata_cached_async (
      nuvashalauncher_downloads_get_service (), url, profile_loaded, nuvashalauncher_task_scope_ref (scope)),
    nuvashalauncher_task_scope_get_cancellable (scope));

  return g_steal_pointer (&scope);
}

NuvashaLauncherVersionDescription *
nuvashalauncher_loaders_profile_finish (GAsyncResult *result, GError **error)
{
  g_return_val_if_fail (nuvashalauncher_task_result_is_valid (result, NULL), NULL);

  return g_task_propagate_pointer (G_TASK (result), error);
}
