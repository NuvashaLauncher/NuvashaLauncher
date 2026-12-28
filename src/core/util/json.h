/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_JSON_H
#define NUVASHALAUNCHER_JSON_H

#include <json-glib/json-glib.h>

G_BEGIN_DECLS

#define NUVASHALAUNCHER_JSON_ERROR (nuvashalauncher_json_error_quark ())
typedef enum {
  NUVASHALAUNCHER_JSON_ERROR_TYPE,
  NUVASHALAUNCHER_JSON_ERROR_MISSING
} NuvashaLauncherJsonError;

GQuark nuvashalauncher_json_error_quark (void);

/* Returns an owned root, or NULL for an empty document or parse error. */
JsonNode *nuvashalauncher_json_parse_root (const char *json, gssize length, GError **error);

/* Small, non-throwing readers for the JSON shapes returned by APIs. A
 * missing field and a field with the wrong type both use the fallback. */
JsonObject *nuvashalauncher_json_object_of (JsonNode *node);
const char *nuvashalauncher_json_string_of (JsonNode *node);
const char *nuvashalauncher_json_object_get_string (JsonObject *object,
                                                    const char *name);
const char *nuvashalauncher_json_nonempty_string (JsonObject *object, const char *name);
char       *nuvashalauncher_json_object_dup_string (JsonObject *object,
                                                    const char *name);
gboolean    nuvashalauncher_json_object_get_boolean (JsonObject *object,
                                                     const char *name,
                                                     gboolean    fallback);
gint64 nuvashalauncher_json_int64_or_zero (JsonObject *object, const char *key);
gboolean    nuvashalauncher_json_object_try_get_int (JsonObject *object,
                                                     const char *name,
                                                     gint64     *value);
gint64      nuvashalauncher_json_object_get_int (JsonObject *object,
                                                 const char *name,
                                                 gint64      fallback);
JsonObject *nuvashalauncher_json_object_get_object (JsonObject *object,
                                                    const char *name);
JsonArray  *nuvashalauncher_json_object_get_array (JsonObject *object,
                                                   const char *name);
char *nuvashalauncher_json_string (JsonNode *node, const char *name);
gboolean nuvashalauncher_json_boolean (JsonNode *node, const char *name,
                           gboolean fallback);
gint64 nuvashalauncher_json_int (JsonNode *node, const char *name, gint64 fallback);
GPtrArray *nuvashalauncher_json_string_array (JsonNode *node, const char *name);

/* Required-field readers for API documents. These distinguish malformed
 * responses from absent optional data. */
gboolean nuvashalauncher_json_require_string (JsonNode *node, const char *name,
                                  char **value, GError **error);

G_END_DECLS

#endif /* NUVASHALAUNCHER_JSON_H */
