/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Local metadata extraction for Forge/NeoForge (mods.toml, mcmod.info) and LiteLoader mods. */

#include "content-files.h"
#include "content-files-private.h"
#include "util/json.h"

#include <json-glib/json-glib.h>
#include <string.h>

#define json_string_member(obj, name) nuvashalauncher_json_object_dup_string ((obj), (name))

char *
nuvashalauncher_content_toml_string (const char *contents, const char *key)
{
  const char *p = contents;
  gsize key_length = strlen (key);

  while (*p != '\0')
    {
      /* Advance to the start of the current line's content, skipping leading whitespace. */
      while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
        p++;
      if (*p == '\0')
        break;
      /* Skip full-line comments. */
      if (*p == '#')
        {
          const char *nl = strchr (p, '\n');
          if (nl == NULL)
            break;
          p = nl + 1;
          continue;
        }

      if (strncmp (p, key, key_length) == 0 &&
          !g_ascii_isalnum (p[key_length]) && p[key_length] != '_')
        {
          const char *start = p + key_length;
          while (*start == ' ' || *start == '\t')
            start++;
          if (*start == '=')
            {
              start++;
              while (*start == ' ' || *start == '\t')
                start++;
              if ((start[0] == '\'' && start[1] == '\'' && start[2] == '\'') ||
                  (start[0] == '"' && start[1] == '"' && start[2] == '"'))
                {
                  char q = start[0];
                  char delim[4] = { q, q, q, '\0' };
                  start += 3;
                  if (*start == '\r')
                    start++;
                  if (*start == '\n')
                    start++;
                  const char *end = strstr (start, delim);
                  return end != NULL ? g_strndup (start, (gsize) (end - start)) : NULL;
                }
              if (*start == '"' || *start == '\'')
                {
                  char quote = *start++;
                  const char *end = start;
                  while (*end != '\0' && *end != '\n')
                    {
                      if (quote == '"' && *end == '\\' && end[1] != '\0')
                        {
                          end += 2;
                          continue;
                        }
                      if (*end == quote)
                        return g_strndup (start, (gsize) (end - start));
                      end++;
                    }
                  return NULL;
                }
            }
        }

      /* Skip to the next line. */
      const char *nl = strchr (p, '\n');
      if (nl == NULL)
        break;
      p = nl + 1;
    }
  return NULL;
}


/* Escape raw control characters inside JSON strings so lenient 1.12.2
 * mcmod.info files (written for Forge's Gson) parse with json-glib. */
static char *
sanitize_lenient_mcmod_json (const guint8 *data, gsize length)
{
  GString *out = g_string_sized_new (length + 16);
  gboolean in_string = FALSE;
  gboolean escaped = FALSE;

  for (gsize i = 0; i < length; i++)
    {
      guchar c = data[i];

      if (in_string)
        {
          if (escaped)
            {
              g_string_append_c (out, (char) c);
              escaped = FALSE;
            }
          else if (c == '\\')
            {
              g_string_append_c (out, '\\');
              escaped = TRUE;
            }
          else if (c == '"')
            {
              g_string_append_c (out, '"');
              in_string = FALSE;
            }
          else if (c == '\n')
            g_string_append (out, "\\n");
          else if (c == '\r')
            g_string_append (out, "\\r");
          else if (c == '\t')
            g_string_append (out, "\\t");
          else if (c < 0x20)
            g_string_append_printf (out, "\\u%04x", (unsigned) c);
          else
            g_string_append_c (out, (char) c);
        }
      else
        {
          if (c == '"')
            in_string = TRUE;
          g_string_append_c (out, (char) c);
        }
    }

  return g_string_free (out, FALSE);
}

static void
parse_mcmod_dep_list (JsonObject *object, const char *member,
                      const char *self_id, GPtrArray *required_deps)
{
  if (object == NULL || required_deps == NULL)
    return;
  JsonNode *node = json_object_get_member (object, member);
  if (node == NULL || !JSON_NODE_HOLDS_ARRAY (node))
    return;
  JsonArray *arr = json_node_get_array (node);
  for (guint i = 0; i < json_array_get_length (arr); i++)
    {
      JsonNode *elem = json_array_get_element (arr, i);
      if (elem == NULL || !JSON_NODE_HOLDS_VALUE (elem) ||
          json_node_get_value_type (elem) != G_TYPE_STRING)
        continue;
      const char *raw = json_node_get_string (elem);
      if (raw == NULL || *raw == '\0')
        continue;

      /* Handle Forge ordering prefixes: strip required-*: always;
       * for optional lists also accept after:/before:, otherwise skip them. */
      const char *colon = strchr (raw, ':');
      if (colon != NULL)
        {
          if (g_str_has_prefix (raw, "required-after:") ||
              g_str_has_prefix (raw, "required-before:"))
            raw = colon + 1;
          else if (!g_str_equal (member, "requiredMods") &&
                   (g_str_has_prefix (raw, "after:") ||
                    g_str_has_prefix (raw, "before:")))
            raw = colon + 1;
          else
            continue;
        }

      const char *at = strchr (raw, '@');
      g_autofree char *dep_id = at != NULL ? g_strndup (raw, (gsize) (at - raw)) : g_strdup (raw);
      g_strstrip (dep_id);
      const char *range = (at != NULL && at[1] != '\0') ? at + 1 : NULL;

      if (dep_id[0] == '\0' || nuvashalauncher_content_is_builtin_mod_dependency (dep_id) ||
          (self_id != NULL && g_ascii_strcasecmp (dep_id, self_id) == 0))
        continue;

      gboolean dup = FALSE;
      for (guint j = 0; j < required_deps->len; j++)
        {
          const char *existing = g_ptr_array_index (required_deps, j);
          const char *tab = strchr (existing, '\t');
          gsize elen = tab != NULL ? (gsize) (tab - existing) : strlen (existing);
          if (strlen (dep_id) == elen && g_ascii_strncasecmp (existing, dep_id, elen) == 0)
            {
              dup = TRUE;
              break;
            }
        }
      if (!dup)
        nuvashalauncher_content_add_dependency_with_range (required_deps, dep_id, range);
    }
}

void
nuvashalauncher_content_apply_mcmod (NuvashaLauncherContentFile *file, const guint8 *data, gsize length,
                   char **icon_member)
{
  g_autoptr (JsonParser) parser = json_parser_new ();
  g_autoptr (GError) error = NULL;
  JsonNode *root = NULL;
  JsonArray *mod_array = NULL;
  JsonObject *object = NULL;

  if (!json_parser_load_from_data (parser, (const char *) data, length, &error))
    {
      g_autofree char *sanitized = sanitize_lenient_mcmod_json (data, length);
      g_clear_error (&error);
      if (!json_parser_load_from_data (parser, sanitized, -1, &error))
        return;
    }
  root = json_parser_get_root (parser);
  if (root == NULL)
    return;
  if (JSON_NODE_HOLDS_ARRAY (root) &&
      json_array_get_length (json_node_get_array (root)) > 0)
    {
      mod_array = json_node_get_array (root);
      JsonNode *first = json_array_get_element (mod_array, 0);
      if (first != NULL && JSON_NODE_HOLDS_OBJECT (first))
        object = json_node_get_object (first);
    }
  else if (JSON_NODE_HOLDS_OBJECT (root))
    {
      JsonObject *root_object = json_node_get_object (root);
      JsonNode *mods = json_object_get_member (root_object, "modList");
      if (mods != NULL && JSON_NODE_HOLDS_ARRAY (mods) &&
          json_array_get_length (json_node_get_array (mods)) > 0)
        {
          mod_array = json_node_get_array (mods);
          JsonNode *first = json_array_get_element (mod_array, 0);
          if (first != NULL && JSON_NODE_HOLDS_OBJECT (first))
            object = json_node_get_object (first);
        }
      else
        object = root_object;
    }
  if (object == NULL)
    return;
  g_free (file->project_name);
  g_free (file->local_id);
  g_free (file->description);
  g_free (file->version_name);
  g_free (*icon_member);
  file->project_name = json_string_member (object, "name");
  file->local_id = json_string_member (object, "modid");
  file->description = json_string_member (object, "description");
  file->version_name = json_string_member (object, "version");
  g_free (file->authors);
  file->authors = nuvashalauncher_content_json_authors_string (object, "authorList");
  if (file->authors == NULL)
    file->authors = nuvashalauncher_content_json_authors_string (object, "authors");
  g_free (file->homepage);
  file->homepage = json_string_member (object, "url");
  *icon_member = json_string_member (object, "logoFile");

  /* In Forge mcmod.info, "requiredMods" are hard dependencies while
   * "dependencies" are optional load-order integrations. */
  parse_mcmod_dep_list (object, "requiredMods", file->local_id, file->required_dependencies);
  parse_mcmod_dep_list (object, "dependencies", file->local_id, file->optional_dependencies);

  if (mod_array != NULL)
    {
      for (guint i = 1; i < json_array_get_length (mod_array); i++)
        {
          JsonNode *elem = json_array_get_element (mod_array, i);
          if (elem == NULL || !JSON_NODE_HOLDS_OBJECT (elem))
            continue;
          JsonObject *extra = json_node_get_object (elem);
          g_autofree char *extra_id = json_string_member (extra, "modid");
          if (extra_id != NULL && *extra_id != '\0' && file->provided_ids != NULL)
            g_ptr_array_add (file->provided_ids, g_strdup (extra_id));
          parse_mcmod_dep_list (extra, "requiredMods", extra_id, file->required_dependencies);
          parse_mcmod_dep_list (extra, "dependencies", extra_id, file->optional_dependencies);
        }
    }

  file->local_metadata = TRUE;
}

void
nuvashalauncher_content_apply_litemod (NuvashaLauncherContentFile *file, const guint8 *data, gsize length)
{
  g_autoptr (JsonParser) parser = json_parser_new ();
  if (!json_parser_load_from_data (parser, (const char *) data, length, NULL))
    return;
  JsonNode *root = json_parser_get_root (parser);
  if (root == NULL || !JSON_NODE_HOLDS_OBJECT (root))
    return;
  JsonObject *object = json_node_get_object (root);
  g_free (file->project_name);
  g_free (file->local_id);
  g_free (file->description);
  g_free (file->version_name);
  g_free (file->authors);
  g_free (file->homepage);
  file->project_name = json_string_member (object, "name");
  file->local_id = json_string_member (object, "name");
  file->description = json_string_member (object, "description");
  file->version_name = json_string_member (object, "version");
  file->authors = json_string_member (object, "author");
  file->homepage = json_string_member (object, "url");
  file->local_metadata = file->project_name != NULL;
}

static char *
manifest_implementation_version_from_bytes (const guint8 *data, gsize len)
{
  g_autofree char *text = NULL;
  g_auto (GStrv) lines = NULL;

  if (data == NULL || len == 0)
    return NULL;

  text = g_strndup ((const char *) data, len);
  lines = g_strsplit (text, "\n", -1);
  for (guint i = 0; lines != NULL && lines[i] != NULL; i++)
    {
      if (g_ascii_strncasecmp (lines[i], "Implementation-Version:", 23) == 0)
        {
          char *val = g_strdup (g_strstrip (lines[i] + 23));
          if (*val != '\0')
            return val;
          g_free (val);
        }
    }
  return NULL;
}

static char *
manifest_implementation_version (const char *jar_path)
{
  static const char * const manifest_member[] = { "META-INF/MANIFEST.MF" };
  GByteArray *results[1] = { NULL };
  g_autoptr (GByteArray) data = NULL;

  nuvashalauncher_content_read_archive_members (jar_path, manifest_member, 1, TRUE, results);
  data = results[0];
  if (data == NULL || data->len == 0)
    return NULL;

  return manifest_implementation_version_from_bytes (data->data, data->len);
}

static void
local_dependencies_from_toml (const char *contents, const char *self_id,
                              GPtrArray *required, GPtrArray *incompatible)
{
  if (contents == NULL)
    return;

  g_autoptr (GRegex) header_re = g_regex_new (
    "(?m)^\\h*\\[\\[dependencies\\.[^\\]]+\\]\\]", 0, 0, NULL);
  g_autoptr (GRegex) next_section_re = g_regex_new (
    "(?m)^\\h*\\[", 0, 0, NULL);
  g_autoptr (GRegex) mandatory_re = g_regex_new (
    "(?m)^\\h*mandatory\\h*=\\h*true\\b", 0, 0, NULL);
  g_autoptr (GMatchInfo) match = NULL;

  g_regex_match (header_re, contents, 0, &match);
  while (g_match_info_matches (match))
    {
      int start = 0, end = 0;
      g_match_info_fetch_pos (match, 0, &start, &end);
      const char *body = contents + end;
      g_autoptr (GMatchInfo) next_match = NULL;
      gsize body_len = strlen (body);
      if (g_regex_match (next_section_re, body, 0, &next_match))
        {
          int next_start = 0;
          g_match_info_fetch_pos (next_match, 0, &next_start, NULL);
          body_len = (gsize) next_start;
        }
      g_autofree char *block = g_strndup (body, body_len);
      g_autofree char *dep_id = nuvashalauncher_content_toml_string (block, "modId");
      if (dep_id != NULL && !nuvashalauncher_content_is_builtin_mod_dependency (dep_id) &&
          g_strcmp0 (dep_id, self_id) != 0)
        {
          g_autofree char *type = nuvashalauncher_content_toml_string (block, "type");
          gboolean is_required =
            g_regex_match (mandatory_re, block, 0, NULL) ||
            (type != NULL && g_ascii_strcasecmp (type, "required") == 0);
          gboolean is_incompatible =
            type != NULL && g_ascii_strcasecmp (type, "incompatible") == 0;
          GPtrArray *target = is_required ? required :
                              is_incompatible ? incompatible : NULL;
          if (target != NULL)
            {
              g_autofree char *vrange = nuvashalauncher_content_toml_string (block, "versionRange");
              gboolean seen = FALSE;
              gsize id_len = strlen (dep_id);
              for (guint i = 0; i < target->len; i++)
                {
                  const char *existing = g_ptr_array_index (target, i);
                  if (g_strcmp0 (existing, dep_id) == 0 ||
                      (strncmp (existing, dep_id, id_len) == 0 && existing[id_len] == '\t'))
                    {
                      seen = TRUE;
                      break;
                    }
                }
              if (!seen)
                nuvashalauncher_content_add_dependency_with_range (target, dep_id, vrange);
            }
        }
      g_match_info_next (match, NULL);
    }
}

void
nuvashalauncher_content_apply_toml (NuvashaLauncherContentFile *file, const guint8 *data, gsize length,
                  const GByteArray *manifest_data, char **icon_member)
{
  g_autofree char *contents = g_strndup ((const char *) data, length);
  const char *mods = g_strstr_len (contents, -1, "[[mods]]");
  const char *next_section = NULL;
  g_autofree char *scope = NULL;
  const char *lookup = contents;
  g_autofree char *name = NULL;
  g_autofree char *id = NULL;
  g_autofree char *version = NULL;
  g_autofree char *description = NULL;
  g_autofree char *icon = NULL;

  if (mods != NULL)
    {
      next_section = g_strstr_len (mods + strlen ("[[mods]]"), -1, "[[");
      scope = next_section != NULL
                ? g_strndup (mods, next_section - mods) : g_strdup (mods);
      lookup = scope;
    }
  /* Forge ports can declare the Fabric IDs they provide. */
  g_autoptr (GRegex) provides = g_regex_new ("(?m)^\\h*provides\\h*=\\h*(\\[[^]]*\\])", 0, 0, NULL);
  g_autoptr (GMatchInfo) match = NULL;
  if (g_regex_match (provides, lookup, 0, &match))
    {
      g_autofree char *array = g_match_info_fetch (match, 1);
      g_autofree char *json = g_strdup_printf ("{\"provides\":%s}", array);
      g_autoptr (JsonParser) parser = json_parser_new ();
      if (json_parser_load_from_data (parser, json, -1, NULL))
        nuvashalauncher_content_local_provided_ids_from_json (json_node_get_object (json_parser_get_root (parser)),
                                      file->provided_ids);
    }
  name = nuvashalauncher_content_toml_string (lookup, "displayName");
  id = nuvashalauncher_content_toml_string (lookup, "modId");
  version = nuvashalauncher_content_toml_string (lookup, "version");
  if (version != NULL && g_strcmp0 (version, "${file.jarVersion}") == 0 &&
      file->path != NULL)
    {
      g_autofree char *manifest_ver = manifest_data != NULL
        ? manifest_implementation_version_from_bytes (manifest_data->data, manifest_data->len)
        : manifest_implementation_version (file->path);
      if (manifest_ver != NULL)
        {
          g_free (version);
          version = g_steal_pointer (&manifest_ver);
        }
    }
  description = nuvashalauncher_content_toml_string (lookup, "description");
  g_autofree char *authors = nuvashalauncher_content_toml_string (lookup, "authors");
  g_autofree char *homepage = nuvashalauncher_content_toml_string (lookup, "displayURL");
  if (homepage == NULL)
    homepage = nuvashalauncher_content_toml_string (contents, "issueTrackerURL");
  g_autofree char *license = nuvashalauncher_content_toml_string (contents, "license");
  /* Forge often puts logoFile before the [[mods]] table, while the name
   * fields live inside it. */
  icon = nuvashalauncher_content_toml_string (contents, "logoFile");
  if (authors != NULL)
    {
      g_free (file->authors);
      file->authors = g_steal_pointer (&authors);
    }
  if (homepage != NULL)
    {
      g_free (file->homepage);
      file->homepage = g_steal_pointer (&homepage);
    }
  if (license != NULL)
    {
      g_free (file->license);
      file->license = g_steal_pointer (&license);
    }
  g_free (file->local_id);
  file->local_id = g_strdup (id);
  local_dependencies_from_toml (contents, file->local_id,
                                file->required_dependencies,
                                file->incompatible_dependencies);
  if (name == NULL)
    name = g_steal_pointer (&id);
  if (name != NULL)
    {
      g_free (file->project_name);
      file->project_name = g_steal_pointer (&name);
    }
  if (version != NULL)
    {
      g_free (file->version_name);
      file->version_name = g_steal_pointer (&version);
    }
  if (description != NULL)
    {
      g_free (file->description);
      file->description = g_steal_pointer (&description);
    }
  if (icon != NULL)
    {
      g_free (*icon_member);
      *icon_member = g_steal_pointer (&icon);
    }
  file->local_metadata = TRUE;
}

