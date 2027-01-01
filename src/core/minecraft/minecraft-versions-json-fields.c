/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Shared JSON field readers for Minecraft metadata. */

#include "minecraft-versions-json-private.h"

#include "util/json.h"
#include <math.h>

static gboolean
nuvashalauncher_mc_missing_field (const char *member, GError **error)
{
  g_set_error (error, NUVASHALAUNCHER_MC_ERROR, NUVASHALAUNCHER_MC_ERROR_MISSING,
               "required field \"%s\" is missing", member);
  return FALSE;
}

static gboolean
nuvashalauncher_mc_wrong_field (const char *member, const char *expected, GError **error)
{
  g_set_error (error, NUVASHALAUNCHER_MC_ERROR, NUVASHALAUNCHER_MC_ERROR_INVALID,
               "field \"%s\" must be %s", member, expected);
  return FALSE;
}

/* *value receives an owned copy, or NULL when the member is absent.
 * @required decides whether "absent" is an error at all. */
gboolean
nuvashalauncher_mc_get_string (JsonObject  *object,
            const char  *member,
            gboolean     required,
            char       **value,
            GError     **error)
{
  JsonNode *node = json_object_get_member (object, member);

  *value = NULL;

  if (node == NULL || JSON_NODE_HOLDS_NULL (node))
    return !required || nuvashalauncher_mc_missing_field (member, error);

  if (!JSON_NODE_HOLDS_VALUE (node) ||
      json_node_get_value_type (node) != G_TYPE_STRING)
    return nuvashalauncher_mc_wrong_field (member, "a string", error);

  *value = g_strdup (json_node_get_string (node));

  if (required && (*value == NULL || (*value)[0] == '\0'))
    {
      g_clear_pointer (value, g_free);
      g_set_error (error, NUVASHALAUNCHER_MC_ERROR, NUVASHALAUNCHER_MC_ERROR_MISSING,
                   "required field \"%s\" is empty", member);
      return FALSE;
    }

  return TRUE;
}

/* The object itself is borrowed from the parser, so the caller only
 * uses it while the document is alive. */
gboolean
nuvashalauncher_mc_get_object (JsonObject   *object,
            const char   *member,
            gboolean      required,
            JsonObject  **value,
            GError      **error)
{
  JsonNode *node = json_object_get_member (object, member);

  *value = NULL;

  if (node == NULL || JSON_NODE_HOLDS_NULL (node))
    return !required || nuvashalauncher_mc_missing_field (member, error);

  if (!JSON_NODE_HOLDS_OBJECT (node))
    return nuvashalauncher_mc_wrong_field (member, "an object", error);

  *value = json_node_get_object (node);
  return TRUE;
}

gboolean
nuvashalauncher_mc_get_array (JsonObject  *object,
           const char  *member,
           gboolean     required,
           JsonArray  **value,
           GError     **error)
{
  JsonNode *node = json_object_get_member (object, member);

  *value = NULL;

  if (node == NULL || JSON_NODE_HOLDS_NULL (node))
    return !required || nuvashalauncher_mc_missing_field (member, error);

  if (!JSON_NODE_HOLDS_ARRAY (node))
    return nuvashalauncher_mc_wrong_field (member, "an array", error);

  *value = json_node_get_array (node);
  return TRUE;
}

gboolean
nuvashalauncher_mc_get_int64 (JsonObject *object,
           const char *member,
           gboolean    required,
           gint64     *value,
           GError    **error)
{
  JsonNode *node = json_object_get_member (object, member);

  *value = 0;

  if (node == NULL || JSON_NODE_HOLDS_NULL (node))
    return !required || nuvashalauncher_mc_missing_field (member, error);

  if (JSON_NODE_HOLDS_VALUE (node))
    {
      GType type = json_node_get_value_type (node);

      if (type == G_TYPE_INT64)
        {
          *value = json_node_get_int (node);
          return TRUE;
        }

      if (type == G_TYPE_DOUBLE)
        {
          gdouble number = json_node_get_double (node);

          if (!isfinite (number) || number < -9223372036854775808.0 ||
              number >= 9223372036854775808.0 || (gdouble) (gint64) number != number)
            return nuvashalauncher_mc_wrong_field (member, "an integer in range", error);

          *value = (gint64) number;
          return TRUE;
        }
    }

  return nuvashalauncher_mc_wrong_field (member, "a number", error);
}

JsonNode *
nuvashalauncher_mc_root_object (const char *json, gssize length, GError **error)
{
  g_autoptr (GError) json_error = NULL;
  g_autoptr (JsonNode) root = nuvashalauncher_json_parse_root (json, length, &json_error);
  if (json_error)
    g_set_error (error, NUVASHALAUNCHER_MC_ERROR, NUVASHALAUNCHER_MC_ERROR_INVALID,
                 "the document is not JSON: %s", json_error->message);
  else if (!nuvashalauncher_json_object_of (root))
    g_set_error_literal (error, NUVASHALAUNCHER_MC_ERROR, NUVASHALAUNCHER_MC_ERROR_INVALID,
                         "the document is not a JSON object");
  else
    return g_steal_pointer (&root);

  return NULL;
}
