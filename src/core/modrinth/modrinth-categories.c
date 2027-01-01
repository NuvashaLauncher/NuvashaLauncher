/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Modrinth category parsing and labels. */

#include "modrinth.h"
#include "util/json.h"

#include <string.h>

/* ---------------------------------------------------------- *
 * The categories a search can be narrowed by
 * ---------------------------------------------------------- */

static void
nuvashalauncher_modrinth_category_free (NuvashaLauncherModrinthCategory *category)
{
  if (category == NULL)
    return;

  g_free (category->name);
  g_free (category->header);
  g_free (category);
}

/* Facets are provider data. Only format the slugs for display. */
char *
nuvashalauncher_modrinth_category_label (const char *name)
{
  if (!name || !*name)
    return g_strdup ("");

  if (g_str_equal (name, "gui"))
    return g_strdup ("GUI");
  /* Resolution identifiers and technical acronyms are language-neutral. */
  if (g_ascii_isdigit (*name))
    return g_strdup (name);
  if (g_str_equal (name, "pbr"))
    return g_strdup ("PBR");

  g_autofree char *spaced = g_strdelimit (g_strdup (name), "-_", ' ');

  /* Title-case each word: the first letter after a space goes upper
     case, the rest keep their shape, so "512x+" stays "512x+". */
  {
    gboolean word_start = TRUE;

    for (char *p = spaced; *p != '\0'; p++)
      {
        if (*p == ' ')
          {
            word_start = TRUE;
            continue;
          }

        if (word_start && g_ascii_isalpha (*p))
          *p = g_ascii_toupper (*p);

        word_start = FALSE;
      }
  }

  return g_steal_pointer (&spaced);
}

char *
nuvashalauncher_modrinth_project_type_for_content (NuvashaLauncherContentType type)
{
  if (type == NUVASHALAUNCHER_CONTENT_DATAPACK)
    return g_strdup ("mod");
  return g_strdup (nuvashalauncher_content_type_to_string (type));
}

static int
compare_by_name (gconstpointer a, gconstpointer b)
{
  const NuvashaLauncherModrinthCategory *left = *(NuvashaLauncherModrinthCategory *const *) a;
  const NuvashaLauncherModrinthCategory *right = *(NuvashaLauncherModrinthCategory *const *) b;

  return g_strcmp0 (left->name, right->name);
}

GPtrArray *
nuvashalauncher_modrinth_categories_from_node (JsonNode *root,
                                               const char *project_type,
                                               GError **error)
{
  GPtrArray *categories = NULL;
  JsonArray *array = NULL;

  if (root == NULL || !JSON_NODE_HOLDS_ARRAY (root))
    {
      g_set_error_literal (error, NUVASHALAUNCHER_MODRINTH_ERROR,
                           NUVASHALAUNCHER_MODRINTH_ERROR_PARSE,
                           "the categories answer is not a list");
      return NULL;
    }

  categories =
    g_ptr_array_new_with_free_func ((GDestroyNotify) nuvashalauncher_modrinth_category_free);
  array = json_node_get_array (root);

  for (guint i = 0; i < json_array_get_length (array); i++)
    {
      g_autofree char *item_type = NULL;
      g_autofree char *name = NULL;
      g_autofree char *header = NULL;
      NuvashaLauncherModrinthCategory *category = NULL;
      JsonNode *item = json_array_get_element (array, i);

      if (nuvashalauncher_json_object_of (item) == NULL)
        continue;

      /* Use categories only for project types that publish them. */
      item_type = nuvashalauncher_json_string (item, "project_type");
      name = nuvashalauncher_json_string (item, "name");

      if (name == NULL || g_strcmp0 (item_type, project_type) != 0)
        continue;

      header = nuvashalauncher_json_string (item, "header");

      category = g_new0 (NuvashaLauncherModrinthCategory, 1);
      category->name = g_steal_pointer (&name);
      category->header = g_steal_pointer (&header);
      g_ptr_array_add (categories, category);
    }

  g_ptr_array_sort (categories, compare_by_name);

  return categories;
}

GPtrArray *
nuvashalauncher_modrinth_categories_from_json (const char *json, gssize length,
                                   const char *project_type, GError **error)
{
  g_autoptr (JsonNode) root = nuvashalauncher_json_parse_root (json, length, error);
  if (error && *error)
    return NULL;
  return nuvashalauncher_modrinth_categories_from_node (
      root, project_type, error);
}
