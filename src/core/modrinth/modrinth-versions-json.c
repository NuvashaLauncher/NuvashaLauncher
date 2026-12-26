/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Modrinth version, file and dependency models and parsers. */

#include "modrinth-private.h"
#include "loaders/loaders.h"
#include "modrinth-json-private.h"
#include "util/json.h"

#include <json-glib/json-glib.h>
#include <string.h>

/* ---------------------------------------------------------- *
 * Versions
 * ---------------------------------------------------------- */

/* Modrinth writes nothing for "required", which is the kind an install
 * has to fetch, so a dependency without the field is that one. */
static NuvashaLauncherCatalogDependencyType
dependency_type_from_string (const char *value)
{
  if (value == NULL || *value == '\0' || g_strcmp0 (value, "required") == 0)
    return NUVASHALAUNCHER_DEPENDENCY_REQUIRED;
  if (g_strcmp0 (value, "optional") == 0)
    return NUVASHALAUNCHER_DEPENDENCY_OPTIONAL;
  if (g_strcmp0 (value, "embedded") == 0)
    return NUVASHALAUNCHER_DEPENDENCY_EMBEDDED;
  if (g_strcmp0 (value, "incompatible") == 0)
    return NUVASHALAUNCHER_DEPENDENCY_INCOMPATIBLE;

  /* Default unrecognized future dependency types to optional rather than
   * auto-installing them as required. */
  return NUVASHALAUNCHER_DEPENDENCY_OPTIONAL;
}

static gboolean
filename_is_safe (const char *filename)
{
  if (filename == NULL || *filename == '\0')
    return FALSE;

  if (g_strcmp0 (filename, ".") == 0 || g_strcmp0 (filename, "..") == 0)
    return FALSE;

  for (const unsigned char *p = (const unsigned char *) filename; *p != '\0'; p++)
    {
      if (*p == '/' || *p == '\\' || *p < 0x20 || *p == 0x7f)
        return FALSE;
    }

  return TRUE;
}

/* One file of a version answer, or NULL when it names no file and no
 * url, which is nothing to download. */
static NuvashaLauncherCatalogFile *
file_from_node (JsonNode *node)
{
  g_autofree char *filename = nuvashalauncher_json_string (node, "filename");
  g_autofree char *url = nuvashalauncher_json_string (node, "url");
  g_autofree char *sha1 = NULL;
  g_autofree char *sha512 = NULL;
  NuvashaLauncherCatalogFile *file = NULL;

  if (!filename_is_safe (filename) || url == NULL)
    return NULL;

  {
    JsonNode *hashes = json_object_get_member (nuvashalauncher_json_object_of (node), "hashes");

    if (hashes != NULL)
      {
        sha1 = nuvashalauncher_json_string (hashes, "sha1");
        sha512 = nuvashalauncher_json_string (hashes, "sha512");
      }
  }

  file = g_new0 (NuvashaLauncherCatalogFile, 1);
  file->filename = g_steal_pointer (&filename);
  file->url = g_steal_pointer (&url);
  file->sha1 = g_steal_pointer (&sha1);
  file->sha512 = g_steal_pointer (&sha512);
  file->primary = nuvashalauncher_json_boolean (node, "primary", FALSE);
  file->size = (goffset) nuvashalauncher_json_int (node, "size", 0);

  return file;
}

static NuvashaLauncherCatalogDependency *
dependency_from_node (JsonNode *node)
{
  g_autofree char *type = nuvashalauncher_json_string (node, "dependency_type");
  NuvashaLauncherCatalogDependency *dependency = g_new0 (NuvashaLauncherCatalogDependency, 1);

  dependency->type = dependency_type_from_string (type);
  dependency->project_id = nuvashalauncher_json_string (node, "project_id");
  dependency->version_id = nuvashalauncher_json_string (node, "version_id");
  dependency->file_name = nuvashalauncher_json_string (node, "file_name");

  return dependency;
}

/* One version answer, or NULL when there is nothing installable in it:
 * without an id it cannot be asked about again, and without a file
 * there is nothing to download. */
static NuvashaLauncherCatalogVersion *
version_from_node (JsonNode *node)
{
  NuvashaLauncherCatalogVersion *version = NULL;
  JsonNode *array_node = NULL;

  if (nuvashalauncher_json_object_of (node) == NULL)
    return NULL;

  version = g_new0 (NuvashaLauncherCatalogVersion, 1);
  version->version_id = nuvashalauncher_json_string (node, "id");
  version->project_id = nuvashalauncher_json_string (node, "project_id");
  version->name = nuvashalauncher_json_string (node, "name");
  version->version_number = nuvashalauncher_json_string (node, "version_number");
  version->version_type = nuvashalauncher_json_string (node, "version_type");
  version->changelog = nuvashalauncher_json_string (node, "changelog");
  version->date_published = nuvashalauncher_json_string (node, "date_published");
  if (version->date_published != NULL && *version->date_published != '\0')
    {
      g_autoptr (GDateTime) dt = g_date_time_new_from_iso8601 (version->date_published, NULL);
      if (dt != NULL)
        {
          version->published_usec =
            g_date_time_to_unix (dt) * G_USEC_PER_SEC +
            g_date_time_get_microsecond (dt);
          version->has_published_usec = TRUE;
        }
    }
  version->downloads = (guint64) nuvashalauncher_json_int (node, "downloads", 0);
  version->game_versions = nuvashalauncher_json_string_array (node, "game_versions");
  version->loaders = nuvashalauncher_json_string_array (node, "loaders");

  version->files =
    g_ptr_array_new_with_free_func ((GDestroyNotify) nuvashalauncher_catalog_file_free);
  array_node = json_object_get_member (nuvashalauncher_json_object_of (node), "files");

  if (array_node != NULL && JSON_NODE_HOLDS_ARRAY (array_node))
    {
      JsonArray *array = json_node_get_array (array_node);
      guint length = json_array_get_length (array);

      for (guint i = 0; i < length; i++)
        {
          NuvashaLauncherCatalogFile *file =
            file_from_node (json_array_get_element (array, i));

          if (file != NULL)
            g_ptr_array_add (version->files, file);
        }
    }

  version->dependencies = g_ptr_array_new_with_free_func (
      (GDestroyNotify) nuvashalauncher_catalog_dependency_free);
  array_node = json_object_get_member (nuvashalauncher_json_object_of (node), "dependencies");

  if (array_node != NULL && JSON_NODE_HOLDS_ARRAY (array_node))
    {
      JsonArray *array = json_node_get_array (array_node);
      guint length = json_array_get_length (array);

      for (guint i = 0; i < length; i++)
        {
          JsonNode *item = json_array_get_element (array, i);

          if (nuvashalauncher_json_object_of (item) != NULL)
            g_ptr_array_add (version->dependencies, dependency_from_node (item));
        }
    }

  if (version->version_id == NULL || version->files->len == 0)
    {
      nuvashalauncher_catalog_version_free (version);
      return NULL;
    }

  if (version->project_id == NULL)
    version->project_id = g_strdup ("");

  if (version->name == NULL)
    version->name = g_strdup (version->version_id);

  if (version->version_number == NULL)
    version->version_number = g_strdup ("");

  if (version->changelog == NULL)
    version->changelog = g_strdup ("");

  if (version->date_published == NULL)
    version->date_published = g_strdup ("");

  return version;
}

NuvashaLauncherCatalogVersion *
nuvashalauncher_modrinth_version_from_node (JsonNode *root, GError **error)
{
  NuvashaLauncherCatalogVersion *version = NULL;

  if (root == NULL)
    {
      g_set_error_literal (error, NUVASHALAUNCHER_MODRINTH_ERROR,
                           NUVASHALAUNCHER_MODRINTH_ERROR_PARSE,
                           "the answer is not a version with a file");
      return NULL;
    }

  version = version_from_node (root);

  if (version == NULL)
    {
      g_set_error_literal (error, NUVASHALAUNCHER_MODRINTH_ERROR,
                           NUVASHALAUNCHER_MODRINTH_ERROR_PARSE,
                           "the answer is not a version with a file");
      return NULL;
    }

  return version;
}

NuvashaLauncherCatalogVersion *
nuvashalauncher_modrinth_version_from_json (const char *json, gssize length,
                                GError **error)
{
  g_autoptr (JsonNode) root = nuvashalauncher_modrinth_root_node (json, length, error);

  if (root == NULL)
    return NULL;

  return nuvashalauncher_modrinth_version_from_node (root, error);
}

GHashTable *
nuvashalauncher_modrinth_updates_from_node (JsonNode *root, GError **error)
{
  JsonObject *object = nuvashalauncher_json_object_of (root);
  g_autoptr (GHashTable) updates = NULL;
  g_autoptr (GList) keys = NULL;

  if (object == NULL)
    {
      g_set_error_literal (error, NUVASHALAUNCHER_MODRINTH_ERROR,
                           NUVASHALAUNCHER_MODRINTH_ERROR_PARSE,
                           "the updates answer is not a JSON object");
      return NULL;
    }

  updates = g_hash_table_new_full (g_str_hash, g_str_equal, g_free,
                                   (GDestroyNotify) nuvashalauncher_catalog_version_free);
  keys = json_object_get_members (object);

  for (GList *l = keys; l != NULL; l = l->next)
    {
      const char *hash = l->data;
      JsonNode *member = json_object_get_member (object, hash);
      NuvashaLauncherCatalogVersion *version = NULL;

      if (hash == NULL || *hash == '\0' || member == NULL ||
          JSON_NODE_HOLDS_NULL (member))
        continue;

      version = version_from_node (member);
      if (version != NULL)
        g_hash_table_insert (updates, g_strdup (hash), version);
    }

  return g_steal_pointer (&updates);
}

GHashTable *
nuvashalauncher_modrinth_updates_from_json (const char *json, gssize length,
                                            GError **error)
{
  g_autoptr (JsonNode) root = nuvashalauncher_modrinth_root_node (json, length, error);

  if (root == NULL)
    return NULL;

  return nuvashalauncher_modrinth_updates_from_node (root, error);
}

/* The one rule of compatibility.
 *
 * A mod runs on one Minecraft version and one loader; a resource pack
 * and a shader pack are loaded by the game itself, so the Minecraft
 * version is all that decides them. FALSE is the answer that keeps an
 * incompatible version out of every list. */
gboolean
nuvashalauncher_modrinth_version_fits (NuvashaLauncherCatalogVersion *version, NuvashaLauncherContentType type,
                          const char *minecraft_version, const char *loader)
{
  if (version == NULL || minecraft_version == NULL ||
      *minecraft_version == '\0')
    return FALSE;

  if (!nuvashalauncher_modrinth_string_array_has (version->game_versions, minecraft_version))
    return FALSE;

  if (type == NUVASHALAUNCHER_CONTENT_DATAPACK)
    return nuvashalauncher_modrinth_string_array_has (version->loaders, "datapack");

  if (!nuvashalauncher_content_type_needs_loader (type))
    return TRUE;

  if (loader == NULL || *loader == '\0')
    return FALSE;

  /* A mod that names no loader is one the loader runs itself, so it is
   * nothing to offer for an instance that has one. */
  if (version->loaders == NULL || version->loaders->len == 0)
    return FALSE;

  gboolean neoforge_1201 =
    nuvashalauncher_loader_modrinth_name_is_neoforge_1201 (loader, minecraft_version);

  for (guint i = 0; i < version->loaders->len; i++)
    {
      const char *vloader = g_ptr_array_index (version->loaders, i);

      if (nuvashalauncher_modrinth_loader_runs (loader, vloader) ||
          (neoforge_1201 && g_strcmp0 (vloader, "forge") == 0))
        return TRUE;
    }

  return FALSE;
}

/* Newest first, which is the order a list of versions is read in. */
static int
compare_by_date (gconstpointer a, gconstpointer b)
{
  const NuvashaLauncherCatalogVersion *left = *(const NuvashaLauncherCatalogVersion *const *) a;
  const NuvashaLauncherCatalogVersion *right = *(const NuvashaLauncherCatalogVersion *const *) b;

  if (left->has_published_usec && right->has_published_usec)
    {
      if (right->published_usec > left->published_usec)
        return 1;
      if (right->published_usec < left->published_usec)
        return -1;
      return 0;
    }

  return g_strcmp0 (right->date_published, left->date_published);
}

GPtrArray *
nuvashalauncher_modrinth_versions_from_node (JsonNode *root,
                                             NuvashaLauncherContentType type,
                                             const char *minecraft_version,
                                             const char *loader, GError **error)
{
  GPtrArray *versions = NULL;
  JsonArray *array = NULL;
  guint count = 0;
  guint compatible = 0;

  if (root == NULL || !JSON_NODE_HOLDS_ARRAY (root))
    {
      g_set_error_literal (error, NUVASHALAUNCHER_MODRINTH_ERROR,
                           NUVASHALAUNCHER_MODRINTH_ERROR_PARSE,
                           "the versions answer is not a list");
      return NULL;
    }

  versions = g_ptr_array_new_with_free_func (
      (GDestroyNotify) nuvashalauncher_catalog_version_free);
  array = json_node_get_array (root);
  count = json_array_get_length (array);

  for (guint i = 0; i < count; i++)
    {
      NuvashaLauncherCatalogVersion *version =
        version_from_node (json_array_get_element (array, i));

      if (version == NULL)
        continue;

      /* The server was already asked for these, so what is left here is
       * the check that keeps an incompatible version out of the list. */
      if (!nuvashalauncher_modrinth_version_fits (version, type, minecraft_version,
                                      loader))
        {
          nuvashalauncher_catalog_version_free (version);
          continue;
        }

      g_ptr_array_add (versions, version);
      compatible++;
    }

  if (compatible == 0)
    {
      g_autofree char *message = nuvashalauncher_modrinth_no_compatible_message (
          type, minecraft_version, loader);

      g_ptr_array_unref (versions);
      g_set_error (error, NUVASHALAUNCHER_MODRINTH_ERROR, NUVASHALAUNCHER_MODRINTH_ERROR_NOT_FOUND,
                   "%s", message);
      return NULL;
    }

  g_ptr_array_sort (versions, compare_by_date);

  return versions;
}

GPtrArray *
nuvashalauncher_modrinth_versions_from_json (const char *json, gssize length,
                                 NuvashaLauncherContentType type,
                                 const char *minecraft_version,
                                 const char *loader, GError **error)
{
  g_autoptr (JsonParser) parser = json_parser_new ();
  g_autoptr (GError) parse_error = NULL;

  if (!json_parser_load_from_data (parser, json != NULL ? json : "",
                                   json != NULL ? length : 0, &parse_error))
    {
      g_propagate_error (error, g_steal_pointer (&parse_error));
      return NULL;
    }

  return nuvashalauncher_modrinth_versions_from_node (
      json_parser_get_root (parser), type, minecraft_version, loader, error);
}
