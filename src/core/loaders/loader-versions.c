/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "loaders.h"
#include "util/task.h"
#include "loaders-private.h"

#include "download/download.h"
#include "download/downloads.h"
#include "minecraft/minecraft-resolve.h"
#include "util/i18n.h"

#include <json-glib/json-glib.h>
#include <string.h>

/* ---------------------------------------------------------- *
 * Which loaders exist
 * ---------------------------------------------------------- */

/* A loader is in this list once it has been seen to start a game here,
   and the combo rows show nothing else. */
static const NuvashaLauncherLoader supported[] = {
  NUVASHALAUNCHER_LOADER_VANILLA,
  NUVASHALAUNCHER_LOADER_FABRIC,
  NUVASHALAUNCHER_LOADER_QUILT,
  NUVASHALAUNCHER_LOADER_NEOFORGE,
  NUVASHALAUNCHER_LOADER_FORGE,
  NUVASHALAUNCHER_LOADER_CUSTOM
};

#define SUPPORTED_COUNT (G_N_ELEMENTS (supported))

const NuvashaLauncherLoader *
nuvashalauncher_loaders_supported (void)
{
  return supported;
}

guint
nuvashalauncher_loaders_supported_count (void)
{
  return SUPPORTED_COUNT;
}

gboolean
nuvashalauncher_loader_is_supported (NuvashaLauncherLoader loader)
{
  for (guint i = 0; i < SUPPORTED_COUNT; i++)
    {
      if (supported[i] == loader)
        return TRUE;
    }

  return FALSE;
}

const char *
nuvashalauncher_loader_display_name (NuvashaLauncherLoader loader)
{
  switch (loader)
    {
    case NUVASHALAUNCHER_LOADER_VANILLA:
      return _("Vanilla");

    case NUVASHALAUNCHER_LOADER_FABRIC:
      return _("Fabric");

    case NUVASHALAUNCHER_LOADER_QUILT:
      return _("Quilt");

    case NUVASHALAUNCHER_LOADER_FORGE:
      return _("Forge");

    case NUVASHALAUNCHER_LOADER_NEOFORGE:
      return _("NeoForge");

    case NUVASHALAUNCHER_LOADER_CUSTOM:
      return _("Custom");
    }

  return _("Vanilla");
}

void
nuvashalauncher_loader_version_free (NuvashaLauncherLoaderVersion *version)
{
  if (version == NULL)
    return;

  g_free (version->version);
  g_free (version);
}

/* ---------------------------------------------------------- *
 * Comparing versions
 * ---------------------------------------------------------- */

/* Compares two versions the way a version reads: a run of digits is
 * compared as a number on both sides, so that "47.100" is newer than
 * "47.99", and everything else as text. */
static int
compare_versions (const char *left, const char *right)
{
  while (*left != '\0' && *right != '\0')
    {
      int result;

      if (g_ascii_isdigit (*left) && g_ascii_isdigit (*right))
        {
          const char *left_end = left;
          const char *right_end = right;
          const char *left_significant = left;
          const char *right_significant = right;
          gsize left_length;
          gsize right_length;

          while (g_ascii_isdigit (*left_end))
            left_end++;
          while (g_ascii_isdigit (*right_end))
            right_end++;

          while (left_significant < left_end && *left_significant == '0')
            left_significant++;
          while (right_significant < right_end && *right_significant == '0')
            right_significant++;

          left_length = left_end - left_significant;
          right_length = right_end - right_significant;

          if (left_length != right_length)
            result = left_length > right_length ? 1 : -1;
          else
            result = left_length == 0
                       ? 0
                       : memcmp (left_significant, right_significant,
                                 left_length);

          if (result != 0)
            return result;

          left = left_end;
          right = right_end;
          continue;
        }

      if (*left != *right)
        return ((guchar) *left > (guchar) *right) ? 1 : -1;

      left++;
      right++;
    }

  if (*left == *right)
    return 0;

  /* Semver pre-release precedence: "21.1.0-beta" is older than "21.1.0". */
  if (*left == '\0')
    return (*right == '-') ? 1 : -1;
  return (*left == '-') ? -1 : 1;
}

/* TRUE when @version is a final release. A pre-release carries something
   after the numbers ("-beta.9", "-pre.3", "-rc.1"), and that is what a
   loader that publishes no flag of its own is read by. */
static gboolean
version_is_final (const char *version)
{
  if (version == NULL || *version == '\0')
    return FALSE;

  gboolean has_digit = FALSE;
  gboolean prev_dot = TRUE;

  for (const char *p = version; *p != '\0'; p++)
    {
      if (g_ascii_isdigit (*p))
        {
          has_digit = TRUE;
          prev_dot = FALSE;
        }
      else if (*p == '.')
        {
          if (prev_dot)
            return FALSE;
          prev_dot = TRUE;
        }
      else if (*p == '-' && has_digit && !prev_dot)
        {
          /* Legacy Forge appends "-1.7.10" / "-1.8.9" (a numeric MC version)
             after the build number; treat a purely numeric dotted suffix as
             part of a final release, while "-beta"/"-rc" remains unstable. */
          const char *q = p + 1;
          gboolean suffix_digit = FALSE;
          gboolean suffix_prev_dot = TRUE;
          while (*q != '\0')
            {
              if (g_ascii_isdigit (*q))
                {
                  suffix_digit = TRUE;
                  suffix_prev_dot = FALSE;
                }
              else if (*q == '.')
                {
                  if (suffix_prev_dot)
                    return FALSE;
                  suffix_prev_dot = TRUE;
                }
              else
                return FALSE;
              q++;
            }
          return suffix_digit && !suffix_prev_dot;
        }
      else
        return FALSE;
    }

  return has_digit && !prev_dot;
}

static char *custom_meta_base_url = NULL;

void
nuvashalauncher_loaders_set_meta_base_url (const char *base_url)
{
  g_free (custom_meta_base_url);
  custom_meta_base_url = (base_url != NULL && base_url[0] != '\0')
    ? g_strdup (base_url) : NULL;
}

/* How @loader is reached. NULL for a loader this module does not know,
 * and for the loaders that have no meta service: those are reached
 * through their own maven instead, see loader_maven(). */
const char *
loader_meta (NuvashaLauncherLoader loader)
{
  switch (loader)
    {
    case NUVASHALAUNCHER_LOADER_FABRIC:
      return custom_meta_base_url != NULL ? custom_meta_base_url : NUVASHALAUNCHER_FABRIC_META_URL;

    case NUVASHALAUNCHER_LOADER_QUILT:
      return custom_meta_base_url != NULL ? custom_meta_base_url : NUVASHALAUNCHER_QUILT_META_URL;

    default:
      return NULL;
    }
}

/* The maven a loader publishes its installer and its artifacts in, and
 * where in it the loader itself lives. NULL for a loader that has no
 * maven. */
const char *
loader_maven (NuvashaLauncherLoader loader, const char **coordinate)
{
  switch (loader)
    {
    case NUVASHALAUNCHER_LOADER_NEOFORGE:
      *coordinate = "net/neoforged/neoforge";
      return NUVASHALAUNCHER_NEOFORGE_MAVEN_URL;

    case NUVASHALAUNCHER_LOADER_FORGE:
      *coordinate = "net/minecraftforge/forge";
      return NUVASHALAUNCHER_FORGE_MAVEN_URL;

    default:
      *coordinate = NULL;
      return NULL;
    }
}

/* The host the version list API of a maven loader hangs off. It is not
 * always the base the artifacts live in: NeoForge keeps its repository
 * under /releases while its API is on the host itself, so asking
 * <repo>/api/... about it answers 404. NULL for a loader with no maven. */
static const char *
loader_maven_api (NuvashaLauncherLoader loader)
{
  switch (loader)
    {
    case NUVASHALAUNCHER_LOADER_NEOFORGE:
      return NUVASHALAUNCHER_NEOFORGE_API_URL;

    case NUVASHALAUNCHER_LOADER_FORGE:
      return NUVASHALAUNCHER_FORGE_API_URL;

    default:
      return NULL;
    }
}

gboolean
nuvashalauncher_loader_publishes_an_installer (NuvashaLauncherLoader loader)
{
  const char *coordinate = NULL;

  return loader_maven (loader, &coordinate) != NULL;
}

/* Separator between the Minecraft and loader versions. */
static char
loader_version_separator (NuvashaLauncherLoader loader)
{
  return loader == NUVASHALAUNCHER_LOADER_FORGE ? '-' : '.';
}

/* The prefix NeoForge writes in front of its own numbers for a Minecraft
 * version. NeoForge drops the leading "1." of a modern Minecraft version
 * and writes a missing patch as 0: 1.21.1 is "21.1.", 1.21 is "21.0.".
 * A version that is not of the "1.x" shape, such as the snapshot "26.3",
 * is used as it is. */
gboolean
nuvashalauncher_loader_is_neoforge_1201 (NuvashaLauncherLoader loader,
                                         const char           *game_version)
{
  return loader == NUVASHALAUNCHER_LOADER_NEOFORGE &&
         g_strcmp0 (game_version, "1.20.1") == 0;
}

gboolean
nuvashalauncher_loader_modrinth_name_is_neoforge_1201 (const char *loader_name,
                                                       const char *game_version)
{
  return g_strcmp0 (game_version, "1.20.1") == 0 &&
         g_strcmp0 (loader_name, "neoforge") == 0;
}

static char *
neoforge_game_prefix (const char *game_version)
{
  const char *own = game_version;

  /* NeoForge for Minecraft 1.20.1 uses Forge-style "1.20.1-47.1.x" versions. */
  if (g_strcmp0 (game_version, "1.20.1") == 0)
    return g_strdup ("1.20.1-");

  if (g_str_has_prefix (own, "1."))
    own += 2;

  if (strchr (own, '.') == NULL)
    return g_strdup_printf ("%s.0.", own);

  return g_strdup_printf ("%s.", own);
}

gboolean
nuvashalauncher_loaders_version_runs_game (NuvashaLauncherLoader      loader,
                               const char    *loader_version,
                               const char    *game_version)
{
  g_autofree char *prefix = NULL;

  if (loader_version == NULL || game_version == NULL)
    return FALSE;

  /* A loader that has no maven names its versions after nothing, so the
     question is not asked of it. */
  if (!nuvashalauncher_loader_publishes_an_installer (loader))
    return FALSE;

  /* NeoForge names its versions after the Minecraft version in its own
     way, so the prefix is not just the version and a separator. */
  if (loader == NUVASHALAUNCHER_LOADER_NEOFORGE)
    prefix = neoforge_game_prefix (game_version);
  else
    prefix = g_strdup_printf ("%s%c", game_version,
                              loader_version_separator (loader));

  return g_str_has_prefix (loader_version, prefix);
}

/* Return the loader-owned portion of a Maven version string. */
static const char *
loader_version_own_part (NuvashaLauncherLoader   loader,
                         const char *loader_version,
                         const char *game_version)
{
  g_autofree char *neo_prefix = NULL;
  const char *prefix_str = game_version;
  gsize length;

  if (game_version == NULL)
    return loader_version;

  if (loader == NUVASHALAUNCHER_LOADER_NEOFORGE)
    {
      neo_prefix = neoforge_game_prefix (game_version);
      prefix_str = neo_prefix;
    }

  length = strlen (prefix_str);

  if (strncmp (loader_version, prefix_str, length) != 0)
    return loader_version;

  loader_version += length;

  if (*loader_version == loader_version_separator (loader))
    loader_version++;

  return loader_version;
}

/* ---------------------------------------------------------- *
 * The versions a loader offers for a Minecraft version
 * ---------------------------------------------------------- */

typedef struct {
  GTask *task;
  NuvashaLauncherTaskScope *scope;
  NuvashaLauncherLoader loader;
  char *game_version;
} VersionsRequest;

static void
versions_request_free (gpointer data)
{
  VersionsRequest *request = data;

  g_clear_object (&request->task);
  g_clear_pointer (&request->scope, nuvashalauncher_task_scope_unref);
  g_free (request->game_version);
  g_free (request);
}

/* Reads one entry of a version list: {"loader": {"version": …, "stable": …}}. */
static NuvashaLauncherLoaderVersion *
version_from_entry (JsonNode *entry)
{
  JsonNode *loader = NULL;
  JsonObject *object = NULL;
  JsonObject *loader_obj = NULL;
  const char *version = NULL;
  gboolean has_stable_bool = FALSE;
  gboolean json_stable = FALSE;
  NuvashaLauncherLoaderVersion *result = NULL;

  if (!JSON_NODE_HOLDS_OBJECT (entry))
    return NULL;

  object = json_node_get_object (entry);
  loader = json_object_get_member (object, "loader");

  if (loader == NULL || !JSON_NODE_HOLDS_OBJECT (loader))
    return NULL;

  loader_obj = json_node_get_object (loader);
  {
    JsonNode *value = json_object_get_member (loader_obj, "version");

    if (value == NULL || !JSON_NODE_HOLDS_VALUE (value) ||
        json_node_get_value_type (value) != G_TYPE_STRING)
      return NULL;

    version = json_node_get_string (value);
  }

  {
    JsonNode *stable_node = json_object_get_member (loader_obj, "stable");

    if (stable_node != NULL && JSON_NODE_HOLDS_VALUE (stable_node) &&
        json_node_get_value_type (stable_node) == G_TYPE_BOOLEAN)
      {
        has_stable_bool = TRUE;
        json_stable = json_node_get_boolean (stable_node);
      }
  }

  if (version == NULL || *version == '\0')
    return NULL;

  result = g_new0 (NuvashaLauncherLoaderVersion, 1);
  result->version = g_strdup (version);
  /* Fabric Meta sets "stable": true only on the newest promoted release and
   * marks all older final numeric releases "stable": false, while Quilt
   * omits "stable" altogether. Honor explicit "stable": true and treat final
   * numeric releases without pre-release/build suffixes as stable too. */
  result->stable = (has_stable_bool && json_stable) || version_is_final (version);

  return result;
}

/* Newest first: the loader answers in no particular order, and a list a
   user reads has to start with the version to install. */
static int
newest_first (gconstpointer left, gconstpointer right)
{
  const NuvashaLauncherLoaderVersion *one = *(NuvashaLauncherLoaderVersion *const *) left;
  const NuvashaLauncherLoaderVersion *other = *(NuvashaLauncherLoaderVersion *const *) right;

  return -compare_versions (one->version, other->version);
}

/* The versions out of what a loader answered. Nothing is filtered out
   here: what the user asked to see is decided where the list is shown. */
static GPtrArray *
finish_loader_versions (GPtrArray *versions, GError **error)
{
  if (versions->len == 0)
    {
      g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR, NUVASHALAUNCHER_LOADERS_ERROR_NO_VERSIONS,
                   "this loader has no version for this Minecraft version");
      return NULL;
    }

  g_ptr_array_sort (versions, newest_first);

  return g_ptr_array_ref (versions);
}

static GPtrArray *
versions_from_root (JsonNode *root, GError **error)
{
  g_autoptr (GPtrArray) versions = g_ptr_array_new_with_free_func (
    (GDestroyNotify) nuvashalauncher_loader_version_free);

  if (root == NULL || !JSON_NODE_HOLDS_ARRAY (root))
    {
      g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR, NUVASHALAUNCHER_LOADERS_ERROR_NO_VERSIONS,
                   "the loader did not answer with a list of versions");
      return NULL;
    }

  {
    JsonArray *array = json_node_get_array (root);

    for (guint i = 0; i < json_array_get_length (array); i++)
      {
        NuvashaLauncherLoaderVersion *version =
          version_from_entry (json_array_get_element (array, i));

        if (version != NULL)
          g_ptr_array_add (versions, version);
      }
  }

  return finish_loader_versions (versions, error);
}

GPtrArray *
nuvashalauncher_loaders_versions_from_json (const char *json, gssize length,
                                GError **error)
{
  g_autoptr (JsonParser) parser = NULL;

  g_return_val_if_fail (json != NULL, NULL);
  g_return_val_if_fail (error == NULL || *error == NULL, NULL);

  parser = json_parser_new ();

  if (!json_parser_load_from_data (parser, json, length, error))
    return NULL;

  return versions_from_root (json_parser_get_root (parser), error);
}

GPtrArray *
nuvashalauncher_loaders_versions_for_display (GPtrArray  *published,
                                  gboolean    show_unstable,
                                  const char *wanted,
                                  guint      *selected)
{
  g_autoptr (GPtrArray) shown = g_ptr_array_new_with_free_func (
    (GDestroyNotify) nuvashalauncher_loader_version_free);
  guint position = G_MAXUINT;

  g_return_val_if_fail (published != NULL, NULL);

  for (guint i = 0; i < published->len; i++)
    {
      const NuvashaLauncherLoaderVersion *version = g_ptr_array_index (published, i);
      NuvashaLauncherLoaderVersion *copy = NULL;

      /* The version an instance already runs stays in the list even
         when the user does not ask to see unstable versions. */
      if (wanted != NULL && g_str_equal (version->version, wanted))
        position = shown->len;
      else if (!version->stable && !show_unstable)
        continue;

      copy = g_new0 (NuvashaLauncherLoaderVersion, 1);
      copy->version = g_strdup (version->version);
      copy->stable = version->stable;
      g_ptr_array_add (shown, copy);
    }

  /* Nothing was asked for, or what was asked for is not there: the
     newest stable version is what an install picks. The list is newest
     first, so the first stable one is the newest. A list that holds no
     stable version at all (a loader that has only beta releases for this
     Minecraft version, with unstable versions asked for) falls back to
     its newest, rather than leaving nothing picked. */
  if (position == G_MAXUINT)
    {
      for (guint i = 0; i < shown->len; i++)
        {
          const NuvashaLauncherLoaderVersion *version = g_ptr_array_index (shown, i);

          if (version->stable)
            {
              position = i;
              break;
            }
        }

      if (position == G_MAXUINT && shown->len > 0)
        position = 0;
    }

  if (selected != NULL)
    *selected = position;

  return g_steal_pointer (&shown);
}

/* The versions a loader that has no meta service publishes: everything its
 * maven holds, as {"versions": ["..."]}, of which only the ones named
 * after the Minecraft version that was asked for are versions of it.
 *
 * What is not stable is what the loader published after its own numbers:
 * "26.3.0.51-beta" is a pre-release and "1.20.1-47.2.0" is a release, even
 * though both names carry a dash. */
static GPtrArray *
versions_from_maven (JsonNode     *root,
                     NuvashaLauncherLoader     loader,
                     const char   *game_version,
                     GError      **error)
{
  g_autoptr (GPtrArray) versions = g_ptr_array_new_with_free_func (
    (GDestroyNotify) nuvashalauncher_loader_version_free);
  JsonNode *node = NULL;
  JsonArray *array = NULL;

  if (root != NULL && JSON_NODE_HOLDS_OBJECT (root))
    {
      JsonObject *obj = json_node_get_object (root);
      node = json_object_get_member (obj, "versions");
      if (node == NULL && loader == NUVASHALAUNCHER_LOADER_FORGE)
        node = json_object_get_member (obj, game_version);
    }

  if (node == NULL || !JSON_NODE_HOLDS_ARRAY (node))
    {
      g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR, NUVASHALAUNCHER_LOADERS_ERROR_NO_VERSIONS,
                   loader == NUVASHALAUNCHER_LOADER_FORGE
                     ? "this loader has no version for this Minecraft version"
                     : "the loader did not answer with a list of versions");
      return NULL;
    }

  array = json_node_get_array (node);

  for (guint i = 0; i < json_array_get_length (array); i++)
    {
      JsonNode *element = json_array_get_element (array, i);
      NuvashaLauncherLoaderVersion *version = NULL;

      if (!JSON_NODE_HOLDS_VALUE (element) ||
          json_node_get_value_type (element) != G_TYPE_STRING)
        continue;

      if (!nuvashalauncher_loaders_version_runs_game (loader, json_node_get_string (element),
                                          game_version))
        continue;

      version = g_new0 (NuvashaLauncherLoaderVersion, 1);
      version->version = g_strdup (json_node_get_string (element));
      version->stable = version_is_final (
        loader_version_own_part (loader, version->version, game_version));

      g_ptr_array_add (versions, version);
    }

  return finish_loader_versions (versions, error);
}

GPtrArray *
nuvashalauncher_loaders_maven_versions_from_json (NuvashaLauncherLoader      loader,
                                      const char    *game_version,
                                      const char    *json,
                                      gssize         length,
                                      GError       **error)
{
  g_autoptr (JsonParser) parser = NULL;

  g_return_val_if_fail (json != NULL, NULL);
  g_return_val_if_fail (game_version != NULL, NULL);
  g_return_val_if_fail (error == NULL || *error == NULL, NULL);

  parser = json_parser_new ();

  if (!json_parser_load_from_data (parser, json, length, error))
    return NULL;

  return versions_from_maven (json_parser_get_root (parser), loader,
                              game_version, error);
}

static char *
loader_versions_url (NuvashaLauncherLoader loader, const char *game_version)
{
  if (loader == NUVASHALAUNCHER_LOADER_FORGE)
    return g_strdup (NUVASHALAUNCHER_FORGE_VERSIONS_URL);

  const char *api = loader_maven_api (loader);
  if (api != NULL)
    {
      const char *coordinate = NULL;
      loader_maven (loader, &coordinate);
      if (nuvashalauncher_loader_is_neoforge_1201 (loader, game_version))
        coordinate = "net/neoforged/forge";
      return g_strdup_printf ("%s/api/maven/versions/releases/%s", api, coordinate);
    }

  const char *meta = loader_meta (loader);
  if (meta == NULL)
    return NULL;

  g_autofree char *quoted_game = g_uri_escape_string (game_version, NULL, FALSE);
  return g_strdup_printf ("%s/versions/loader/%s", meta, quoted_game);
}

static GPtrArray *
parse_loader_versions (JsonNode *root, NuvashaLauncherLoader loader,
                       const char *game_version, GError **error)
{
  if (nuvashalauncher_loader_publishes_an_installer (loader))
    return versions_from_maven (root, loader, game_version, error);
  return versions_from_root (root, error);
}

GPtrArray *
nuvashalauncher_loaders_versions_cached (NuvashaLauncherLoader loader,
                                        const char *game_version)
{
  g_autofree char *url = loader_versions_url (loader, game_version);
  if (url == NULL)
    return NULL;

  g_autoptr (JsonParser) parser = nuvashalauncher_download_read_cached_json (url);
  if (parser == NULL)
    return NULL;

  return parse_loader_versions (json_parser_get_root (parser), loader, game_version, NULL);
}

static void
versions_loaded (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                 gpointer user_data)
{
  VersionsRequest *request = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (JsonParser) parser = NULL;
  GPtrArray *versions = NULL;

  parser = nuvashalauncher_download_json_finish (result, &error);

  if (request->loader == NUVASHALAUNCHER_LOADER_QUILT &&
      nuvashalauncher_download_error_is_http_not_found (error))
    {
      g_clear_error (&error);
      error = g_error_new_literal (NUVASHALAUNCHER_LOADERS_ERROR,
                                   NUVASHALAUNCHER_LOADERS_ERROR_NO_VERSIONS,
                                   "Quilt has no versions for this Minecraft version");
    }

  if (error == NULL)
    versions = parse_loader_versions (json_parser_get_root (parser), request->loader,
                                      request->game_version, &error);

  if (error != NULL)
    nuvashalauncher_task_scope_return_error (request->scope, g_steal_pointer (&error));
  else
    nuvashalauncher_task_scope_return_pointer (request->scope, versions,
                                   (GDestroyNotify) g_ptr_array_unref);

  versions_request_free (request);
}

NuvashaLauncherTaskScope *
nuvashalauncher_loaders_versions_async (NuvashaLauncherLoader           loader,
                            const char         *game_version,
                            GAsyncReadyCallback callback,
                            gpointer            user_data)
{
  g_return_val_if_fail (game_version != NULL, NULL);

  g_autoptr (NuvashaLauncherTaskScope) scope =
    nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
  VersionsRequest *request = NULL;
  g_autofree char *url = NULL;

  url = loader_versions_url (loader, game_version);

  request = g_new0 (VersionsRequest, 1);

  request->task = g_object_ref (nuvashalauncher_task_scope_task (scope));
  request->scope = nuvashalauncher_task_scope_ref (scope);
  request->loader = loader;
  request->game_version = g_strdup (game_version);

  nuvashalauncher_task_scope_set_check_cancellable (request->scope, FALSE);

  if (url == NULL)
    {
      nuvashalauncher_task_scope_return_error_deferred (
        request->scope,
        g_error_new (NUVASHALAUNCHER_LOADERS_ERROR, NUVASHALAUNCHER_LOADERS_ERROR_UNSUPPORTED,
                     "nuvashalauncher does not install %s",
                     nuvashalauncher_loader_display_name (loader)));
      versions_request_free (request);
      return g_steal_pointer (&scope);
    }

  nuvashalauncher_task_scope_release_when_done (
    nuvashalauncher_download_json_metadata_cached_async (nuvashalauncher_downloads_get_service (), url, versions_loaded, request),
    nuvashalauncher_task_scope_get_cancellable (scope));

  return g_steal_pointer (&scope);
}

GPtrArray *
nuvashalauncher_loaders_versions_finish (GAsyncResult *result, GError **error)
{
  g_return_val_if_fail (nuvashalauncher_task_result_is_valid (result, "nuvashalauncher-task-scope"), NULL);

  return g_task_propagate_pointer (G_TASK (result), error);
}
