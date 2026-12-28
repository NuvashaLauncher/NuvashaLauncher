/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "json.h"

#include <math.h>

GQuark
nuvashalauncher_json_error_quark (void)
{
  return g_quark_from_static_string ("nuvashalauncher-json-error");
}

JsonNode *
nuvashalauncher_json_parse_root (const char *json, gssize length, GError **error)
{
  g_autoptr (JsonParser) parser = json_parser_new ();
  if (!json_parser_load_from_data (parser, json != NULL ? json : "",
                                   json != NULL ? length : 0, error))
    return NULL;
  return json_parser_steal_root (parser);
}

JsonObject *
nuvashalauncher_json_object_of (JsonNode *node)
{
  if (node == NULL || !JSON_NODE_HOLDS_OBJECT (node))
    return NULL;

  return json_node_get_object (node);
}

const char *
nuvashalauncher_json_string_of (JsonNode *node)
{
  if (node == NULL || !JSON_NODE_HOLDS_VALUE (node) ||
      json_node_get_value_type (node) != G_TYPE_STRING)
    return NULL;

  return json_node_get_string (node);
}

const char *
nuvashalauncher_json_object_get_string (JsonObject *object, const char *name)
{
  JsonNode *member = object != NULL ? json_object_get_member (object, name)
                                    : NULL;

  return nuvashalauncher_json_string_of (member);
}

const char *
nuvashalauncher_json_nonempty_string (JsonObject *object, const char *name)
{
  const char *value = nuvashalauncher_json_object_get_string (object, name);
  return value != NULL && *value != '\0' ? value : NULL;
}

char *
nuvashalauncher_json_object_dup_string (JsonObject *object, const char *name)
{
  const char *str = nuvashalauncher_json_object_get_string (object, name);

  return str != NULL ? g_strdup (str) : NULL;
}

gboolean
nuvashalauncher_json_object_get_boolean (JsonObject *object,
                                         const char *name,
                                         gboolean    fallback)
{
  JsonNode *member = object != NULL ? json_object_get_member (object, name)
                                    : NULL;

  if (member == NULL || !JSON_NODE_HOLDS_VALUE (member) ||
      json_node_get_value_type (member) != G_TYPE_BOOLEAN)
    return fallback;

  return json_node_get_boolean (member);
}

/* Index integers must be stored as JSON integers, never rounded from doubles. */
gint64
nuvashalauncher_json_int64_or_zero (JsonObject *object, const char *key)
{
  JsonNode *node = object != NULL ? json_object_get_member (object, key) : NULL;
  if (node == NULL || !JSON_NODE_HOLDS_VALUE (node) || json_node_get_value_type (node) != G_TYPE_INT64)
    return 0;
  return json_node_get_int (node);
}

gboolean
nuvashalauncher_json_object_try_get_int (JsonObject *object,
                                         const char *name,
                                         gint64     *value)
{
  JsonNode *member = object != NULL ? json_object_get_member (object, name)
                                    : NULL;
  GType type;

  if (member == NULL || !JSON_NODE_HOLDS_VALUE (member))
    return FALSE;

  type = json_node_get_value_type (member);
  if (type == G_TYPE_INT64)
    {
      if (value != NULL)
        *value = json_node_get_int (member);
      return TRUE;
    }

  if (type == G_TYPE_DOUBLE)
    {
      gdouble number = json_node_get_double (member);

      if (!isfinite (number) || number < -9223372036854775808.0 ||
          number >= 9223372036854775808.0)
        return FALSE;

      if (value != NULL)
        *value = (gint64) number;
      return TRUE;
    }

  return FALSE;
}

gint64
nuvashalauncher_json_object_get_int (JsonObject *object,
                                     const char *name,
                                     gint64      fallback)
{
  gint64 value = fallback;

  return nuvashalauncher_json_object_try_get_int (object, name, &value)
           ? value : fallback;
}

JsonObject *
nuvashalauncher_json_object_get_object (JsonObject *object, const char *name)
{
  JsonNode *member = object != NULL ? json_object_get_member (object, name)
                                    : NULL;

  if (member == NULL || !JSON_NODE_HOLDS_OBJECT (member))
    return NULL;

  return json_node_get_object (member);
}

JsonArray *
nuvashalauncher_json_object_get_array (JsonObject *object, const char *name)
{
  JsonNode *member = object != NULL ? json_object_get_member (object, name)
                                    : NULL;

  if (member == NULL || !JSON_NODE_HOLDS_ARRAY (member))
    return NULL;

  return json_node_get_array (member);
}

char *
nuvashalauncher_json_string (JsonNode *node, const char *name)
{
  return nuvashalauncher_json_object_dup_string (
    nuvashalauncher_json_object_of (node), name);
}

gboolean
nuvashalauncher_json_boolean (JsonNode *node, const char *name, gboolean fallback)
{
  return nuvashalauncher_json_object_get_boolean (
    nuvashalauncher_json_object_of (node), name, fallback);
}

gint64
nuvashalauncher_json_int (JsonNode *node, const char *name, gint64 fallback)
{
  return nuvashalauncher_json_object_get_int (
    nuvashalauncher_json_object_of (node), name, fallback);
}

GPtrArray *
nuvashalauncher_json_string_array (JsonNode *node, const char *name)
{
  GPtrArray *strings = g_ptr_array_new_with_free_func (g_free);
  JsonObject *object = nuvashalauncher_json_object_of (node);
  JsonNode *member = object != NULL ? json_object_get_member (object, name)
                                    : NULL;

  if (member == NULL || !JSON_NODE_HOLDS_ARRAY (member))
    return strings;

  JsonArray *array = json_node_get_array (member);
  for (guint i = 0; i < json_array_get_length (array); i++)
    {
      JsonNode *item = json_array_get_element (array, i);

      if (JSON_NODE_HOLDS_VALUE (item) &&
          json_node_get_value_type (item) == G_TYPE_STRING)
        g_ptr_array_add (strings, json_node_dup_string (item));
    }

  return strings;
}

gboolean
nuvashalauncher_json_require_string (JsonNode *node, const char *name,
                         char **value, GError **error)
{
  JsonObject *object = nuvashalauncher_json_object_of (node);
  JsonNode *member = object != NULL ? json_object_get_member (object, name)
                                    : NULL;

  g_return_val_if_fail (value != NULL, FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  if (member == NULL)
    {
      g_set_error (error, NUVASHALAUNCHER_JSON_ERROR, NUVASHALAUNCHER_JSON_ERROR_MISSING,
                   "required JSON field \"%s\" is missing", name);
      return FALSE;
    }

  if (!JSON_NODE_HOLDS_VALUE (member) ||
      json_node_get_value_type (member) != G_TYPE_STRING ||
      json_node_get_string (member) == NULL ||
      *json_node_get_string (member) == '\0')
    {
      g_set_error (error, NUVASHALAUNCHER_JSON_ERROR, NUVASHALAUNCHER_JSON_ERROR_TYPE,
                   "JSON field \"%s\" is not a non-empty string", name);
      return FALSE;
    }

  *value = json_node_dup_string (member);
  return TRUE;
}
