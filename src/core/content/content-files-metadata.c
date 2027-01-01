/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#define _POSIX_C_SOURCE 200809L

/* Local metadata extraction for installed content. Directory scanning and
 * hashing remain in content-files.c. */

#include "content-files.h"
#include "content-files-private.h"
#include "util/task.h"
#include "util/fs.h"

#include "util/archive-reader.h"
#include <archive_entry.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <unistd.h>

#define MAX_LOCAL_ICON_SIZE (16 * 1024 * 1024)
#define MAX_LOCAL_BUNDLED_JAR_SIZE (64 * 1024 * 1024)
#define MAX_LOCAL_BUNDLED_JAR_DEPTH 5
#define MAX_BUNDLED_BYTES (256 * 1024 * 1024)
#define MAX_LOCAL_ARCHIVE_ENTRIES 65536
#include <json-glib/json-glib.h>
#include "util/json.h"
#include <string.h>

#define json_string_member(obj, name) nuvashalauncher_json_object_dup_string ((obj), (name))
#define json_object_member(obj, name) nuvashalauncher_json_object_get_object ((obj), (name))

typedef enum {
  MOD_FABRIC, MOD_QUILT, MOD_FORGE, MOD_NEOFORGE,
  MOD_MCMOD, MOD_MANIFEST, MOD_JARJAR, MOD_LITEMOD,
} ModMember;

static const char * const mod_members[] = {
  [MOD_FABRIC] = "fabric.mod.json",
  [MOD_QUILT] = "quilt.mod.json",
  [MOD_FORGE] = "META-INF/mods.toml",
  [MOD_NEOFORGE] = "META-INF/neoforge.mods.toml",
  [MOD_MCMOD] = "mcmod.info",
  [MOD_MANIFEST] = "META-INF/MANIFEST.MF",
  [MOD_JARJAR] = "META-INF/jarjar/metadata.json",
  [MOD_LITEMOD] = "litemod.json",
};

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

gboolean
nuvashalauncher_content_is_builtin_mod_dependency (const char *name)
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

void
nuvashalauncher_content_add_dependency_with_range (GPtrArray *dependencies, const char *id, const char *range)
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
      if (nuvashalauncher_content_is_builtin_mod_dependency (name))
        continue;
      JsonNode *val = json_object_get_member (object, name);
      if (val != NULL && JSON_NODE_HOLDS_VALUE (val) &&
          json_node_get_value_type (val) == G_TYPE_STRING)
        nuvashalauncher_content_add_dependency_with_range (dependencies, name, json_node_get_string (val));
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
          nuvashalauncher_content_add_dependency_with_range (dependencies, name, joined->len > 0 ? joined->str : NULL);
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
        if (!nuvashalauncher_content_is_builtin_mod_dependency (value))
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

static gsize
pending_member_index (const char *name, const char *const *members,
                      GByteArray **results, gsize count)
{
  if (name)
    for (gsize i = 0; i < count; i++)
      if (!results[i] && g_strcmp0 (name, members[i]) == 0)
        return i;
  return count;
}

void
nuvashalauncher_content_read_archive_members (const char *path,
                                              const char * const *members,
                                              gsize count,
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
  if (archive_read_open_fd (archive, fd, NUVASHALAUNCHER_ARCHIVE_BLOCK_SIZE) != ARCHIVE_OK)
    {
      archive_read_free (archive);
      close (fd);
      return;
    }

  while (remaining > 0 &&
         ((status = archive_read_next_header (archive, &header)) == ARCHIVE_OK ||
          status == ARCHIVE_WARN))
    {
      if (++entries > MAX_LOCAL_ARCHIVE_ENTRIES)
        break;
      const char *name = archive_entry_pathname (header);
      gsize index = archive_entry_filetype (header) == AE_IFREG
        ? pending_member_index (name, members, out_results, count) : count;
      if (index == count)
        archive_read_data_skip (archive);
      else if (archive_entry_bytes (archive, header, &out_results[index]))
        remaining--;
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
nuvashalauncher_content_local_provided_ids_from_json (JsonObject *object, GPtrArray *provided_ids)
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

static void
collect_jar_paths (JsonObject *object, const char *path_key, GPtrArray *paths)
{
  JsonArray *arr = nuvashalauncher_json_object_get_array (object, "jars");
  if (arr == NULL)
    return;
  for (guint i = 0; i < json_array_get_length (arr) && paths->len < 128; i++)
    {
      JsonObject *item = nuvashalauncher_json_object_of (json_array_get_element (arr, i));
      g_autofree char *path = json_string_member (item, path_key);
      if (path && g_str_has_suffix (path, ".jar"))
        g_ptr_array_add (paths, g_steal_pointer (&path));
    }
}

static JsonObject *
parse_mod_object (GByteArray *bytes)
{
  if (bytes == NULL || bytes->len == 0)
    return NULL;
  g_autoptr (JsonNode) root =
    nuvashalauncher_json_parse_root ((const char *) bytes->data, bytes->len, NULL);
  JsonObject *object = nuvashalauncher_json_object_of (root);
  return object != NULL ? json_object_ref (object) : NULL;
}

static void
read_bundle_metadata (GByteArray *bytes, gboolean fabric, gboolean jarjar,
                      GPtrArray *ids, GPtrArray *nested_paths)
{
  if (!fabric && !jarjar)
    {
      g_autofree char *contents = g_strndup ((const char *) bytes->data, bytes->len);
      g_autofree char *id = nuvashalauncher_content_toml_string (contents, "modId");
      if (id && *id)
        g_ptr_array_add (ids, g_steal_pointer (&id));
      return;
    }

  g_autoptr (JsonObject) object = parse_mod_object (bytes);
  if (object == NULL)
    return;
  const char *id = nuvashalauncher_json_nonempty_string (object, "id");
  if (fabric && id != NULL)
    {
      g_ptr_array_add (ids, g_strdup (id));
      nuvashalauncher_content_local_provided_ids_from_json (object, ids);
    }
  if (nested_paths != NULL)
    collect_jar_paths (object, fabric ? "file" : "path", nested_paths);
}

static void
read_bundled_ids (GByteArray *jar, NuvashaLauncherContentFile *file, guint depth);

static void
read_nested_member (struct archive *archive, struct archive_entry *header,
                    NuvashaLauncherContentFile *file, guint depth)
{
  g_autoptr (GByteArray) bytes = NULL;
  la_int64_t size = archive_entry_size (header);
  if (!archive_entry_size_is_set (header) || size < 0 ||
      (guint64) size > MAX_BUNDLED_BYTES - file->bundled_bytes)
    {
      file->scan_incomplete = TRUE;
      return;
    }
  /* Account for attempted reads even when decompression fails. */
  file->bundled_bytes += size;
  if (!archive_entry_bytes (archive, header, &bytes) || bytes->len != (guint64) size)
    {
      file->scan_incomplete = TRUE;
      return;
    }
  read_bundled_ids (bytes, file, depth);
}

static void
read_bundled_ids (GByteArray *jar, NuvashaLauncherContentFile *file, guint depth)
{
  g_autoptr (GPtrArray) paths = g_ptr_array_new_with_free_func (g_free);
  gboolean recurse = depth < MAX_LOCAL_BUNDLED_JAR_DEPTH;
  gboolean found_meta = FALSE;

  /* A nested JAR can precede the metadata declaring it. Reopen only if needed. */
  for (guint pass = 0; pass < 2; pass++)
    {
      struct archive *archive = archive_read_new ();
      struct archive_entry *header;
      archive_read_support_format_zip (archive);
      if (archive_read_open_memory (archive, jar->data, jar->len) == ARCHIVE_OK)
        for (guint i = 0; i < MAX_LOCAL_ARCHIVE_ENTRIES &&
             archive_read_next_header (archive, &header) == ARCHIVE_OK; i++)
          {
            const char *name = archive_entry_pathname (header);
            if (name == NULL)
              continue;
            g_autoptr (GByteArray) bytes = NULL;
            if (pass == 1)
              {
                guint index;
                if (g_ptr_array_find_with_equal_func (paths, name, g_str_equal, &index))
                  {
                    read_nested_member (archive, header, file, depth + 1);
                    g_ptr_array_remove_index_fast (paths, index);
                  }
                continue;
              }

            gboolean jarjar = g_str_equal (name, mod_members[MOD_JARJAR]);
            gboolean fabric = g_str_equal (name, mod_members[MOD_FABRIC]);
            if (!jarjar)
              {
                if (found_meta || (!fabric && !g_str_equal (name, mod_members[MOD_FORGE]) &&
                                   !g_str_equal (name, mod_members[MOD_NEOFORGE])))
                  continue;
                found_meta = TRUE;
              }
            if (archive_entry_bytes (archive, header, &bytes) && bytes->len)
              read_bundle_metadata (bytes, fabric, jarjar, file->provided_ids, paths);
            else
              file->scan_incomplete = TRUE;
          }
      else
        file->scan_incomplete = TRUE;
      archive_read_free (archive);
      if (!recurse || paths->len == 0)
        break;
    }
  if (paths->len)
    file->scan_incomplete = TRUE;
}

static void
read_declared_jars (NuvashaLauncherContentFile *file, JsonObject *object, const char *path_key)
{
  g_autoptr (GPtrArray) paths = g_ptr_array_new_with_free_func (g_free);
  collect_jar_paths (object, path_key, paths);
  if (!paths->len)
    return;

  g_autofd int fd = open (file->path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
  if (fd < 0)
    {
      file->scan_incomplete = TRUE;
      return;
    }
  struct archive *archive = archive_read_new ();
  struct archive_entry *header;
  archive_read_support_format_zip (archive);
  if (archive_read_open_fd (archive, fd, NUVASHALAUNCHER_ARCHIVE_BLOCK_SIZE) == ARCHIVE_OK)
    for (guint i = 0; paths->len && i < MAX_LOCAL_ARCHIVE_ENTRIES &&
         archive_read_next_header (archive, &header) == ARCHIVE_OK; i++)
      {
        const char *name = archive_entry_pathname (header);
        guint index;
        if (name != NULL && g_ptr_array_find_with_equal_func (paths, name, g_str_equal, &index))
          {
            read_nested_member (archive, header, file, 1);
            g_ptr_array_remove_index_fast (paths, index);
          }
      }
  archive_read_free (archive);
  if (paths->len > 0)
    file->scan_incomplete = TRUE;
}

static void
append_author (GString *out, const char *name)
{
  if (!name || !*name)
    return;
  if (out->len)
    g_string_append (out, ", ");
  g_string_append (out, name);
}

char *
nuvashalauncher_content_json_authors_string (JsonObject *object, const char *member)
{
  JsonNode *node = json_object_get_member (object, member);
  if (node == NULL)
    return NULL;
  const char *single = nuvashalauncher_json_string_of (node);
  if (single)
    return g_strdup (single);

  g_autoptr (GString) out = g_string_new (NULL);
  if (JSON_NODE_HOLDS_ARRAY (node))
    {
      JsonArray *arr = json_node_get_array (node);
      for (guint i = 0; i < json_array_get_length (arr); i++)
        {
          JsonNode *item = json_array_get_element (arr, i);
          const char *name = nuvashalauncher_json_string_of (item);
          if (!name)
            name = nuvashalauncher_json_object_get_string (nuvashalauncher_json_object_of (item), "name");
          append_author (out, name);
        }
    }
  else if (JSON_NODE_HOLDS_OBJECT (node))
    {
      /* Quilt maps contributor names to roles. */
      g_autoptr (GList) members = json_object_get_members (json_node_get_object (node));
      for (GList *l = members; l; l = l->next)
        append_author (out, l->data);
    }
  return out->len ? g_string_free (g_steal_pointer (&out), FALSE) : NULL;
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
  return nuvashalauncher_content_json_authors_string (object, member);
}

static void
apply_contact (NuvashaLauncherContentFile *file, JsonObject *metadata)
{
  JsonObject *contact = json_object_member (metadata, "contact");
  if (contact == NULL)
    return;
  g_free (file->homepage);
  file->homepage = json_string_member (contact, "homepage");
  if (file->homepage == NULL)
    file->homepage = json_string_member (contact, "sources");
}

static void
apply_local_json (NuvashaLauncherContentFile *file, ModMember member,
                  GByteArray *bytes, char **icon_member)
{
  g_autoptr (JsonParser) parser = json_parser_new ();
  const guint8 *data = bytes->data;
  gsize length = bytes->len;
  if (!json_parser_load_from_data (parser, (const char *) data, length, NULL))
    {
      if (member == MOD_FABRIC)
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
  JsonObject *object = nuvashalauncher_json_object_of (json_parser_get_root (parser));
  if (object == NULL)
    return;
  if (member == MOD_QUILT)
    {
      object = json_object_member (object, "quilt_loader");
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
            g_free (file->description);
            file->description = description;
            g_free (file->authors);
            file->authors = nuvashalauncher_content_json_authors_string (metadata, "contributors");
            g_free (file->license);
            file->license = json_license_string (metadata, "license");
            apply_contact (file, metadata);
            g_free (*icon_member);
            *icon_member = json_icon_member (metadata);
          }
      }
      local_dependency_node (object, "depends", file->required_dependencies);
      nuvashalauncher_content_local_provided_ids_from_json (object, file->provided_ids);
      file->local_metadata = TRUE;
      return;
    }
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
  file->authors = nuvashalauncher_content_json_authors_string (object, "authors");
  g_free (file->license);
  file->license = nuvashalauncher_content_json_authors_string (object, "license");
  apply_contact (file, object);
  *icon_member = json_icon_member (object);
  local_dependency_node (object, "depends", file->required_dependencies);
  nuvashalauncher_content_local_provided_ids_from_json (object, file->provided_ids);
  read_declared_jars (file, object, "file");
  file->local_metadata = TRUE;
}


static void
prepare_metadata_list (GPtrArray **list, gboolean reset)
{
  if (*list == NULL)
    *list = g_ptr_array_new_with_free_func (g_free);
  else if (reset)
    g_ptr_array_set_size (*list, 0);
}

static char *
normalize_icon_member (char *member)
{
  if (!member || *member != '/')
    return member;
  const char *start = member + strspn (member, "/");
  char *normalized = *start ? g_strdup (start) : NULL;
  g_free (member);
  return normalized;
}

void
nuvashalauncher_content_apply_local_metadata (NuvashaLauncherContentFile *file, NuvashaLauncherContentType type)
{
  gboolean reset = type == NUVASHALAUNCHER_CONTENT_MOD;
  prepare_metadata_list (&file->provided_ids, TRUE);
  prepare_metadata_list (&file->required_dependencies, reset);
  prepare_metadata_list (&file->optional_dependencies, reset);
  prepare_metadata_list (&file->incompatible_dependencies, reset);

  if (type == NUVASHALAUNCHER_CONTENT_RESOURCE_PACK ||
      type == NUVASHALAUNCHER_CONTENT_DATAPACK)
    {
      nuvashalauncher_content_apply_pack_metadata (file, type);
      return;
    }
  if (type == NUVASHALAUNCHER_CONTENT_SHADER_PACK)
    {
      file->local_metadata = TRUE;
      return;
    }
  GByteArray *results[G_N_ELEMENTS (mod_members)] = { NULL };
  char *icon_member = NULL;

  /* Single pass over archive headers to avoid re-scanning for MANIFEST.MF. */
  nuvashalauncher_content_read_archive_members (
    file->path, mod_members, G_N_ELEMENTS (mod_members), results);

  GByteArray *toml = results[MOD_FORGE] != NULL ? results[MOD_FORGE] : results[MOD_NEOFORGE];
  if (results[MOD_FABRIC] != NULL)
    apply_local_json (file, MOD_FABRIC, results[MOD_FABRIC], &icon_member);
  else if (results[MOD_QUILT] != NULL)
    apply_local_json (file, MOD_QUILT, results[MOD_QUILT], &icon_member);
  else if (toml != NULL)
    nuvashalauncher_content_apply_toml (file, toml->data, toml->len, results[MOD_MANIFEST], &icon_member);
  else if (results[MOD_MCMOD] != NULL)
    nuvashalauncher_content_apply_mcmod (file, results[MOD_MCMOD]->data,
                                        results[MOD_MCMOD]->len, &icon_member);
  else if (results[MOD_LITEMOD] != NULL)
    nuvashalauncher_content_apply_litemod (file, results[MOD_LITEMOD]->data, results[MOD_LITEMOD]->len);

  g_autoptr (JsonObject) jarjar = parse_mod_object (results[MOD_JARJAR]);
  if (jarjar != NULL)
    read_declared_jars (file, jarjar, "path");

  for (gsize i = 0; i < G_N_ELEMENTS (results); i++)
    g_clear_pointer (&results[i], g_byte_array_unref);

  g_free (file->local_icon_member);
  file->local_icon_member = normalize_icon_member (icon_member);
  if (file->local_metadata && file->version_name != NULL && *file->version_name != '\0')
    {
      g_free (file->local_version);
      file->local_version = g_strdup (file->version_name);
    }
}
