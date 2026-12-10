/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#define _POSIX_C_SOURCE 200809L

/* Local metadata extraction for installed content. Directory scanning and
 * hashing remain in nuvashalauncher-content-files.c. */

#include "content-files.h"
#include "content-files-private.h"
#include "util/task-private.h"
#include "util/fs.h"
#include "util/zip-reader.h"

#include <archive.h>
#include <archive_entry.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <unistd.h>

#define MAX_LOCAL_ARCHIVE_MEMBER_SIZE (1024 * 1024)
#define MAX_LOCAL_ARCHIVE_ENTRIES 10000
#include <json-glib/json-glib.h>
#include <string.h>

static char *
json_string_member (JsonObject *object, const char *name)
{
  const char *value = json_object_get_string_member_with_default (object, name,
                                                                   NULL);
  return value != NULL ? g_strdup (value) : NULL;
}

static char *
loose_json_string (const guint8 *data, gsize length, const char *name)
{
  char needle[128];
  int needle_len = snprintf (needle, sizeof (needle), "\"%s\"", name);
  const char *start;
  const char *end = NULL;

  if (needle_len < 0 || (size_t) needle_len >= sizeof (needle))
    return NULL;

  start = g_strstr_len ((const char *) data, length, needle);
  if (start == NULL)
    return NULL;
  start += needle_len;
  while ((gsize) (start - (const char *) data) < length &&
         g_ascii_isspace (*start))
    start++;
  if ((gsize) (start - (const char *) data) >= length || *start != ':')
    return NULL;
  start++;
  while ((gsize) (start - (const char *) data) < length &&
         g_ascii_isspace (*start))
    start++;
  if ((gsize) (start - (const char *) data) >= length || *start != '"')
    return NULL;
  start++;
  for (end = start; (gsize) (end - (const char *) data) < length; end++)
    {
      /* A backslash escapes the next character, including another backslash. */
      if (*end == '\\')
        {
          end++;
          continue;
        }
      if (*end == '"')
        return g_strndup (start, end - start);
    }
  return NULL;
}

static void
loose_json_dependencies (const guint8 *data, gsize length,
                          GPtrArray *dependencies)
{
  const char *start = g_strstr_len ((const char *) data, length, "\"depends\"");
  const char *end = NULL;

  if (start == NULL || dependencies == NULL)
    return;
  start = (const char *) memchr (
    start, '{', length - (gsize) (start - (const char *) data));
  if (start == NULL)
    return;
  end = (const char *) memchr (
    start, '}', length - (gsize) (start - (const char *) data));
  if (end == NULL)
    end = (const char *) data + length;
  for (const char *cursor = start; cursor < end; cursor++)
    if (*cursor == '"')
      {
        const char *close = (const char *) memchr (
          cursor + 1, '"', end - (cursor + 1));
        const char *colon = close != NULL ? close + 1 : NULL;
        if (close == NULL || close >= end)
          break;
        while (colon < end && g_ascii_isspace (*colon))
          colon++;
        if (colon < end && *colon == ':')
          {
            g_autofree char *dependency =
              g_strndup (cursor + 1, close - cursor - 1);
            if (g_strcmp0 (dependency, "minecraft") != 0 &&
                g_strcmp0 (dependency, "fabricloader") != 0 &&
                g_strcmp0 (dependency, "java") != 0)
              g_ptr_array_add (dependencies, g_steal_pointer (&dependency));
          }
        cursor = close;
      }
}

static JsonObject *
json_object_member (JsonObject *object, const char *name)
{
  JsonNode *node = json_object_get_member (object, name);

  return node != NULL && JSON_NODE_HOLDS_OBJECT (node)
           ? json_node_get_object (node) : NULL;
}

static char *
json_icon_member (JsonObject *object)
{
  JsonNode *node = json_object_get_member (object, "icon");

  if (node == NULL)
    return NULL;
  if (JSON_NODE_HOLDS_VALUE (node) &&
      json_node_get_value_type (node) == G_TYPE_STRING)
    return json_node_dup_string (node);
  if (JSON_NODE_HOLDS_OBJECT (node))
    {
      const char *best = NULL;
      gint best_size = -1;
      GList *members = json_object_get_members (json_node_get_object (node));

      for (GList *item = members; item != NULL; item = item->next)
        {
          const char *name = item->data;
          char *end = NULL;
          gint64 parsed = g_ascii_strtoll (name, &end, 10);

          if (end == name || *end != '\0' || parsed < 0 ||
              parsed > G_MAXINT)
            continue;

          gint size = (gint) parsed;
          if (size > best_size)
            {
              best = name;
              best_size = size;
            }
        }
      if (best != NULL)
        {
          char *value = g_strdup (json_object_get_string_member_with_default (
            json_node_get_object (node), best, NULL));
          g_list_free (members);
          return value;
        }
      g_list_free (members);
    }
  return NULL;
}

static gboolean
is_builtin_mod_dependency (const char *name)
{
  return name == NULL || *name == '\0' ||
         g_strcmp0 (name, "minecraft") == 0 ||
         g_strcmp0 (name, "fabricloader") == 0 ||
         g_strcmp0 (name, "quilt_loader") == 0 ||
         g_strcmp0 (name, "quilt_base") == 0 ||
         g_strcmp0 (name, "quilted_fabric_api") == 0 ||
         g_strcmp0 (name, "java") == 0;
}

static void
local_dependency_keys (JsonObject *object, GPtrArray *dependencies)
{
  if (object == NULL || dependencies == NULL)
    return;
  GList *members = json_object_get_members (object);

  for (GList *item = members; item != NULL; item = item->next)
    {
      const char *name = item->data;
      if (!is_builtin_mod_dependency (name))
        g_ptr_array_add (dependencies, g_strdup (name));
    }
  g_list_free (members);
}

static void
local_dependency_node (JsonObject *object, const char *name,
                       GPtrArray *dependencies)
{
  JsonNode *node = json_object_get_member (object, name);

  if (node == NULL)
    return;
  if (JSON_NODE_HOLDS_OBJECT (node))
    {
      local_dependency_keys (json_node_get_object (node), dependencies);
      return;
    }
  if (JSON_NODE_HOLDS_ARRAY (node))
    for (guint i = 0; i < json_array_get_length (json_node_get_array (node)); i++)
      {
        JsonNode *item = json_array_get_element (json_node_get_array (node), i);
        const char *value = NULL;
        if (JSON_NODE_HOLDS_VALUE (item) &&
            json_node_get_value_type (item) == G_TYPE_STRING)
          value = json_node_get_string (item);
        else if (JSON_NODE_HOLDS_OBJECT (item))
          {
            JsonObject *dep_obj = json_node_get_object (item);
            if (json_object_get_boolean_member_with_default (dep_obj, "optional", FALSE))
              continue;
            value = json_object_get_string_member_with_default (dep_obj, "id", NULL);
          }
        if (!is_builtin_mod_dependency (value))
          g_ptr_array_add (dependencies, g_strdup (value));
      }
}

void
nuvashalauncher_content_merge_dependencies (GPtrArray **destination, GPtrArray *source)
{
  if (source == NULL || source->len == 0)
    return;
  if (*destination == NULL)
    *destination = g_ptr_array_new_with_free_func (g_free);

  g_autoptr (GHashTable) seen = g_hash_table_new (g_str_hash, g_str_equal);
  for (guint j = 0; j < (*destination)->len; j++)
    {
      const char *existing = g_ptr_array_index (*destination, j);
      if (existing != NULL)
        g_hash_table_add (seen, (gpointer) existing);
    }

  for (guint i = 0; i < source->len; i++)
    {
      const char *value = g_ptr_array_index (source, i);
      if (value != NULL && g_hash_table_add (seen, (gpointer) value))
        g_ptr_array_add (*destination, g_strdup (value));
    }
}

static char *
toml_string (const char *contents, const char *key)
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

static gboolean
archive_entry_bytes (struct archive *archive, struct archive_entry *header,
                     GByteArray **out)
{
  la_int64_t size = archive_entry_size (header);
  const void *block = NULL;
  size_t block_size = 0;
  la_int64_t offset = 0;
  GByteArray *bytes = g_byte_array_new ();

  if (archive_entry_size_is_set (header) &&
      (size < 0 || size > (la_int64_t) MAX_LOCAL_ARCHIVE_MEMBER_SIZE))
    {
      g_byte_array_unref (bytes);
      return FALSE;
    }
  for (;;)
    {
      int status = archive_read_data_block (archive, &block, &block_size, &offset);

      if (status == ARCHIVE_EOF)
        break;
      if (status != ARCHIVE_OK ||
          block_size > MAX_LOCAL_ARCHIVE_MEMBER_SIZE - bytes->len)
        {
          g_byte_array_unref (bytes);
          return FALSE;
        }

      g_byte_array_append (bytes, block, block_size);
    }

  *out = bytes;
  return TRUE;
}

static void
read_archive_members_libarchive (const char *path, const char * const *members,
                                 gsize count, gboolean stop_on_first,
                                 GByteArray **out_results)
{
  struct archive *archive = NULL;
  struct archive_entry *header = NULL;
  guint entries = 0;
  gsize remaining = count;
  int status = ARCHIVE_EOF;
  int fd = -1;

  for (gsize i = 0; i < count; i++)
    out_results[i] = NULL;

  fd = open (path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
  if (fd < 0)
    return;

  archive = archive_read_new ();
  archive_read_support_filter_all (archive);
  archive_read_support_format_zip (archive);
  if (archive_read_open_fd (archive, fd, 64 * 1024) != ARCHIVE_OK)
    {
      archive_read_free (archive);
      close (fd);
      return;
    }

  while (remaining > 0 &&
         ((status = archive_read_next_header (archive, &header)) == ARCHIVE_OK ||
          status == ARCHIVE_WARN))
    {
      const char *entry_name;
      gboolean matched = FALSE;

      if (++entries > MAX_LOCAL_ARCHIVE_ENTRIES)
        break;

      entry_name = archive_entry_pathname (header);
      if (archive_entry_filetype (header) == AE_IFREG && entry_name != NULL)
        {
          for (gsize i = 0; i < count; i++)
            {
              if (out_results[i] == NULL && g_strcmp0 (entry_name, members[i]) == 0)
                {
                  if (archive_entry_bytes (archive, header, &out_results[i]) &&
                      out_results[i] != NULL)
                    {
                      if (stop_on_first)
                        remaining = 0;
                      else
                        remaining--;
                    }
                  matched = TRUE;
                  break;
                }
            }
        }
      if (!matched)
        archive_read_data_skip (archive);
    }

  if (status != ARCHIVE_EOF && status != ARCHIVE_OK && status != ARCHIVE_WARN)
    {
      for (gsize i = 0; i < count; i++)
        g_clear_pointer (&out_results[i], g_byte_array_unref);
    }

  archive_read_close (archive);
  archive_read_free (archive);
  close (fd);
}

void
nuvashalauncher_content_read_archive_members (const char *path,
                                              const char * const *members,
                                              gsize count,
                                              gboolean stop_on_first,
                                              GByteArray **out_results)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherZipReader) reader = NULL;

  for (gsize i = 0; i < count; i++)
    out_results[i] = NULL;

  reader = nuvashalauncher_zip_reader_open (path, 0, &error);
  if (reader == NULL)
    return;

  for (gsize i = 0; i < count; i++)
    {
      if (!nuvashalauncher_zip_reader_has_entry (reader, members[i]))
        continue;

      g_autoptr (GError) entry_error = NULL;
      out_results[i] = nuvashalauncher_zip_reader_read_entry (
        reader, members[i], MAX_LOCAL_ARCHIVE_MEMBER_SIZE, &entry_error);
      if (out_results[i] == NULL &&
          g_error_matches (entry_error, NUVASHALAUNCHER_ZIP_ERROR,
                           NUVASHALAUNCHER_ZIP_ERROR_UNSUPPORTED_METHOD))
        {
          for (gsize j = 0; j < count; j++)
            g_clear_pointer (&out_results[j], g_byte_array_unref);
          g_clear_pointer (&reader, nuvashalauncher_zip_reader_free);
          read_archive_members_libarchive (path, members, count, stop_on_first,
                                           out_results);
          return;
        }
      if (stop_on_first && out_results[i] != NULL)
        break;
    }
}

static void
local_provided_ids_from_json (JsonObject *object, GPtrArray *provided_ids)
{
  if (object == NULL || provided_ids == NULL)
    return;

  JsonNode *provides = json_object_get_member (object, "provides");
  if (provides != NULL && JSON_NODE_HOLDS_ARRAY (provides))
    {
      JsonArray *arr = json_node_get_array (provides);
      for (guint i = 0; i < json_array_get_length (arr); i++)
        {
          JsonNode *item = json_array_get_element (arr, i);
          const char *val = NULL;
          if (JSON_NODE_HOLDS_VALUE (item) &&
              json_node_get_value_type (item) == G_TYPE_STRING)
            val = json_node_get_string (item);
          else if (JSON_NODE_HOLDS_OBJECT (item))
            val = json_object_get_string_member_with_default (
              json_node_get_object (item), "id", NULL);
          if (val != NULL && *val != '\0')
            g_ptr_array_add (provided_ids, g_strdup (val));
        }
    }

  JsonNode *jars = json_object_get_member (object, "jars");
  if (jars != NULL && JSON_NODE_HOLDS_ARRAY (jars))
    {
      JsonArray *arr = json_node_get_array (jars);
      for (guint i = 0; i < json_array_get_length (arr); i++)
        {
          JsonNode *item = json_array_get_element (arr, i);
          if (!JSON_NODE_HOLDS_OBJECT (item))
            continue;
          const char *path = json_object_get_string_member_with_default (
            json_node_get_object (item), "file", NULL);
          if (path == NULL || *path == '\0')
            continue;
          g_autofree char *base = g_path_get_basename (path);
          if (!g_str_has_suffix (base, ".jar"))
            continue;
          /* Strip "-<version>.jar" to recover the bundled mod ID (e.g.
           * "fabric-resource-loader-v0-3.0.1+abc.jar" -> "fabric-resource-loader-v0"). */
          const char *dash = base;
          const char *cut = NULL;
          while ((dash = strchr (dash, '-')) != NULL)
            {
              if (g_ascii_isdigit (dash[1]))
                {
                  cut = dash;
                  break;
                }
              dash++;
            }
          if (cut != NULL && cut > base)
            g_ptr_array_add (provided_ids, g_strndup (base, (gsize) (cut - base)));
        }
    }
}

static void
apply_local_json (NuvashaLauncherContentFile *file, const char *name,
                  const guint8 *data, gsize length, char **icon_member)
{
  g_autoptr (JsonParser) parser = json_parser_new ();
  g_autoptr (GError) error = NULL;
  JsonNode *root = NULL;
  JsonObject *object = NULL;

  if (!json_parser_load_from_data (parser, (const char *) data, length, &error))
    {
      if (g_strcmp0 (name, "fabric.mod.json") == 0)
        {
          g_free (file->project_name);
          g_free (file->local_id);
          g_free (file->version_name);
          g_free (*icon_member);
          file->project_name = loose_json_string (data, length, "name");
          file->local_id = loose_json_string (data, length, "id");
          file->version_name = loose_json_string (data, length, "version");
          *icon_member = loose_json_string (data, length, "icon");
          loose_json_dependencies (data, length, file->required_dependencies);
          file->local_metadata = file->project_name != NULL;
        }
      return;
    }
  root = json_parser_get_root (parser);
  if (g_strcmp0 (name, "quilt.mod.json") == 0)
    {
      if (!JSON_NODE_HOLDS_OBJECT (root))
        return;
      object = json_object_member (json_node_get_object (root),
                                   "quilt_loader");
      if (object == NULL)
        return;
      g_free (file->project_name);
      g_free (file->local_id);
      g_free (file->version_name);
      file->project_name = json_string_member (object, "id");
      file->local_id = json_string_member (object, "id");
      file->version_name = json_string_member (object, "version");
      {
        JsonObject *metadata = json_object_member (object, "metadata");
        if (metadata != NULL)
          {
            char *metadata_name = json_string_member (metadata, "name");
            char *description = json_string_member (metadata, "description");
            if (metadata_name != NULL)
              {
                g_free (file->project_name);
                file->project_name = metadata_name;
              }
            else
              g_free (metadata_name);
            g_free (file->description);
            file->description = description;
            g_free (*icon_member);
            *icon_member = json_icon_member (metadata);
          }
      }
      local_dependency_node (object, "depends", file->required_dependencies);
      local_provided_ids_from_json (object, file->provided_ids);
      file->local_metadata = TRUE;
      return;
    }
  if (!JSON_NODE_HOLDS_OBJECT (root))
    return;
  object = json_node_get_object (root);
  g_free (file->project_name);
  g_free (file->local_id);
  g_free (file->description);
  g_free (file->version_name);
  g_free (*icon_member);
  file->project_name = json_string_member (object, "name");
  file->local_id = json_string_member (object, "id");
  file->description = json_string_member (object, "description");
  file->version_name = json_string_member (object, "version");
  *icon_member = json_icon_member (object);
  local_dependency_node (object, "depends", file->required_dependencies);
  local_provided_ids_from_json (object, file->provided_ids);
  file->local_metadata = TRUE;
}

static void
apply_local_mcmod (NuvashaLauncherContentFile *file, const guint8 *data, gsize length,
                   char **icon_member)
{
  g_autoptr (JsonParser) parser = json_parser_new ();
  g_autoptr (GError) error = NULL;
  JsonNode *root = NULL;
  JsonObject *object = NULL;

  if (!json_parser_load_from_data (parser, (const char *) data, length, &error))
    return;
  root = json_parser_get_root (parser);
  if (JSON_NODE_HOLDS_ARRAY (root) &&
      json_array_get_length (json_node_get_array (root)) > 0)
    {
      JsonNode *first = json_array_get_element (json_node_get_array (root), 0);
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
          JsonNode *first = json_array_get_element (json_node_get_array (mods), 0);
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
  *icon_member = json_string_member (object, "logoFile");
  file->local_metadata = TRUE;
}

static char *
manifest_implementation_version (const char *jar_path)
{
  static const char * const manifest_member[] = { "META-INF/MANIFEST.MF" };
  GByteArray *results[1] = { NULL };
  g_autoptr (GByteArray) data = NULL;
  g_autofree char *text = NULL;
  g_auto (GStrv) lines = NULL;

  nuvashalauncher_content_read_archive_members (jar_path, manifest_member, 1, TRUE, results);
  data = results[0];
  if (data == NULL || data->len == 0)
    return NULL;

  text = g_strndup ((const char *) data->data, data->len);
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

static void
apply_local_toml (NuvashaLauncherContentFile *file, const guint8 *data, gsize length,
                  char **icon_member)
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
  name = toml_string (lookup, "displayName");
  id = toml_string (lookup, "modId");
  version = toml_string (lookup, "version");
  if (version != NULL && g_strcmp0 (version, "${file.jarVersion}") == 0 &&
      file->path != NULL)
    {
      g_autofree char *manifest_ver = manifest_implementation_version (file->path);
      if (manifest_ver != NULL)
        {
          g_free (version);
          version = g_steal_pointer (&manifest_ver);
        }
    }
  description = toml_string (lookup, "description");
  /* Forge often puts logoFile before the [[mods]] table, while the name
   * fields live inside it. */
  icon = toml_string (contents, "logoFile");
  g_free (file->local_id);
  file->local_id = g_strdup (id);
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

static void
append_mc_text_component (JsonNode *node, GString *out, guint depth)
{
  if (node == NULL || depth > 8)
    return;

  if (JSON_NODE_HOLDS_VALUE (node) &&
      json_node_get_value_type (node) == G_TYPE_STRING)
    {
      g_string_append (out, json_node_get_string (node));
      return;
    }

  if (JSON_NODE_HOLDS_OBJECT (node))
    {
      JsonObject *obj = json_node_get_object (node);
      const char *text = json_object_get_string_member_with_default (obj, "text", NULL);
      JsonNode *extra = json_object_get_member (obj, "extra");

      if (text != NULL)
        g_string_append (out, text);
      if (extra != NULL && JSON_NODE_HOLDS_ARRAY (extra))
        {
          JsonArray *arr = json_node_get_array (extra);
          for (guint i = 0; i < json_array_get_length (arr); i++)
            append_mc_text_component (json_array_get_element (arr, i), out, depth + 1);
        }
      return;
    }

  if (JSON_NODE_HOLDS_ARRAY (node))
    {
      JsonArray *arr = json_node_get_array (node);
      for (guint i = 0; i < json_array_get_length (arr); i++)
        append_mc_text_component (json_array_get_element (arr, i), out, depth + 1);
    }
}

static char *
extract_pack_description (JsonNode *description)
{
  g_autoptr (GString) raw = g_string_new (NULL);
  g_autoptr (GString) clean = g_string_new (NULL);

  append_mc_text_component (description, raw, 0);
  if (raw->len == 0)
    return NULL;

  /* Strip Minecraft section-sign (§, UTF-8 0xC2 0xA7) formatting codes. */
  for (const char *p = raw->str; *p != '\0'; )
    {
      if ((guchar) p[0] == 0xc2 && (guchar) p[1] == 0xa7 && p[2] != '\0')
        {
          p += 2;
          p = g_utf8_next_char (p);
          continue;
        }
      const char *next = g_utf8_next_char (p);
      g_string_append_len (clean, p, next - p);
      p = next;
    }

  g_strstrip (clean->str);
  return clean->str[0] != '\0' ? g_strdup (clean->str) : NULL;
}

static void
apply_resource_metadata (NuvashaLauncherContentFile *file)
{
  if (file->path != NULL && g_file_test (file->path, G_FILE_TEST_IS_DIR))
    {
      g_autofree char *mcmeta_path = g_build_filename (file->path, "pack.mcmeta", NULL);
      g_autofree char *pack_png = g_build_filename (file->path, "pack.png", NULL);
      g_autofree char *contents = NULL;
      gsize length = 0;

      GStatBuf st;
      if (g_lstat (mcmeta_path, &st) == 0 && S_ISREG (st.st_mode) &&
          st.st_size >= 0 && st.st_size <= 1024 * 1024 &&
          g_file_get_contents (mcmeta_path, &contents, &length, NULL) && contents != NULL)
        {
          g_autoptr (JsonParser) parser = json_parser_new ();
          if (json_parser_load_from_data (parser, contents, (gssize) length, NULL))
            {
              JsonNode *root = json_parser_get_root (parser);
              JsonNode *pack = root != NULL && JSON_NODE_HOLDS_OBJECT (root)
                                 ? json_object_get_member (
                                     json_node_get_object (root), "pack") : NULL;
              JsonNode *description = pack != NULL && JSON_NODE_HOLDS_OBJECT (pack)
                                        ? json_object_get_member (
                                            json_node_get_object (pack), "description")
                                        : NULL;
              if (description != NULL)
                {
                  char *parsed = extract_pack_description (description);
                  if (parsed != NULL)
                    {
                      g_free (file->description);
                      file->description = parsed;
                    }
                }
            }
        }

      if (g_file_test (pack_png, G_FILE_TEST_IS_REGULAR))
        {
          g_free (file->local_icon_path);
          file->local_icon_path = g_steal_pointer (&pack_png);
        }

      file->local_metadata = TRUE;
      return;
    }

  static const char * const members[] = { "pack.mcmeta", "pack.png" };
  GByteArray *results[2] = { NULL, NULL };
  g_autoptr (GByteArray) metadata = NULL;
  g_autoptr (GByteArray) icon = NULL;
  g_autofree char *cached_icon = NULL;
  gsize query_count = 2;

  if (file->sha1 != NULL)
    {
      cached_icon = nuvashalauncher_content_local_icon_cache_path (file->sha1, NULL);
      if (g_file_test (cached_icon, G_FILE_TEST_IS_REGULAR))
        {
          g_free (file->local_icon_path);
          file->local_icon_path = g_steal_pointer (&cached_icon);
          query_count = 1;
        }
    }

  nuvashalauncher_content_read_archive_members (file->path, members, query_count, FALSE, results);
  metadata = results[0];
  icon = results[1];

  if (metadata != NULL)
    {
      g_autoptr (JsonParser) parser = json_parser_new ();
      if (json_parser_load_from_data (parser, (const char *) metadata->data,
                                      metadata->len, NULL))
        {
          JsonNode *root = json_parser_get_root (parser);
          JsonNode *pack = root != NULL && JSON_NODE_HOLDS_OBJECT (root)
                             ? json_object_get_member (
                                 json_node_get_object (root), "pack") : NULL;
          JsonNode *description = pack != NULL && JSON_NODE_HOLDS_OBJECT (pack)
                                    ? json_object_get_member (
                                        json_node_get_object (pack), "description")
                                    : NULL;
          if (description != NULL)
            {
              char *parsed = extract_pack_description (description);
              if (parsed != NULL)
                {
                  g_free (file->description);
                  file->description = parsed;
                }
            }
        }
    }
  if (icon != NULL && file->sha1 != NULL && file->local_icon_path == NULL)
    {
      g_autofree char *path = NULL;
      if (nuvashalauncher_content_write_cached_local_icon (
            file->sha1, icon->data, icon->len, &path, NULL))
        {
          g_free (file->local_icon_path);
          file->local_icon_path = g_steal_pointer (&path);
        }
    }
  file->local_metadata = TRUE;
}

void
nuvashalauncher_content_apply_local_metadata (NuvashaLauncherContentFile *file, NuvashaLauncherContentType type)
{
  if (file->provided_ids == NULL)
    file->provided_ids = g_ptr_array_new_with_free_func (g_free);
  if (file->required_dependencies == NULL)
    file->required_dependencies = g_ptr_array_new_with_free_func (g_free);
  if (file->optional_dependencies == NULL)
    file->optional_dependencies = g_ptr_array_new_with_free_func (g_free);
  if (file->incompatible_dependencies == NULL)
    file->incompatible_dependencies = g_ptr_array_new_with_free_func (g_free);
  if (type == NUVASHALAUNCHER_CONTENT_RESOURCE_PACK ||
      type == NUVASHALAUNCHER_CONTENT_DATAPACK)
    {
      apply_resource_metadata (file);
      return;
    }
  if (type == NUVASHALAUNCHER_CONTENT_SHADER_PACK)
    {
      file->local_metadata = TRUE;
      return;
    }
  static const char * const mod_members[] = {
    "fabric.mod.json",
    "quilt.mod.json",
    "META-INF/mods.toml",
    "META-INF/neoforge.mods.toml",
    "mcmod.info",
  };
  GByteArray *results[G_N_ELEMENTS (mod_members)] = { NULL };
  char *icon_member = NULL;

  /* Stop scanning as soon as one loader metadata file is matched. */
  nuvashalauncher_content_read_archive_members (
    file->path, mod_members, G_N_ELEMENTS (mod_members), TRUE, results);

  if (results[0] != NULL)
    apply_local_json (file, "fabric.mod.json", results[0]->data, results[0]->len,
                      &icon_member);
  else if (results[1] != NULL)
    apply_local_json (file, "quilt.mod.json", results[1]->data, results[1]->len,
                      &icon_member);
  else if (results[2] != NULL)
    apply_local_toml (file, results[2]->data, results[2]->len, &icon_member);
  else if (results[3] != NULL)
    apply_local_toml (file, results[3]->data, results[3]->len, &icon_member);
  else if (results[4] != NULL)
    apply_local_mcmod (file, results[4]->data, results[4]->len, &icon_member);

  for (gsize i = 0; i < G_N_ELEMENTS (results); i++)
    g_clear_pointer (&results[i], g_byte_array_unref);

  if (icon_member != NULL)
    {
      const char *trimmed = icon_member;
      while (*trimmed == '/')
        trimmed++;
      if (trimmed != icon_member)
        {
          char *normalized = *trimmed != '\0' ? g_strdup (trimmed) : NULL;
          g_free (icon_member);
          icon_member = normalized;
        }
    }

  g_free (file->local_icon_member);
  file->local_icon_member = icon_member;
}
