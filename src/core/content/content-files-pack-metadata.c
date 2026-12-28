/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#define _POSIX_C_SOURCE 200809L

/* Local pack.mcmeta metadata extraction for resource packs and datapacks. */

#include "content-files.h"
#include "content-files-private.h"
#include "util/fs.h"
#include "util/json.h"

#include <json-glib/json-glib.h>
#include <string.h>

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
  /* Zero means no matching format. A missing last version denotes one release. */
  static const struct {
    gint resource, data;
    const char *first, *last;
  } ranges[] = {
    {  1,  0, "1.6.1", "1.8.9" },
    {  2,  0, "1.9", "1.10.2" },
    {  3,  0, "1.11", "1.12.2" },
    {  4,  4, "1.13", "1.14.4" },
    {  5,  5, "1.15", "1.16.1" },
    {  6,  6, "1.16.2", "1.16.5" },
    {  7,  7, "1.17", "1.17.1" },
    {  0,  8, "1.18", "1.18.1" },
    {  8,  0, "1.18", "1.18.2" },
    {  0,  9, "1.18.2", NULL },
    {  0, 10, "1.19", "1.19.3" },
    {  9,  0, "1.19", "1.19.2" },
    { 12,  0, "1.19.3", NULL },
    { 13, 12, "1.19.4", NULL },
    { 15, 15, "1.20", "1.20.1" },
    { 18, 18, "1.20.2", NULL },
    { 22, 26, "1.20.3", "1.20.4" },
    { 32, 41, "1.20.5", "1.20.6" },
    { 34, 48, "1.21", "1.21.1" },
    { 42, 57, "1.21.2", "1.21.3" },
    { 46, 61, "1.21.4", NULL },
    { 55, 71, "1.21.5", NULL },
  };

  if (fmt <= 0)
    return NULL;
  for (guint i = 0; i < G_N_ELEMENTS (ranges); i++)
    {
      gint format = type == NUVASHALAUNCHER_CONTENT_DATAPACK ? ranges[i].data : ranges[i].resource;
      if (format == fmt)
        return upper && ranges[i].last != NULL ? ranges[i].last : ranges[i].first;
    }
  return NULL;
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
pack_format_range (JsonObject *pack, gint *minimum, gint *maximum)
{
  gint base_fmt = read_pack_format_int (json_object_get_member (pack, "pack_format"));
  gint min_fmt = base_fmt, max_fmt = base_fmt;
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
  *minimum = min_fmt;
  *maximum = max_fmt;
}

static void
apply_pack_mcmeta (NuvashaLauncherContentFile *file, NuvashaLauncherContentType type,
                   const char *contents, gsize length)
{
  g_autoptr (JsonNode) root = nuvashalauncher_json_parse_root (contents, (gssize) length, NULL);
  JsonObject *pack = nuvashalauncher_json_object_get_object (nuvashalauncher_json_object_of (root), "pack");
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

  gint min_fmt, max_fmt;
  pack_format_range (pack, &min_fmt, &max_fmt);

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

void
nuvashalauncher_content_apply_pack_metadata (NuvashaLauncherContentFile *file, NuvashaLauncherContentType type)
{
  if (file->path != NULL && g_file_test (file->path, G_FILE_TEST_IS_DIR))
    {
      g_autofree char *mcmeta_path = g_build_filename (file->path, NUVASHALAUNCHER_PACK_METADATA_FILE, NULL);
      g_autofree char *pack_png = g_build_filename (file->path, "pack.png", NULL);
      g_autofree char *contents = NULL;
      gsize length = 0;

      if (nuvashalauncher_fs_get_contents_within (mcmeta_path, MAX_LOCAL_ARCHIVE_MEMBER_SIZE,
                                                 &contents, &length, NULL))
        apply_pack_mcmeta (file, type, contents, length);

      if (g_file_test (pack_png, G_FILE_TEST_IS_REGULAR))
        {
          g_free (file->local_icon_path);
          file->local_icon_path = g_steal_pointer (&pack_png);
        }

      file->local_metadata = TRUE;
      return;
    }

  static const char * const members[] = { NUVASHALAUNCHER_PACK_METADATA_FILE, "pack.png" };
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
    apply_pack_mcmeta (file, type, (const char *) metadata->data, metadata->len);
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
