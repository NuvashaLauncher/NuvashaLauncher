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

void
nuvashalauncher_patch_info_free (NuvashaLauncherPatchInfo *info)
{
  if (info == NULL)
    return;

  g_free (info->path);
  g_free (info->uid);
  g_free (info->name);
  g_free (info->version);
  g_free (info);
}

static const char *
object_get_opt_string (JsonObject *object, const char *member)
{
  if (object == NULL || !json_object_has_member (object, member))
    return NULL;

  JsonNode *node = json_object_get_member (object, member);
  if (node == NULL || !JSON_NODE_HOLDS_VALUE (node) ||
      json_node_get_value_type (node) != G_TYPE_STRING)
    return NULL;

  const char *value = json_node_get_string (node);
  return (value != NULL && value[0] != '\0') ? value : NULL;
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
  if (maven_rel != NULL && nuvashalauncher_resolve_entry_name_is_safe (maven_rel))
    {
      g_autofree char *by_maven = g_build_filename (libs_dir, maven_rel, NULL);
      if (g_file_test (by_maven, G_FILE_TEST_IS_REGULAR))
        return g_steal_pointer (&by_maven);

      /* Prism also commonly stores local jars flat in libraries/<filename>.jar. */
      g_autofree char *base = g_path_get_basename (maven_rel);
      g_autofree char *flat = g_build_filename (libs_dir, base, NULL);
      if (g_file_test (flat, G_FILE_TEST_IS_REGULAR))
        return g_steal_pointer (&flat);

      return g_steal_pointer (&flat);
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

  const char *name = object_get_opt_string (lib_obj, "name");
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

  const char *mmc_hint = object_get_opt_string (lib_obj, "MMC-hint");
  const char *mmc_filename = object_get_opt_string (lib_obj, "MMC-filename");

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
          const char *base_url = object_get_opt_string (lib_obj, "url");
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

static void
append_string_array_to_json_array (JsonArray *dest, JsonArray *src)
{
  if (src == NULL)
    return;

  guint len = json_array_get_length (src);
  for (guint i = 0; i < len; i++)
    {
      JsonNode *elem = json_array_get_element (src, i);
      if (elem != NULL && JSON_NODE_HOLDS_VALUE (elem) &&
          json_node_get_value_type (elem) == G_TYPE_STRING)
        {
          const char *val = json_node_get_string (elem);
          if (val != NULL && val[0] != '\0')
            json_array_add_string_element (dest, val);
        }
    }
}

NuvashaLauncherVersionDescription *
nuvashalauncher_loader_patch_parse_json (const char *json,
                                         gssize      length,
                                         const char *instance_dir,
                                         GError    **error)
{
  g_return_val_if_fail (json != NULL, NULL);
  g_return_val_if_fail (error == NULL || *error == NULL, NULL);

  g_autoptr (JsonParser) parser = json_parser_new ();
  if (!json_parser_load_from_data (parser, json, length, error))
    return NULL;

  JsonNode *root = json_parser_get_root (parser);
  if (root == NULL || !JSON_NODE_HOLDS_OBJECT (root))
    {
      g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR,
                   NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER,
                   "patch file must be a JSON object");
      return NULL;
    }

  JsonObject *src = json_node_get_object (root);
  g_autoptr (JsonObject) normalized = json_object_new ();

  /* id and type are required by nuvashalauncher_version_description_new_from_node(). */
  const char *id = object_get_opt_string (src, "id");
  if (id == NULL)
    id = object_get_opt_string (src, "uid");
  if (id == NULL)
    id = "custom-patch";
  json_object_set_string_member (normalized, "id", id);

  const char *type = object_get_opt_string (src, "type");
  json_object_set_string_member (normalized, "type", type != NULL ? type : "release");

  const char *main_class = object_get_opt_string (src, "mainClass");
  if (main_class != NULL)
    json_object_set_string_member (normalized, "mainClass", main_class);

  const char *mc_args = object_get_opt_string (src, "minecraftArguments");
  if (mc_args != NULL)
    json_object_set_string_member (normalized, "minecraftArguments", mc_args);

  /* Java version: either standard javaVersion object or Prism compatibleJavaMajors. */
  if (json_object_has_member (src, "javaVersion"))
    {
      json_object_set_member (normalized, "javaVersion",
                              json_node_copy (json_object_get_member (src, "javaVersion")));
    }
  else if (json_object_has_member (src, "compatibleJavaMajors"))
    {
      JsonNode *majors_node = json_object_get_member (src, "compatibleJavaMajors");
      if (majors_node != NULL && JSON_NODE_HOLDS_ARRAY (majors_node))
        {
          JsonArray *majors = json_node_get_array (majors_node);
          if (json_array_get_length (majors) > 0)
            {
              gint64 major = json_array_get_int_element (majors, 0);
              if (major > 0)
                {
                  g_autoptr (JsonObject) jv = json_object_new ();
                  json_object_set_string_member (jv, "component", "custom-java-runtime");
                  json_object_set_int_member (jv, "majorVersion", major);
                  json_object_set_object_member (normalized, "javaVersion",
                                                 g_steal_pointer (&jv));
                }
            }
        }
    }

  /* Arguments: standard arguments object, plus Prism +tweakers and +jvmArgs. */
  gboolean has_args_obj = json_object_has_member (src, "arguments");
  gboolean has_tweakers = json_object_has_member (src, "+tweakers");
  gboolean has_jvm_args = json_object_has_member (src, "+jvmArgs");

  if (has_args_obj || has_tweakers || has_jvm_args)
    {
      g_autoptr (JsonObject) args_obj = json_object_new ();
      g_autoptr (JsonArray) game_arr = json_array_new ();
      g_autoptr (JsonArray) jvm_arr = json_array_new ();

      if (has_args_obj)
        {
          JsonNode *a_node = json_object_get_member (src, "arguments");
          if (a_node != NULL && JSON_NODE_HOLDS_OBJECT (a_node))
            {
              JsonObject *a_obj = json_node_get_object (a_node);
              if (json_object_has_member (a_obj, "game"))
                {
                  JsonNode *gn = json_object_get_member (a_obj, "game");
                  if (JSON_NODE_HOLDS_ARRAY (gn))
                    {
                      JsonArray *ga = json_node_get_array (gn);
                      for (guint i = 0; i < json_array_get_length (ga); i++)
                        json_array_add_element (game_arr,
                                                json_node_copy (json_array_get_element (ga, i)));
                    }
                }
              if (json_object_has_member (a_obj, "jvm"))
                {
                  JsonNode *jn = json_object_get_member (a_obj, "jvm");
                  if (JSON_NODE_HOLDS_ARRAY (jn))
                    {
                      JsonArray *ja = json_node_get_array (jn);
                      for (guint i = 0; i < json_array_get_length (ja); i++)
                        json_array_add_element (jvm_arr,
                                                json_node_copy (json_array_get_element (ja, i)));
                    }
                }
            }
        }

      if (has_tweakers)
        {
          JsonNode *tn = json_object_get_member (src, "+tweakers");
          if (tn != NULL && JSON_NODE_HOLDS_ARRAY (tn))
            {
              JsonArray *ta = json_node_get_array (tn);
              for (guint i = 0; i < json_array_get_length (ta); i++)
                {
                  JsonNode *elem = json_array_get_element (ta, i);
                  if (elem != NULL && JSON_NODE_HOLDS_VALUE (elem) &&
                      json_node_get_value_type (elem) == G_TYPE_STRING)
                    {
                      const char *tweaker = json_node_get_string (elem);
                      if (tweaker != NULL && tweaker[0] != '\0')
                        {
                          json_array_add_string_element (game_arr, "--tweakClass");
                          json_array_add_string_element (game_arr, tweaker);
                        }
                    }
                }
            }
        }

      if (has_jvm_args)
        {
          JsonNode *jn = json_object_get_member (src, "+jvmArgs");
          if (jn != NULL && JSON_NODE_HOLDS_ARRAY (jn))
            append_string_array_to_json_array (jvm_arr, json_node_get_array (jn));
        }

      if (json_array_get_length (game_arr) > 0)
        json_object_set_array_member (args_obj, "game", g_steal_pointer (&game_arr));
      if (json_array_get_length (jvm_arr) > 0)
        json_object_set_array_member (args_obj, "jvm", g_steal_pointer (&jvm_arr));

      json_object_set_object_member (normalized, "arguments", g_steal_pointer (&args_obj));
    }

  /* Libraries: normalize Prism libraries, mavenFiles, and mainJar entries. */
  g_autoptr (GHashTable) local_paths =
    g_hash_table_new_full (g_direct_hash, g_direct_equal, NULL, g_free);
  g_autoptr (JsonArray) libs_out = json_array_new ();

  static const char * const lib_arrays[] = { "libraries", "mavenFiles" };
  for (gsize aidx = 0; aidx < G_N_ELEMENTS (lib_arrays); aidx++)
    {
      if (!json_object_has_member (src, lib_arrays[aidx]))
        continue;
      JsonNode *libs_node = json_object_get_member (src, lib_arrays[aidx]);
      if (libs_node == NULL || !JSON_NODE_HOLDS_ARRAY (libs_node))
        continue;
      JsonArray *libs_src = json_node_get_array (libs_node);
      for (guint i = 0; i < json_array_get_length (libs_src); i++)
        {
          JsonNode *elem = json_array_get_element (libs_src, i);
          if (elem == NULL || !JSON_NODE_HOLDS_OBJECT (elem))
            continue;

          char *local_path = NULL;
          JsonNode *norm_lib =
            normalize_library_node (json_node_get_object (elem), instance_dir, &local_path);
          if (norm_lib != NULL)
            {
              guint out_idx = json_array_get_length (libs_out);
              json_array_add_element (libs_out, norm_lib);
              if (local_path != NULL)
                g_hash_table_insert (local_paths, GUINT_TO_POINTER (out_idx), local_path);
            }
        }
    }

  if (json_object_has_member (src, "mainJar"))
    {
      JsonNode *mj = json_object_get_member (src, "mainJar");
      if (mj != NULL && JSON_NODE_HOLDS_OBJECT (mj))
        {
          char *local_path = NULL;
          JsonNode *norm_lib =
            normalize_library_node (json_node_get_object (mj), instance_dir, &local_path);
          if (norm_lib != NULL)
            {
              guint out_idx = json_array_get_length (libs_out);
              json_array_add_element (libs_out, norm_lib);
              if (local_path != NULL)
                g_hash_table_insert (local_paths, GUINT_TO_POINTER (out_idx), local_path);
            }
        }
    }

  if (json_array_get_length (libs_out) > 0)
    json_object_set_array_member (normalized, "libraries", g_steal_pointer (&libs_out));

  g_autoptr (JsonNode) norm_root = json_node_new (JSON_NODE_OBJECT);
  json_node_take_object (norm_root, g_steal_pointer (&normalized));

  g_autoptr (NuvashaLauncherVersionDescription) desc =
    nuvashalauncher_version_description_new_from_node (norm_root, error);
  if (desc == NULL)
    return NULL;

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
            {
              g_free (lib->artifact->local_path);
              lib->artifact->local_path = g_strdup (local_path);
            }
        }
    }

  return g_steal_pointer (&desc);
}

static NuvashaLauncherPatchInfo *
read_patch_info (const char *path)
{
  g_autofree char *contents = NULL;
  gsize length = 0;

  NuvashaLauncherPatchInfo *info = g_new0 (NuvashaLauncherPatchInfo, 1);
  info->path = g_strdup (path);

  if (g_file_get_contents (path, &contents, &length, NULL))
    {
      g_autoptr (JsonParser) parser = json_parser_new ();
      if (json_parser_load_from_data (parser, contents, (gssize) length, NULL))
        {
          JsonNode *root = json_parser_get_root (parser);
          if (root != NULL && JSON_NODE_HOLDS_OBJECT (root))
            {
              JsonObject *obj = json_node_get_object (root);
              info->uid = g_strdup (object_get_opt_string (obj, "uid"));
              info->name = g_strdup (object_get_opt_string (obj, "name"));
              info->version = g_strdup (object_get_opt_string (obj, "version"));
            }
        }
    }

  if (info->uid == NULL)
    {
      g_autofree char *base = g_path_get_basename (path);
      if (g_str_has_suffix (base, ".json"))
        base[strlen (base) - 5] = '\0';
      info->uid = g_steal_pointer (&base);
    }

  if (info->name == NULL)
    info->name = g_strdup (info->uid);

  return info;
}

static GPtrArray *
read_mmc_pack_order (const char *instance_dir)
{
  g_autofree char *pack_path = g_build_filename (instance_dir, "mmc-pack.json", NULL);
  g_autofree char *contents = NULL;
  gsize length = 0;

  if (!g_file_get_contents (pack_path, &contents, &length, NULL))
    return NULL;

  g_autoptr (JsonParser) parser = json_parser_new ();
  if (!json_parser_load_from_data (parser, contents, (gssize) length, NULL))
    return NULL;

  JsonNode *root = json_parser_get_root (parser);
  if (root == NULL || !JSON_NODE_HOLDS_OBJECT (root))
    return NULL;

  JsonObject *obj = json_node_get_object (root);
  if (!json_object_has_member (obj, "components"))
    return NULL;

  JsonNode *comp_node = json_object_get_member (obj, "components");
  if (comp_node == NULL || !JSON_NODE_HOLDS_ARRAY (comp_node))
    return NULL;

  GPtrArray *order = g_ptr_array_new_with_free_func (g_free);
  JsonArray *comps = json_node_get_array (comp_node);
  for (guint i = 0; i < json_array_get_length (comps); i++)
    {
      JsonNode *elem = json_array_get_element (comps, i);
      if (elem == NULL || !JSON_NODE_HOLDS_OBJECT (elem))
        continue;
      const char *uid = object_get_opt_string (json_node_get_object (elem), "uid");
      if (uid != NULL && !g_str_equal (uid, "net.minecraft"))
        g_ptr_array_add (order, g_strdup (uid));
    }

  return order;
}

static gint
compare_patch_info_by_uid (gconstpointer a, gconstpointer b)
{
  const NuvashaLauncherPatchInfo *pa = *(const NuvashaLauncherPatchInfo *const *) a;
  const NuvashaLauncherPatchInfo *pb = *(const NuvashaLauncherPatchInfo *const *) b;
  return g_ascii_strcasecmp (pa->uid ? pa->uid : "", pb->uid ? pb->uid : "");
}

GPtrArray *
nuvashalauncher_loader_patches_list (const char *instance_dir)
{
  g_autoptr (GPtrArray) result =
    g_ptr_array_new_with_free_func ((GDestroyNotify) nuvashalauncher_patch_info_free);

  if (instance_dir == NULL || instance_dir[0] == '\0')
    return g_steal_pointer (&result);

  g_autofree char *patches_dir =
    g_build_filename (instance_dir, NUVASHALAUNCHER_PATCHES_SUBDIR, NULL);
  g_autoptr (GDir) dir = g_dir_open (patches_dir, 0, NULL);
  if (dir == NULL)
    return g_steal_pointer (&result);

  g_autoptr (GPtrArray) found =
    g_ptr_array_new_with_free_func ((GDestroyNotify) nuvashalauncher_patch_info_free);
  const char *name = NULL;
  while ((name = g_dir_read_name (dir)) != NULL)
    {
      if (name[0] == '.' || !g_str_has_suffix (name, ".json"))
        continue;
      g_autofree char *full = g_build_filename (patches_dir, name, NULL);
      if (g_file_test (full, G_FILE_TEST_IS_REGULAR))
        g_ptr_array_add (found, read_patch_info (full));
    }

  g_ptr_array_sort (found, compare_patch_info_by_uid);

  g_autoptr (GPtrArray) mmc_order = read_mmc_pack_order (instance_dir);
  if (mmc_order != NULL && mmc_order->len > 0)
    {
      for (guint i = 0; i < mmc_order->len; i++)
        {
          const char *uid = g_ptr_array_index (mmc_order, i);
          for (guint j = 0; j < found->len; j++)
            {
              NuvashaLauncherPatchInfo *info = g_ptr_array_index (found, j);
              if (info != NULL && g_strcmp0 (info->uid, uid) == 0)
                {
                  g_ptr_array_add (result, g_steal_pointer (&found->pdata[j]));
                  break;
                }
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

NuvashaLauncherVersionDescription *
nuvashalauncher_loader_patches_apply (NuvashaLauncherVersionDescription *base,
                                      const char                        *instance_dir,
                                      GError                           **error)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_VERSION_DESCRIPTION (base), NULL);
  g_return_val_if_fail (error == NULL || *error == NULL, NULL);

  g_autoptr (GPtrArray) patches = nuvashalauncher_loader_patches_list (instance_dir);
  if (patches->len == 0)
    return g_object_ref (base);

  g_autoptr (NuvashaLauncherVersionDescription) current = g_object_ref (base);

  for (guint i = 0; i < patches->len; i++)
    {
      NuvashaLauncherPatchInfo *info = g_ptr_array_index (patches, i);
      g_autofree char *contents = NULL;
      gsize length = 0;

      if (!g_file_get_contents (info->path, &contents, &length, error))
        return NULL;

      g_autoptr (NuvashaLauncherVersionDescription) patch_desc =
        nuvashalauncher_loader_patch_parse_json (contents, (gssize) length,
                                                 instance_dir, error);
      if (patch_desc == NULL)
        return NULL;

      g_autoptr (NuvashaLauncherVersionDescription) merged =
        nuvashalauncher_version_description_merge (current, patch_desc);
      g_clear_object (&current);
      current = g_steal_pointer (&merged);
    }

  return g_steal_pointer (&current);
}
