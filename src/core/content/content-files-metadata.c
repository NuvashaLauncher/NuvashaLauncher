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

#include <archive.h>
#include <archive_entry.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <unistd.h>

#define MAX_LOCAL_ARCHIVE_MEMBER_SIZE (1024 * 1024)
#define MAX_LOCAL_ICON_SIZE (16 * 1024 * 1024)
#define MAX_LOCAL_BUNDLED_JAR_SIZE (64 * 1024 * 1024)
#define MAX_LOCAL_BUNDLED_JAR_DEPTH 5
#define MAX_LOCAL_ARCHIVE_ENTRIES 65536
#include <json-glib/json-glib.h>
#include "util/json.h"
#include <string.h>

#define json_string_member(obj, name) nuvashalauncher_json_object_dup_string ((obj), (name))
#define json_object_member(obj, name) nuvashalauncher_json_object_get_object ((obj), (name))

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
          if ((gsize) (end + 1 - (const char *) data) >= length)
            break;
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
         g_ascii_strcasecmp (name, "minecraft") == 0 ||
         g_ascii_strcasecmp (name, "fabricloader") == 0 ||
         g_ascii_strcasecmp (name, "quilt_loader") == 0 ||
         g_ascii_strcasecmp (name, "quilt_base") == 0 ||
         g_ascii_strcasecmp (name, "quilted_fabric_api") == 0 ||
         g_ascii_strcasecmp (name, "forge") == 0 ||
         g_ascii_strcasecmp (name, "fml") == 0 ||
         g_ascii_strcasecmp (name, "mcp") == 0 ||
         g_ascii_strcasecmp (name, "mod_minecraftforge") == 0 ||
         g_ascii_strcasecmp (name, "neoforge") == 0 ||
         g_ascii_strcasecmp (name, "java") == 0;
}

static void
add_dependency_with_range (GPtrArray *dependencies, const char *id, const char *range)
{
  if (range != NULL)
    {
      while (*range == ' ' || *range == '\t')
        range++;
    }
  if (range != NULL && *range != '\0' &&
      g_strcmp0 (range, "*") != 0 &&
      g_strcmp0 (range, "[,)") != 0 &&
      g_strcmp0 (range, "(,)") != 0)
    g_ptr_array_add (dependencies, g_strdup_printf ("%s\t%s", id, range));
  else
    g_ptr_array_add (dependencies, g_strdup (id));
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
      if (is_builtin_mod_dependency (name))
        continue;
      JsonNode *val = json_object_get_member (object, name);
      if (val != NULL && JSON_NODE_HOLDS_VALUE (val) &&
          json_node_get_value_type (val) == G_TYPE_STRING)
        add_dependency_with_range (dependencies, name, json_node_get_string (val));
      else if (val != NULL && JSON_NODE_HOLDS_ARRAY (val))
        {
          JsonArray *arr = json_node_get_array (val);
          g_autoptr (GString) joined = g_string_new (NULL);
          for (guint i = 0; i < json_array_get_length (arr); i++)
            {
              JsonNode *elem = json_array_get_element (arr, i);
              if (elem != NULL && JSON_NODE_HOLDS_VALUE (elem) &&
                  json_node_get_value_type (elem) == G_TYPE_STRING)
                {
                  const char *s = json_node_get_string (elem);
                  if (s != NULL && *s != '\0')
                    {
                      if (joined->len > 0)
                        g_string_append (joined, " || ");
                      g_string_append (joined, s);
                    }
                }
            }
          add_dependency_with_range (dependencies, name, joined->len > 0 ? joined->str : NULL);
        }
      else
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
is_local_icon_name (const char *name)
{
  const char *dot = name != NULL ? strrchr (name, '.') : NULL;
  return dot != NULL &&
         (g_ascii_strcasecmp (dot, ".png") == 0 ||
          g_ascii_strcasecmp (dot, ".jpg") == 0 ||
          g_ascii_strcasecmp (dot, ".jpeg") == 0 ||
          g_ascii_strcasecmp (dot, ".gif") == 0 ||
          g_ascii_strcasecmp (dot, ".webp") == 0);
}

static gboolean
archive_entry_bytes (struct archive *archive, struct archive_entry *header,
                     GByteArray **out)
{
  const char *name = archive_entry_pathname (header);
  gsize limit = (name != NULL && g_str_has_suffix (name, ".jar"))
                  ? MAX_LOCAL_BUNDLED_JAR_SIZE
                  : is_local_icon_name (name)
                      ? MAX_LOCAL_ICON_SIZE
                      : MAX_LOCAL_ARCHIVE_MEMBER_SIZE;
  la_int64_t size = archive_entry_size (header);
  const void *block = NULL;
  size_t block_size = 0;
  la_int64_t offset = 0;
  GByteArray *bytes = g_byte_array_new ();

  if (archive_entry_size_is_set (header) &&
      (size < 0 || size > (la_int64_t) limit))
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
          block_size > limit - bytes->len)
        {
          g_byte_array_unref (bytes);
          return FALSE;
        }

      g_byte_array_append (bytes, block, block_size);
    }

  *out = bytes;
  return TRUE;
}

void
nuvashalauncher_content_read_archive_members (const char *path,
                                              const char * const *members,
                                              gsize count,
                                              gboolean stop_on_first,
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

}

/* A bundled jar's filename is an artifact name, not its mod ID. */
static char *toml_string (const char *contents, const char *key);

static void
collect_jar_paths (JsonObject *object, const char *path_key, GPtrArray *paths)
{
  JsonNode *jars = json_object_get_member (object, "jars");
  if (!jars || !JSON_NODE_HOLDS_ARRAY (jars))
    return;
  JsonArray *arr = json_node_get_array (jars);
  for (guint i = 0; i < json_array_get_length (arr) && paths->len < 128; i++)
    {
      JsonNode *item = json_array_get_element (arr, i);
      if (!JSON_NODE_HOLDS_OBJECT (item))
        continue;
      g_autofree char *path = json_string_member (json_node_get_object (item), path_key);
      if (path && g_str_has_suffix (path, ".jar"))
        g_ptr_array_add (paths, g_steal_pointer (&path));
    }
}

static void
read_bundled_ids (GByteArray *jar, GPtrArray *ids, guint depth)
{
  struct archive *archive = archive_read_new ();
  struct archive_entry *header;
  g_autoptr (GPtrArray) nested_paths = g_ptr_array_new_with_free_func (g_free);
  gboolean found_meta = FALSE;

  archive_read_support_format_zip (archive);
  if (archive_read_open_memory (archive, jar->data, jar->len) == ARCHIVE_OK)
    for (guint i = 0; i < MAX_LOCAL_ARCHIVE_ENTRIES &&
         archive_read_next_header (archive, &header) == ARCHIVE_OK; i++)
      {
        const char *entry_name = archive_entry_pathname (header);
        if (!found_meta && g_strcmp0 (entry_name, "fabric.mod.json") == 0)
          {
            found_meta = TRUE;
            g_autoptr (GByteArray) bytes = NULL;
            g_autoptr (JsonParser) parser = json_parser_new ();
            if (!archive_entry_bytes (archive, header, &bytes) || !bytes->len ||
                !json_parser_load_from_data (parser, (const char *) bytes->data, bytes->len, NULL))
              continue;
            JsonNode *root = json_parser_get_root (parser);
            if (!root || !JSON_NODE_HOLDS_OBJECT (root))
              continue;
            JsonObject *object = json_node_get_object (root);
            g_autofree char *id = json_string_member (object, "id");
            if (id && *id)
              {
                g_ptr_array_add (ids, g_steal_pointer (&id));
                local_provided_ids_from_json (object, ids);
              }
            if (depth < MAX_LOCAL_BUNDLED_JAR_DEPTH)
              collect_jar_paths (object, "file", nested_paths);
          }
        else if (!found_meta &&
                 (g_strcmp0 (entry_name, "META-INF/mods.toml") == 0 ||
                  g_strcmp0 (entry_name, "META-INF/neoforge.mods.toml") == 0))
          {
            found_meta = TRUE;
            g_autoptr (GByteArray) bytes = NULL;
            if (!archive_entry_bytes (archive, header, &bytes) || !bytes->len)
              continue;
            g_autofree char *contents = g_strndup ((const char *) bytes->data, bytes->len);
            g_autofree char *id = toml_string (contents, "modId");
            if (id && *id)
              g_ptr_array_add (ids, g_steal_pointer (&id));
          }
        else if (depth < MAX_LOCAL_BUNDLED_JAR_DEPTH &&
                 g_strcmp0 (entry_name, "META-INF/jarjar/metadata.json") == 0)
          {
            g_autoptr (GByteArray) bytes = NULL;
            g_autoptr (JsonParser) parser = json_parser_new ();
            if (archive_entry_bytes (archive, header, &bytes) && bytes->len &&
                json_parser_load_from_data (parser, (const char *) bytes->data, bytes->len, NULL))
              {
                JsonNode *root = json_parser_get_root (parser);
                if (root && JSON_NODE_HOLDS_OBJECT (root))
                  collect_jar_paths (json_node_get_object (root), "path", nested_paths);
              }
          }
      }
  archive_read_free (archive);

  if (nested_paths->len == 0 || depth >= MAX_LOCAL_BUNDLED_JAR_DEPTH)
    return;

  struct archive *nested_archive = archive_read_new ();
  archive_read_support_format_zip (nested_archive);
  if (archive_read_open_memory (nested_archive, jar->data, jar->len) == ARCHIVE_OK)
    for (guint i = 0; i < MAX_LOCAL_ARCHIVE_ENTRIES &&
         archive_read_next_header (nested_archive, &header) == ARCHIVE_OK; i++)
      {
        const char *entry_name = archive_entry_pathname (header);
        if (entry_name == NULL)
          continue;
        for (guint j = 0; j < nested_paths->len; j++)
          {
            if (g_strcmp0 (entry_name, g_ptr_array_index (nested_paths, j)) == 0)
              {
                g_autoptr (GByteArray) inner = NULL;
                if (archive_entry_bytes (nested_archive, header, &inner) && inner != NULL)
                  read_bundled_ids (inner, ids, depth + 1);
                break;
              }
          }
      }
  archive_read_free (nested_archive);
}

static void
read_declared_jars (NuvashaLauncherContentFile *file, JsonObject *object, const char *path_key)
{
  g_autoptr (GPtrArray) paths = g_ptr_array_new_with_free_func (g_free);
  collect_jar_paths (object, path_key, paths);
  if (!paths->len)
    return;

  /* Use the same bounded archive reader, with no extraction to disk. */
  g_autofree GByteArray **members = g_new0 (GByteArray *, paths->len);
  nuvashalauncher_content_read_archive_members (file->path, (const char * const *) paths->pdata,
                                                paths->len, FALSE, members);
  for (guint i = 0; i < paths->len; i++)
    if (members[i])
      {
        read_bundled_ids (members[i], file->provided_ids, 1);
        g_byte_array_unref (members[i]);
      }
}

static char *
json_authors_string (JsonObject *object, const char *member)
{
  JsonNode *node = json_object_get_member (object, member);
  if (node == NULL)
    return NULL;
  if (JSON_NODE_HOLDS_VALUE (node) && json_node_get_value_type (node) == G_TYPE_STRING)
    return json_node_dup_string (node);
  if (JSON_NODE_HOLDS_ARRAY (node))
    {
      JsonArray *arr = json_node_get_array (node);
      g_autoptr (GString) out = g_string_new (NULL);
      for (guint i = 0; i < json_array_get_length (arr); i++)
        {
          JsonNode *item = json_array_get_element (arr, i);
          const char *name = NULL;
          if (item == NULL)
            continue;
          if (JSON_NODE_HOLDS_VALUE (item) && json_node_get_value_type (item) == G_TYPE_STRING)
            name = json_node_get_string (item);
          else if (JSON_NODE_HOLDS_OBJECT (item))
            name = json_object_get_string_member_with_default (json_node_get_object (item), "name", NULL);
          if (name != NULL && *name != '\0')
            {
              if (out->len > 0)
                g_string_append (out, ", ");
              g_string_append (out, name);
            }
        }
      return out->len > 0 ? g_string_free (g_steal_pointer (&out), FALSE) : NULL;
    }
  if (JSON_NODE_HOLDS_OBJECT (node))
    {
      /* Quilt contributors map: { "AuthorName": "Role", ... } */
      GList *members = json_object_get_members (json_node_get_object (node));
      g_autoptr (GString) out = g_string_new (NULL);
      for (GList *l = members; l != NULL; l = l->next)
        {
          const char *name = l->data;
          if (name != NULL && *name != '\0')
            {
              if (out->len > 0)
                g_string_append (out, ", ");
              g_string_append (out, name);
            }
        }
      g_list_free (members);
      return out->len > 0 ? g_string_free (g_steal_pointer (&out), FALSE) : NULL;
    }
  return NULL;
}

static char *
json_license_string (JsonObject *object, const char *member)
{
  if (object == NULL || !json_object_has_member (object, member))
    return NULL;
  JsonNode *node = json_object_get_member (object, member);
  if (node == NULL)
    return NULL;
  if (JSON_NODE_HOLDS_OBJECT (node))
    {
      JsonObject *lo = json_node_get_object (node);
      char *name = json_string_member (lo, "name");
      if (name != NULL)
        return name;
      return json_string_member (lo, "id");
    }
  return json_authors_string (object, member);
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
            g_free (file->authors);
            file->authors = json_authors_string (metadata, "contributors");
            g_free (file->license);
            file->license = json_license_string (metadata, "license");
            JsonObject *contact = json_object_member (metadata, "contact");
            if (contact != NULL)
              {
                g_free (file->homepage);
                file->homepage = json_string_member (contact, "homepage");
                if (file->homepage == NULL)
                  file->homepage = json_string_member (contact, "sources");
              }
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
  g_free (file->authors);
  file->authors = json_authors_string (object, "authors");
  g_free (file->license);
  file->license = json_authors_string (object, "license");
  {
    JsonObject *contact = json_object_member (object, "contact");
    if (contact != NULL)
      {
        g_free (file->homepage);
        file->homepage = json_string_member (contact, "homepage");
        if (file->homepage == NULL)
          file->homepage = json_string_member (contact, "sources");
      }
  }
  *icon_member = json_icon_member (object);
  local_dependency_node (object, "depends", file->required_dependencies);
  local_provided_ids_from_json (object, file->provided_ids);
  read_declared_jars (file, object, "file");
  file->local_metadata = TRUE;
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

      if (dep_id[0] == '\0' || is_builtin_mod_dependency (dep_id) ||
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
        add_dependency_with_range (required_deps, dep_id, range);
    }
}

static void
apply_local_mcmod (NuvashaLauncherContentFile *file, const guint8 *data, gsize length,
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
  file->authors = json_authors_string (object, "authorList");
  if (file->authors == NULL)
    file->authors = json_authors_string (object, "authors");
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

static void
apply_local_litemod (NuvashaLauncherContentFile *file, const guint8 *data, gsize length)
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
      g_autofree char *dep_id = toml_string (block, "modId");
      if (dep_id != NULL && !is_builtin_mod_dependency (dep_id) &&
          g_strcmp0 (dep_id, self_id) != 0)
        {
          g_autofree char *type = toml_string (block, "type");
          gboolean is_required =
            g_regex_match (mandatory_re, block, 0, NULL) ||
            (type != NULL && g_ascii_strcasecmp (type, "required") == 0);
          gboolean is_incompatible =
            type != NULL && g_ascii_strcasecmp (type, "incompatible") == 0;
          GPtrArray *target = is_required ? required :
                              is_incompatible ? incompatible : NULL;
          if (target != NULL)
            {
              g_autofree char *vrange = toml_string (block, "versionRange");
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
                add_dependency_with_range (target, dep_id, vrange);
            }
        }
      g_match_info_next (match, NULL);
    }
}

static void
apply_local_toml (NuvashaLauncherContentFile *file, const guint8 *data, gsize length,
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
        local_provided_ids_from_json (json_node_get_object (json_parser_get_root (parser)),
                                      file->provided_ids);
    }
  name = toml_string (lookup, "displayName");
  id = toml_string (lookup, "modId");
  version = toml_string (lookup, "version");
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
  description = toml_string (lookup, "description");
  g_autofree char *authors = toml_string (lookup, "authors");
  g_autofree char *homepage = toml_string (lookup, "displayURL");
  if (homepage == NULL)
    homepage = toml_string (contents, "issueTrackerURL");
  g_autofree char *license = toml_string (contents, "license");
  /* Forge often puts logoFile before the [[mods]] table, while the name
   * fields live inside it. */
  icon = toml_string (contents, "logoFile");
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

static const char *
pack_format_mc_version (NuvashaLauncherContentType type, gint fmt, gboolean upper)
{
  if (type == NUVASHALAUNCHER_CONTENT_DATAPACK)
    {
      switch (fmt)
        {
        case 4:  return upper ? "1.14.4" : "1.13";
        case 5:  return upper ? "1.16.1" : "1.15";
        case 6:  return upper ? "1.16.5" : "1.16.2";
        case 7:  return upper ? "1.17.1" : "1.17";
        case 8:  return upper ? "1.18.1" : "1.18";
        case 9:  return "1.18.2";
        case 10: return upper ? "1.19.3" : "1.19";
        case 12: return "1.19.4";
        case 15: return upper ? "1.20.1" : "1.20";
        case 18: return "1.20.2";
        case 26: return upper ? "1.20.4" : "1.20.3";
        case 41: return upper ? "1.20.6" : "1.20.5";
        case 48: return upper ? "1.21.1" : "1.21";
        case 57: return upper ? "1.21.3" : "1.21.2";
        case 61: return "1.21.4";
        case 71: return "1.21.5";
        default: return NULL;
        }
    }

  switch (fmt)
    {
    case 1:  return upper ? "1.8.9" : "1.6.1";
    case 2:  return upper ? "1.10.2" : "1.9";
    case 3:  return upper ? "1.12.2" : "1.11";
    case 4:  return upper ? "1.14.4" : "1.13";
    case 5:  return upper ? "1.16.1" : "1.15";
    case 6:  return upper ? "1.16.5" : "1.16.2";
    case 7:  return upper ? "1.17.1" : "1.17";
    case 8:  return upper ? "1.18.2" : "1.18";
    case 9:  return upper ? "1.19.2" : "1.19";
    case 12: return "1.19.3";
    case 13: return "1.19.4";
    case 15: return upper ? "1.20.1" : "1.20";
    case 18: return "1.20.2";
    case 22: return upper ? "1.20.4" : "1.20.3";
    case 32: return upper ? "1.20.6" : "1.20.5";
    case 34: return upper ? "1.21.1" : "1.21";
    case 42: return upper ? "1.21.3" : "1.21.2";
    case 46: return "1.21.4";
    case 55: return "1.21.5";
    default: return NULL;
    }
}

static gint
read_pack_format_int (JsonNode *node)
{
  if (node == NULL)
    return 0;
  if (JSON_NODE_HOLDS_VALUE (node) && json_node_get_value_type (node) == G_TYPE_INT64)
    return (gint) json_node_get_int (node);
  if (JSON_NODE_HOLDS_ARRAY (node) && json_array_get_length (json_node_get_array (node)) > 0)
    {
      JsonNode *first = json_array_get_element (json_node_get_array (node), 0);
      if (first != NULL && JSON_NODE_HOLDS_VALUE (first) &&
          json_node_get_value_type (first) == G_TYPE_INT64)
        return (gint) json_node_get_int (first);
    }
  return 0;
}

static void
apply_pack_mcmeta_object (NuvashaLauncherContentFile *file,
                          NuvashaLauncherContentType  type,
                          JsonObject                 *pack)
{
  if (pack == NULL)
    return;

  JsonNode *description = json_object_get_member (pack, "description");
  if (description != NULL)
    {
      char *parsed = extract_pack_description (description);
      if (parsed != NULL)
        {
          g_free (file->description);
          file->description = parsed;
        }
    }

  gint min_fmt = 0;
  gint max_fmt = 0;
  gint base_fmt = read_pack_format_int (json_object_get_member (pack, "pack_format"));
  min_fmt = max_fmt = base_fmt;

  JsonNode *sup = json_object_get_member (pack, "supported_formats");
  if (sup != NULL)
    {
      if (JSON_NODE_HOLDS_VALUE (sup) && json_node_get_value_type (sup) == G_TYPE_INT64)
        min_fmt = max_fmt = (gint) json_node_get_int (sup);
      else if (JSON_NODE_HOLDS_ARRAY (sup) && json_array_get_length (json_node_get_array (sup)) >= 2)
        {
          JsonArray *arr = json_node_get_array (sup);
          min_fmt = read_pack_format_int (json_array_get_element (arr, 0));
          max_fmt = read_pack_format_int (json_array_get_element (arr, 1));
        }
      else if (JSON_NODE_HOLDS_OBJECT (sup))
        {
          JsonObject *so = json_node_get_object (sup);
          gint lo = read_pack_format_int (json_object_get_member (so, "min_inclusive"));
          gint hi = read_pack_format_int (json_object_get_member (so, "max_inclusive"));
          if (lo > 0)
            min_fmt = lo;
          if (hi > 0)
            max_fmt = hi;
        }
    }

  gint mf = read_pack_format_int (json_object_get_member (pack, "min_format"));
  gint xf = read_pack_format_int (json_object_get_member (pack, "max_format"));
  if (mf > 0)
    min_fmt = mf;
  if (xf > 0)
    max_fmt = xf;

  if (min_fmt > 0 && (file->version_name == NULL || file->version_name[0] == '\0'))
    {
      if (max_fmt < min_fmt)
        max_fmt = min_fmt;
      const char *lo_mc = pack_format_mc_version (type, min_fmt, FALSE);
      const char *hi_mc = pack_format_mc_version (type, max_fmt, TRUE);
      g_free (file->version_name);
      if (lo_mc != NULL && hi_mc != NULL)
        {
          if (g_strcmp0 (lo_mc, hi_mc) == 0)
            file->version_name = g_strdup_printf ("MC %s (format %d)", lo_mc, min_fmt);
          else if (min_fmt == max_fmt)
            file->version_name = g_strdup_printf ("MC %s–%s (format %d)", lo_mc, hi_mc, min_fmt);
          else
            file->version_name = g_strdup_printf ("MC %s–%s (format %d–%d)", lo_mc, hi_mc, min_fmt, max_fmt);
        }
      else if (min_fmt == max_fmt)
        file->version_name = g_strdup_printf ("Format %d", min_fmt);
      else
        file->version_name = g_strdup_printf ("Format %d–%d", min_fmt, max_fmt);
    }
}

static void
apply_resource_metadata (NuvashaLauncherContentFile *file, NuvashaLauncherContentType type)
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
              if (pack != NULL && JSON_NODE_HOLDS_OBJECT (pack))
                apply_pack_mcmeta_object (file, type, json_node_get_object (pack));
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
          if (pack != NULL && JSON_NODE_HOLDS_OBJECT (pack))
            apply_pack_mcmeta_object (file, type, json_node_get_object (pack));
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
  else
    g_ptr_array_set_size (file->provided_ids, 0);
  if (file->required_dependencies == NULL)
    file->required_dependencies = g_ptr_array_new_with_free_func (g_free);
  else if (type == NUVASHALAUNCHER_CONTENT_MOD)
    g_ptr_array_set_size (file->required_dependencies, 0);
  if (file->optional_dependencies == NULL)
    file->optional_dependencies = g_ptr_array_new_with_free_func (g_free);
  else if (type == NUVASHALAUNCHER_CONTENT_MOD)
    g_ptr_array_set_size (file->optional_dependencies, 0);
  if (file->incompatible_dependencies == NULL)
    file->incompatible_dependencies = g_ptr_array_new_with_free_func (g_free);
  else if (type == NUVASHALAUNCHER_CONTENT_MOD)
    g_ptr_array_set_size (file->incompatible_dependencies, 0);
  if (type == NUVASHALAUNCHER_CONTENT_RESOURCE_PACK ||
      type == NUVASHALAUNCHER_CONTENT_DATAPACK)
    {
      apply_resource_metadata (file, type);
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
    "META-INF/MANIFEST.MF",
    "META-INF/jarjar/metadata.json",
    "litemod.json",
  };
  GByteArray *results[G_N_ELEMENTS (mod_members)] = { NULL };
  char *icon_member = NULL;

  /* Single pass over archive headers to avoid re-scanning for MANIFEST.MF. */
  nuvashalauncher_content_read_archive_members (
    file->path, mod_members, G_N_ELEMENTS (mod_members), FALSE, results);

  if (results[0] != NULL)
    apply_local_json (file, "fabric.mod.json", results[0]->data, results[0]->len,
                      &icon_member);
  else if (results[1] != NULL)
    apply_local_json (file, "quilt.mod.json", results[1]->data, results[1]->len,
                      &icon_member);
  else if (results[2] != NULL)
    apply_local_toml (file, results[2]->data, results[2]->len, results[5], &icon_member);
  else if (results[3] != NULL)
    apply_local_toml (file, results[3]->data, results[3]->len, results[5], &icon_member);
  else if (results[4] != NULL)
    apply_local_mcmod (file, results[4]->data, results[4]->len, &icon_member);
  else if (results[7] != NULL)
    apply_local_litemod (file, results[7]->data, results[7]->len);

  if (results[6] != NULL)
    {
      g_autoptr (JsonParser) parser = json_parser_new ();
      if (json_parser_load_from_data (parser, (const char *) results[6]->data,
                                      results[6]->len, NULL))
        {
          JsonNode *root = json_parser_get_root (parser);
          if (root != NULL && JSON_NODE_HOLDS_OBJECT (root))
            read_declared_jars (file, json_node_get_object (root), "path");
        }
    }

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
  if (file->local_metadata && file->version_name != NULL && *file->version_name != '\0')
    {
      g_free (file->local_version);
      file->local_version = g_strdup (file->version_name);
    }
}

static gboolean
parse_version_tuple (const char *str, guint64 parts[4], guint *out_count)
{
  if (str == NULL)
    return FALSE;
  while (*str == ' ' || *str == '\t' || *str == 'v' || *str == 'V')
    str++;
  /* Skip common MC prefixes like "mc1.20.1-" when a numeric version follows. */
  if ((str[0] == 'm' || str[0] == 'M') && (str[1] == 'c' || str[1] == 'C'))
    {
      const char *dash = strchr (str, '-');
      if (dash != NULL && g_ascii_isdigit (dash[1]))
        str = dash + 1;
    }
  const char *p = str;
  while (*p != '\0' && !g_ascii_isdigit (*p))
    {
      if (*p == '$' || *p == '{')
        return FALSE;
      p++;
    }
  if (!g_ascii_isdigit (*p))
    return FALSE;

  guint count = 0;
  memset (parts, 0, sizeof (guint64) * 4);
  while (count < 4 && g_ascii_isdigit (*p))
    {
      char *end = NULL;
      parts[count++] = g_ascii_strtoull (p, &end, 10);
      p = end;
      if (*p == '.')
        p++;
      else
        break;
    }
  if (out_count != NULL)
    *out_count = count;
  return count > 0;
}

static int
compare_version_tuples (const guint64 a[4], const guint64 b[4])
{
  for (guint i = 0; i < 4; i++)
    {
      if (a[i] < b[i])
        return -1;
      if (a[i] > b[i])
        return 1;
    }
  return 0;
}

static gboolean
match_single_clause (const guint64 ver[4], const char *clause)
{
  while (*clause == ' ' || *clause == '\t')
    clause++;
  if (*clause == '\0' || g_strcmp0 (clause, "*") == 0)
    return TRUE;

  /* Maven range: [min,max), (min,max], [exact], etc. */
  if (*clause == '[' || *clause == '(')
    {
      gsize len = strlen (clause);
      while (len > 0 && (clause[len - 1] == ' ' || clause[len - 1] == '\t'))
        len--;
      if (len < 2 || (clause[len - 1] != ']' && clause[len - 1] != ')'))
        return TRUE;
      gboolean min_inc = clause[0] == '[';
      gboolean max_inc = clause[len - 1] == ']';
      g_autofree char *inner = g_strndup (clause + 1, len - 2);
      char *comma = strchr (inner, ',');
      if (comma == NULL)
        {
          guint64 target[4];
          if (!parse_version_tuple (inner, target, NULL))
            return TRUE;
          return compare_version_tuples (ver, target) == 0;
        }
      *comma = '\0';
      const char *min_s = inner;
      const char *max_s = comma + 1;
      guint64 bound[4];
      if (parse_version_tuple (min_s, bound, NULL))
        {
          int cmp = compare_version_tuples (ver, bound);
          if (min_inc ? (cmp < 0) : (cmp <= 0))
            return FALSE;
        }
      if (parse_version_tuple (max_s, bound, NULL))
        {
          int cmp = compare_version_tuples (ver, bound);
          if (max_inc ? (cmp > 0) : (cmp >= 0))
            return FALSE;
        }
      return TRUE;
    }

  /* Semver / Fabric operators: >=, <=, >, <, =, ^, ~, or bare version/wildcard. */
  guint64 target[4];
  guint tcount = 0;
  if (g_str_has_prefix (clause, ">="))
    return !parse_version_tuple (clause + 2, target, NULL) ||
           compare_version_tuples (ver, target) >= 0;
  if (g_str_has_prefix (clause, "<="))
    return !parse_version_tuple (clause + 2, target, NULL) ||
           compare_version_tuples (ver, target) <= 0;
  if (clause[0] == '>')
    return !parse_version_tuple (clause + 1, target, NULL) ||
           compare_version_tuples (ver, target) > 0;
  if (clause[0] == '<')
    return !parse_version_tuple (clause + 1, target, NULL) ||
           compare_version_tuples (ver, target) < 0;
  if (clause[0] == '=')
    return !parse_version_tuple (clause + 1, target, NULL) ||
           compare_version_tuples (ver, target) == 0;
  if (clause[0] == '^')
    {
      if (!parse_version_tuple (clause + 1, target, NULL))
        return TRUE;
      if (compare_version_tuples (ver, target) < 0)
        return FALSE;
      return ver[0] == target[0];
    }
  if (clause[0] == '~')
    {
      if (!parse_version_tuple (clause + 1, target, &tcount))
        return TRUE;
      if (compare_version_tuples (ver, target) < 0)
        return FALSE;
      return tcount >= 2 ? (ver[0] == target[0] && ver[1] == target[1])
                         : (ver[0] == target[0]);
    }
  if (strchr (clause, 'x') != NULL || strchr (clause, 'X') != NULL ||
      strchr (clause, '*') != NULL)
    {
      if (!parse_version_tuple (clause, target, &tcount))
        return TRUE;
      for (guint i = 0; i < tcount; i++)
        if (ver[i] != target[i])
          return FALSE;
      return TRUE;
    }
  if (!parse_version_tuple (clause, target, &tcount))
    return TRUE;
  for (guint i = 0; i < tcount; i++)
    if (ver[i] != target[i])
      return FALSE;
  return TRUE;
}

gboolean
nuvashalauncher_content_version_satisfies (const char *version, const char *range)
{
  if (range == NULL || *range == '\0' || g_strcmp0 (range, "*") == 0)
    return TRUE;

  guint64 ver[4];
  if (!parse_version_tuple (version, ver, NULL))
    return TRUE; /* Conservatively allow unparseable/placeholder versions. */

  g_auto (GStrv) or_parts = g_strsplit (range, "||", -1);
  for (guint i = 0; or_parts[i] != NULL; i++)
    {
      g_autofree char *part = g_strstrip (g_strdup (or_parts[i]));
      if (*part == '\0')
        continue;
      /* Maven range with comma may contain spaces; don't split inside brackets. */
      if (part[0] == '[' || part[0] == '(')
        {
          if (match_single_clause (ver, part))
            return TRUE;
          continue;
        }
      g_auto (GStrv) and_parts = g_strsplit_set (part, " \t", -1);
      gboolean all_ok = TRUE;
      for (guint j = 0; and_parts[j] != NULL; j++)
        {
          if (*and_parts[j] == '\0')
            continue;
          if (!match_single_clause (ver, and_parts[j]))
            {
              all_ok = FALSE;
              break;
            }
        }
      if (all_ok)
        return TRUE;
    }
  return FALSE;
}
