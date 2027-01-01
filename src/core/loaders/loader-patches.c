/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Prism/MMC patch parsing and merging for custom mod loaders. */

#include "loader-patches.h"

#include "loaders.h"
#include "minecraft/minecraft-resolve.h"
#include "util/json.h"

#include <json-glib/json-glib.h>
#include <string.h>

#define MAVEN_CENTRAL_URL "https://repo1.maven.org/maven2"

typedef struct {
  NuvashaLauncherPatchInfo info; /* First so list callers can use the metadata directly. */
  NuvashaLauncherVersionDescription *description;
  GError *error;
} Patch;

static void
patch_free (gpointer data)
{
  Patch *patch = data;
  if (!patch)
    return;

  g_clear_object (&patch->description);
  g_clear_error (&patch->error);
  NuvashaLauncherPatchInfo *info = &patch->info;
  g_free (info->path);
  g_free (info->uid);
  g_free (info->name);
  g_free (info->version);
  g_free (patch);
}

static char *
resolve_local_library_path (const char *instance_dir,
                            const char *coordinate,
                            const char *mmc_filename)
{
  if (instance_dir == NULL || instance_dir[0] == '\0')
    return NULL;

  g_autofree char *libs_dir =
    g_build_filename (instance_dir, NUVASHALAUNCHER_LOCAL_LIBRARIES_SUBDIR, NULL);

  if (mmc_filename != NULL && mmc_filename[0] != '\0' &&
      nuvashalauncher_resolve_entry_name_is_safe (mmc_filename))
    {
      return g_build_filename (libs_dir, mmc_filename, NULL);
    }

  g_autofree char *maven_rel = nuvashalauncher_resolve_maven_path (coordinate);
  if (maven_rel != NULL)
    {
      g_autofree char *by_maven = g_build_filename (libs_dir, maven_rel, NULL);
      if (g_file_test (by_maven, G_FILE_TEST_IS_REGULAR))
        return g_steal_pointer (&by_maven);

      /* Prism also commonly stores local jars flat in libraries/<filename>.jar. */
      g_autofree char *base = g_path_get_basename (maven_rel);
      return g_build_filename (libs_dir, base, NULL);
    }

  return NULL;
}

/* Normalizes a single Prism/MMC library object into standard Mojang library
 * JSON shape, collecting local_path overrides in @local_paths (keyed by
 * library index). */
static JsonNode *
normalize_library_node (JsonObject *lib_obj,
                        const char *instance_dir,
                        char      **out_local_path)
{
  *out_local_path = NULL;

  const char *name = nuvashalauncher_json_nonempty_string (lib_obj, "name");
  if (name == NULL)
    return NULL;

  g_autoptr (JsonObject) copy = json_object_new ();
  json_object_set_string_member (copy, "name", name);

  if (json_object_has_member (lib_obj, "rules"))
    json_object_set_member (copy, "rules",
                            json_node_copy (json_object_get_member (lib_obj, "rules")));
  if (json_object_has_member (lib_obj, "natives"))
    json_object_set_member (copy, "natives",
                            json_node_copy (json_object_get_member (lib_obj, "natives")));
  if (json_object_has_member (lib_obj, "extract"))
    json_object_set_member (copy, "extract",
                            json_node_copy (json_object_get_member (lib_obj, "extract")));

  const char *mmc_hint = nuvashalauncher_json_nonempty_string (lib_obj, "MMC-hint");
  const char *mmc_filename = nuvashalauncher_json_nonempty_string (lib_obj, "MMC-filename");

  if (g_strcmp0 (mmc_hint, "local") == 0)
    {
      g_autofree char *local = resolve_local_library_path (instance_dir, name, mmc_filename);
      if (local != NULL)
        {
          g_autoptr (JsonObject) downloads = json_object_new ();
          g_autoptr (JsonObject) artifact = json_object_new ();
          json_object_set_string_member (artifact, "url", "");
          json_object_set_object_member (downloads, "artifact", g_steal_pointer (&artifact));
          json_object_set_object_member (copy, "downloads", g_steal_pointer (&downloads));
          *out_local_path = g_steal_pointer (&local);
        }
    }
  else if (json_object_has_member (lib_obj, "downloads"))
    {
      json_object_set_member (copy, "downloads",
                              json_node_copy (json_object_get_member (lib_obj, "downloads")));
    }
  else
    {
      /* Maven coordinate with optional "url" repository base. */
      g_autofree char *maven_rel = nuvashalauncher_resolve_maven_path (name);
      if (maven_rel != NULL)
        {
          const char *base_url = nuvashalauncher_json_nonempty_string (lib_obj, "url");
          if (base_url == NULL)
            base_url = MAVEN_CENTRAL_URL;

          gboolean has_slash = g_str_has_suffix (base_url, "/");
          g_autofree char *full_url =
            g_strdup_printf ("%s%s%s", base_url, has_slash ? "" : "/", maven_rel);

          g_autoptr (JsonObject) downloads = json_object_new ();
          g_autoptr (JsonObject) artifact = json_object_new ();
          json_object_set_string_member (artifact, "url", full_url);
          json_object_set_string_member (artifact, "path", maven_rel);
          json_object_set_object_member (downloads, "artifact", g_steal_pointer (&artifact));
          json_object_set_object_member (copy, "downloads", g_steal_pointer (&downloads));
        }
    }

  JsonNode *result = json_node_new (JSON_NODE_OBJECT);
  json_node_take_object (result, g_steal_pointer (&copy));
  return result;
}

static JsonArray *
copy_arguments (JsonObject *args, const char *name)
{
  JsonArray *src = nuvashalauncher_json_object_get_array (args, name);
  JsonArray *out = json_array_new ();
  for (guint i = 0; src != NULL && i < json_array_get_length (src); i++)
    json_array_add_element (out, json_node_copy (json_array_get_element (src, i)));
  return out;
}

static void
append_prism_arguments (JsonArray *dest, JsonArray *src, const char *prefix)
{
  for (guint i = 0; src != NULL && i < json_array_get_length (src); i++)
    {
      JsonNode *elem = json_array_get_element (src, i);
      if (elem == NULL || json_node_get_value_type (elem) != G_TYPE_STRING)
        continue;
      const char *value = json_node_get_string (elem);
      if (value == NULL || !*value)
        continue;
      if (prefix != NULL)
        json_array_add_string_element (dest, prefix);
      json_array_add_string_element (dest, value);
    }
}

static void
normalize_arguments (JsonObject *src, JsonObject *normalized)
{
  if (!json_object_has_member (src, "arguments") &&
      !json_object_has_member (src, "+tweakers") &&
      !json_object_has_member (src, "+jvmArgs"))
    return;

  JsonObject *args = nuvashalauncher_json_object_get_object (src, "arguments");
  g_autoptr (JsonArray) game = copy_arguments (args, "game");
  g_autoptr (JsonArray) jvm = copy_arguments (args, "jvm");
  append_prism_arguments (game, nuvashalauncher_json_object_get_array (src, "+tweakers"),
                          "--tweakClass");
  append_prism_arguments (jvm, nuvashalauncher_json_object_get_array (src, "+jvmArgs"), NULL);

  JsonObject *out = json_object_new ();
  if (json_array_get_length (game) > 0)
    json_object_set_array_member (out, "game", g_steal_pointer (&game));
  if (json_array_get_length (jvm) > 0)
    json_object_set_array_member (out, "jvm", g_steal_pointer (&jvm));
  json_object_set_object_member (normalized, "arguments", out);
}

static GArray *
patch_java_choices (JsonObject *src, GError **error)
{
  JsonArray *values = nuvashalauncher_json_object_get_array (src, "compatibleJavaMajors");
  g_autoptr (GArray) choices = g_array_new (FALSE, FALSE, sizeof (int));
  if (!values)
    {
      JsonObject *version = nuvashalauncher_json_object_get_object (src, "javaVersion");
      gint64 major;
      if (nuvashalauncher_json_object_try_get_int (version, "majorVersion", &major) && major > 0 && major <= G_MAXINT)
        {
          int selected = major;
          g_array_append_val (choices, selected);
        }
    }
  for (guint i = 0; values && i < json_array_get_length (values); i++)
    {
      JsonNode *node = json_array_get_element (values, i);
      GType type = json_node_get_value_type (node);
      double number = type == G_TYPE_INT64 || type == G_TYPE_DOUBLE ? json_node_get_double (node) : 0;
      if (!(number >= 1 && number <= G_MAXINT) || (int) number != number)
        {
          g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "Invalid compatibleJavaMajors");
          return NULL;
        }
      int major = (int) number;
      g_array_append_val (choices, major);
    }
  return g_steal_pointer (&choices);
}

static void
normalize_java_version (JsonObject *src, JsonObject *normalized)
{
  JsonNode *version = json_object_get_member (src, "javaVersion");
  if (version != NULL)
    {
      json_object_set_member (normalized, "javaVersion", json_node_copy (version));
      return;
    }

  JsonArray *majors = nuvashalauncher_json_object_get_array (src, "compatibleJavaMajors");
  if (majors == NULL || json_array_get_length (majors) == 0)
    return;
  gint64 major = json_array_get_int_element (majors, 0);
  if (major <= 0)
    return;

  JsonObject *jv = json_object_new ();
  json_object_set_string_member (jv, "component", "custom-java-runtime");
  json_object_set_int_member (jv, "majorVersion", major);
  json_object_set_object_member (normalized, "javaVersion", jv);
}

static NuvashaLauncherVersionDescription *
parse_patch (JsonObject *src, const char *instance_dir, GError **error)
{
  if (!src)
    {
      g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR,
                   NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER,
                   "patch file must be a JSON object");
      return NULL;
    }

  g_autoptr (JsonObject) normalized = json_object_new ();

  /* id and type are required by nuvashalauncher_version_description_new_from_node(). */
  const char *id = nuvashalauncher_json_nonempty_string (src, "id");
  if (id == NULL)
    id = nuvashalauncher_json_nonempty_string (src, "uid");
  if (id == NULL)
    id = "custom-patch";
  json_object_set_string_member (normalized, "id", id);

  const char *type = nuvashalauncher_json_nonempty_string (src, "type");
  json_object_set_string_member (normalized, "type", type != NULL ? type : "release");

  const char *main_class = nuvashalauncher_json_nonempty_string (src, "mainClass");
  if (main_class != NULL)
    json_object_set_string_member (normalized, "mainClass", main_class);

  const char *mc_args = nuvashalauncher_json_nonempty_string (src, "minecraftArguments");
  if (mc_args != NULL)
    json_object_set_string_member (normalized, "minecraftArguments", mc_args);

  g_autoptr (GArray) choices = patch_java_choices (src, error);
  if (choices == NULL)
    return NULL;
  normalize_java_version (src, normalized);
  normalize_arguments (src, normalized);

  /* Libraries: normalize Prism runtime libraries (skip installer-only mavenFiles
   * and mainJar which duplicates the base Minecraft client JAR). */
  g_autoptr (GHashTable) local_paths =
    g_hash_table_new_full (g_direct_hash, g_direct_equal, NULL, g_free);
  g_autoptr (JsonArray) libs_out = json_array_new ();

  JsonArray *libs = nuvashalauncher_json_object_get_array (src, "libraries");
  for (guint i = 0; libs != NULL && i < json_array_get_length (libs); i++)
    {
      JsonObject *lib = nuvashalauncher_json_object_of (json_array_get_element (libs, i));
      if (lib == NULL)
        continue;

      g_autofree char *local_path = NULL;
      JsonNode *entry = normalize_library_node (lib, instance_dir, &local_path);
      if (entry == NULL)
        continue;
      guint out_idx = json_array_get_length (libs_out);
      json_array_add_element (libs_out, entry);
      if (local_path != NULL)
        g_hash_table_insert (local_paths, GUINT_TO_POINTER (out_idx), g_steal_pointer (&local_path));
    }

  if (json_array_get_length (libs_out) > 0)
    json_object_set_array_member (normalized, "libraries", g_steal_pointer (&libs_out));

  g_autoptr (JsonNode) norm_root = json_node_new (JSON_NODE_OBJECT);
  json_node_take_object (norm_root, g_steal_pointer (&normalized));

  g_autoptr (NuvashaLauncherVersionDescription) desc =
    nuvashalauncher_version_description_new_from_node (norm_root, error);
  if (desc == NULL)
    return NULL;

  if (choices->len > 0)
    desc->compatible_java_majors = g_steal_pointer (&choices);

  /* Attach any instance-local library paths to the parsed artifacts. */
  GHashTableIter iter;
  gpointer key = NULL;
  gpointer value = NULL;
  g_hash_table_iter_init (&iter, local_paths);
  while (g_hash_table_iter_next (&iter, &key, &value))
    {
      guint idx = GPOINTER_TO_UINT (key);
      const char *local_path = value;
      if (idx < desc->libraries->len)
        {
          NuvashaLauncherLibrary *lib = g_ptr_array_index (desc->libraries, idx);
          if (lib->artifact != NULL)
            g_set_str (&lib->artifact->local_path, local_path);
        }
    }

  return g_steal_pointer (&desc);
}

static Patch *
read_patch (const char *path, const char *instance_dir, gboolean apply)
{
  g_autoptr (JsonParser) parser = json_parser_new ();
  Patch *patch = g_new0 (Patch, 1);
  NuvashaLauncherPatchInfo *info = &patch->info;
  info->path = g_strdup (path);

  if (json_parser_load_from_file (parser, path, apply ? &patch->error : NULL))
    {
      JsonObject *obj = nuvashalauncher_json_object_of (json_parser_get_root (parser));
      if (apply)
        patch->description = parse_patch (obj, instance_dir, &patch->error);
      info->uid = g_strdup (nuvashalauncher_json_nonempty_string (obj, "uid"));
      info->name = g_strdup (nuvashalauncher_json_nonempty_string (obj, "name"));
      info->version = g_strdup (nuvashalauncher_json_nonempty_string (obj, "version"));
    }

  if (info->uid == NULL)
    {
      g_autofree char *base = g_path_get_basename (path);
      char *suffix = strrchr (base, '.');
      if (suffix != NULL)
        *suffix = '\0';
      info->uid = g_steal_pointer (&base);
    }

  if (info->name == NULL)
    info->name = g_strdup (info->uid);

  return patch;
}

static GPtrArray *
read_mmc_pack_order (const char *instance_dir)
{
  g_autofree char *pack_path = g_build_filename (instance_dir, NUVASHALAUNCHER_MMC_PACK_FILE, NULL);
  g_autoptr (JsonParser) parser = json_parser_new ();
  if (!json_parser_load_from_file (parser, pack_path, NULL))
    return NULL;

  JsonObject *obj = nuvashalauncher_json_object_of (json_parser_get_root (parser));
  JsonArray *comps = nuvashalauncher_json_object_get_array (obj, "components");
  if (comps == NULL)
    return NULL;

  GPtrArray *order = g_ptr_array_new_with_free_func (g_free);
  for (guint i = 0; i < json_array_get_length (comps); i++)
    {
      JsonObject *component = nuvashalauncher_json_object_of (json_array_get_element (comps, i));
      const char *uid = nuvashalauncher_json_nonempty_string (component, "uid");
      if (uid != NULL && !g_str_equal (uid, "net.minecraft"))
        g_ptr_array_add (order, g_strdup (uid));
    }

  return order;
}

static gint
compare_patch_info_by_uid (gconstpointer a, gconstpointer b)
{
  const Patch *pa = a;
  const Patch *pb = b;
  return g_ascii_strcasecmp (pa->info.uid, pb->info.uid);
}

static GPtrArray *
collect_patches (const char *instance_dir, gboolean apply)
{
  g_autoptr (GPtrArray) found = g_ptr_array_new_with_free_func (patch_free);
  if (instance_dir == NULL || instance_dir[0] == '\0')
    return g_steal_pointer (&found);

  g_autofree char *patches_dir =
    g_build_filename (instance_dir, NUVASHALAUNCHER_PATCHES_SUBDIR, NULL);
  g_autoptr (GDir) dir = g_dir_open (patches_dir, 0, NULL);
  if (dir == NULL)
    return g_steal_pointer (&found);

  const char *name = NULL;
  while ((name = g_dir_read_name (dir)) != NULL)
    {
      const char *suffix = strrchr (name, '.');
      if (name[0] == '.' || suffix == NULL || g_ascii_strcasecmp (suffix, ".json") != 0)
        continue;
      g_autofree char *full = g_build_filename (patches_dir, name, NULL);
      if (g_file_test (full, G_FILE_TEST_IS_REGULAR))
        g_ptr_array_add (found, read_patch (full, instance_dir, apply));
    }

  g_ptr_array_sort_values (found, compare_patch_info_by_uid);

  g_autoptr (GPtrArray) mmc_order = read_mmc_pack_order (instance_dir);
  if (!mmc_order || !mmc_order->len)
    return g_steal_pointer (&found);

  g_autoptr (GPtrArray) result = g_ptr_array_new_with_free_func (patch_free);
  for (guint i = 0; i < mmc_order->len; i++)
    {
      const char *uid = g_ptr_array_index (mmc_order, i);
      for (guint j = 0; j < found->len; j++)
        {
          Patch *patch = g_ptr_array_index (found, j);
          if (patch && g_str_equal (patch->info.uid, uid))
            {
              g_ptr_array_add (result, g_steal_pointer (&found->pdata[j]));
              break;
            }
        }
    }

  for (guint j = 0; j < found->len; j++)
    {
      if (found->pdata[j] != NULL)
        g_ptr_array_add (result, g_steal_pointer (&found->pdata[j]));
    }

  return g_steal_pointer (&result);
}

GPtrArray *
nuvashalauncher_loader_patches_list (const char *instance_dir)
{
  return collect_patches (instance_dir, FALSE);
}

static gboolean
intersect_java_choices (GArray *choices, GArray *next)
{
  for (guint i = choices->len; i > 0; i--)
    {
      int major = g_array_index (choices, int, i - 1);
      gboolean found = FALSE;
      for (guint j = 0; j < next->len; j++)
        if (major == g_array_index (next, int, j))
          found = TRUE;
      if (!found)
        g_array_remove_index (choices, i - 1);
    }
  return choices->len > 0;
}

NuvashaLauncherVersionDescription *
nuvashalauncher_loader_patches_apply (NuvashaLauncherVersionDescription *base,
                                      const char                        *instance_dir,
                                      GError                           **error)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_VERSION_DESCRIPTION (base), NULL);
  g_return_val_if_fail (error == NULL || *error == NULL, NULL);

  g_autoptr (GPtrArray) patches = collect_patches (instance_dir, TRUE);
  g_autoptr (NuvashaLauncherVersionDescription) current = g_object_ref (base);
  g_autoptr (GArray) choices = NULL;
  g_autoptr (GString) names = g_string_new (NULL);

  for (guint i = 0; i < patches->len; i++)
    {
      /* Report the first failure in pack order, even if directory order differs. */
      Patch *patch = g_ptr_array_index (patches, i);
      if (patch->error)
        {
          g_propagate_error (error, g_steal_pointer (&patch->error));
          return NULL;
        }

      GArray *next = patch->description->compatible_java_majors;
      if (next != NULL)
        {
          if (names->len > 0)
            g_string_append (names, ", ");
          g_string_append (names, patch->info.name ? patch->info.name : patch->info.uid);
          if (choices == NULL)
            choices = g_array_copy (next);
          else if (!intersect_java_choices (choices, next))
            {
              g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                           "No Java version is compatible with these add-ons: %s", names->str);
              return NULL;
            }
        }
      g_autoptr (NuvashaLauncherVersionDescription) merged =
        nuvashalauncher_version_description_merge (current, patch->description);
      g_clear_object (&current);
      current = g_steal_pointer (&merged);
    }

  if (choices != NULL)
    {
      if (!current->java_version)
        {
          g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "Missing Java version in add-on");
          return NULL;
        }
      g_clear_pointer (&current->compatible_java_majors, g_array_unref);
      current->compatible_java_majors = g_steal_pointer (&choices);
      current->java_version->major_version = g_array_index (current->compatible_java_majors, int, 0);
    }
  return g_steal_pointer (&current);
}
