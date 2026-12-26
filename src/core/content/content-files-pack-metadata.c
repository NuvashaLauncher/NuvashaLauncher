/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#define _POSIX_C_SOURCE 200809L

/* Local pack.mcmeta metadata extraction for resource packs and datapacks. */

#include "content-files.h"
#include "content-files-private.h"
#include "util/json.h"

#include <glib/gstdio.h>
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

void
nuvashalauncher_content_apply_pack_metadata (NuvashaLauncherContentFile *file, NuvashaLauncherContentType type)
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
