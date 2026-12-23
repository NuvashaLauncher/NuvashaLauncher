/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* CurseForge modpack manifest.json parsing and zip detection. */

#include "modpack-curseforge.h"

#include "modpack.h"

#include <archive.h>
#include <archive_entry.h>
#include <json-glib/json-glib.h>
#include <string.h>

#define MAX_MANIFEST_BYTES (4 * 1024 * 1024)

void
nuvashalauncher_cf_modpack_free (NuvashaLauncherCfModpack *pack)
{
  if (pack == NULL)
    return;
  g_free (pack->name);
  g_free (pack->version);
  g_free (pack->author);
  g_free (pack->minecraft_version);
  g_free (pack->loader_version);
  g_free (pack->overrides_dir);
  g_clear_pointer (&pack->files, g_ptr_array_unref);
  g_free (pack);
}

static const char *
opt_str (JsonObject *obj, const char *member)
{
  if (obj == NULL || !json_object_has_member (obj, member))
    return NULL;
  JsonNode *n = json_object_get_member (obj, member);
  if (n == NULL || !JSON_NODE_HOLDS_VALUE (n) || json_node_get_value_type (n) != G_TYPE_STRING)
    return NULL;
  const char *s = json_node_get_string (n);
  return (s != NULL && s[0] != '\0') ? s : NULL;
}

NuvashaLauncherCfModpack *
nuvashalauncher_cf_modpack_parse_manifest (const char *json, gssize length, GError **error)
{
  g_return_val_if_fail (json != NULL, NULL);
  g_return_val_if_fail (error == NULL || *error == NULL, NULL);

  g_autoptr (JsonParser) parser = json_parser_new ();
  if (!json_parser_load_from_data (parser, json, length, error))
    return NULL;

  JsonNode *root = json_parser_get_root (parser);
  if (root == NULL || !JSON_NODE_HOLDS_OBJECT (root))
    {
      g_set_error_literal (error, NUVASHALAUNCHER_MODPACK_ERROR,
                           NUVASHALAUNCHER_MODPACK_ERROR_FORMAT,
                           "CurseForge manifest.json must be a JSON object");
      return NULL;
    }

  JsonObject *obj = json_node_get_object (root);
  const char *mtype = opt_str (obj, "manifestType");
  if (g_strcmp0 (mtype, "minecraftModpack") != 0)
    {
      g_set_error_literal (error, NUVASHALAUNCHER_MODPACK_ERROR,
                           NUVASHALAUNCHER_MODPACK_ERROR_FORMAT,
                           "manifest.json is not a CurseForge minecraftModpack");
      return NULL;
    }

  g_autoptr (NuvashaLauncherCfModpack) pack = g_new0 (NuvashaLauncherCfModpack, 1);
  pack->name = g_strdup (opt_str (obj, "name"));
  pack->version = g_strdup (opt_str (obj, "version"));
  pack->author = g_strdup (opt_str (obj, "author"));
  const char *ov = opt_str (obj, "overrides");
  pack->overrides_dir = g_strdup (ov != NULL ? ov : "overrides");
  pack->loader = NUVASHALAUNCHER_LOADER_VANILLA;
  pack->files = g_ptr_array_new_with_free_func (g_free);

  if (json_object_has_member (obj, "minecraft"))
    {
      JsonNode *mn = json_object_get_member (obj, "minecraft");
      if (mn != NULL && JSON_NODE_HOLDS_OBJECT (mn))
        {
          JsonObject *mc = json_node_get_object (mn);
          pack->minecraft_version = g_strdup (opt_str (mc, "version"));

          if (json_object_has_member (mc, "modLoaders"))
            {
              JsonNode *ln = json_object_get_member (mc, "modLoaders");
              if (ln != NULL && JSON_NODE_HOLDS_ARRAY (ln))
                {
                  JsonArray *la = json_node_get_array (ln);
                  for (guint i = 0; i < json_array_get_length (la); i++)
                    {
                      JsonNode *elem = json_array_get_element (la, i);
                      if (elem == NULL || !JSON_NODE_HOLDS_OBJECT (elem))
                        continue;
                      const char *id = opt_str (json_node_get_object (elem), "id");
                      if (id == NULL)
                        continue;
                      if (g_str_has_prefix (id, "forge-"))
                        {
                          pack->loader = NUVASHALAUNCHER_LOADER_FORGE;
                          g_free (pack->loader_version);
                          pack->loader_version = g_strdup (id + 6);
                        }
                      else if (g_str_has_prefix (id, "fabric-"))
                        {
                          pack->loader = NUVASHALAUNCHER_LOADER_FABRIC;
                          g_free (pack->loader_version);
                          pack->loader_version = g_strdup (id + 7);
                        }
                      else if (g_str_has_prefix (id, "quilt-"))
                        {
                          pack->loader = NUVASHALAUNCHER_LOADER_QUILT;
                          g_free (pack->loader_version);
                          pack->loader_version = g_strdup (id + 6);
                        }
                      else if (g_str_has_prefix (id, "neoforge-"))
                        {
                          pack->loader = NUVASHALAUNCHER_LOADER_NEOFORGE;
                          g_free (pack->loader_version);
                          pack->loader_version = g_strdup (id + 9);
                        }
                    }
                }
            }
        }
    }

  if (pack->minecraft_version == NULL)
    {
      g_set_error_literal (error, NUVASHALAUNCHER_MODPACK_ERROR,
                           NUVASHALAUNCHER_MODPACK_ERROR_LOADER,
                           "CurseForge manifest.json is missing minecraft.version");
      return NULL;
    }

  if (json_object_has_member (obj, "files"))
    {
      JsonNode *fn = json_object_get_member (obj, "files");
      if (fn != NULL && JSON_NODE_HOLDS_ARRAY (fn))
        {
          JsonArray *fa = json_node_get_array (fn);
          for (guint i = 0; i < json_array_get_length (fa); i++)
            {
              JsonNode *elem = json_array_get_element (fa, i);
              if (elem == NULL || !JSON_NODE_HOLDS_OBJECT (elem))
                continue;
              JsonObject *fo = json_node_get_object (elem);
              gint64 pid = json_object_get_int_member_with_default (fo, "projectID", 0);
              gint64 fid = json_object_get_int_member_with_default (fo, "fileID", 0);
              gboolean req = json_object_get_boolean_member_with_default (fo, "required", TRUE);
              if (pid > 0 && fid > 0)
                {
                  NuvashaLauncherCfModpackFile *f = g_new0 (NuvashaLauncherCfModpackFile, 1);
                  f->project_id = (guint) pid;
                  f->file_id = (guint) fid;
                  f->required = req;
                  g_ptr_array_add (pack->files, f);
                }
            }
        }
    }

  return g_steal_pointer (&pack);
}

static char *
read_manifest_from_zip (const char *zip_path)
{
  struct archive *a = archive_read_new ();
  struct archive_entry *entry = NULL;
  char *result = NULL;

  archive_read_support_format_zip (a);
  if (archive_read_open_filename (a, zip_path, 16384) != ARCHIVE_OK)
    {
      archive_read_free (a);
      return NULL;
    }

  while (archive_read_next_header (a, &entry) == ARCHIVE_OK)
    {
      const char *p = archive_entry_pathname (entry);
      if (p == NULL)
        continue;
      while (*p == '/')
        p++;
      if (g_str_equal (p, "manifest.json"))
        {
          g_autoptr (GByteArray) buf = g_byte_array_new ();
          guint8 chunk[8192];
          la_ssize_t n;
          while ((n = archive_read_data (a, chunk, sizeof (chunk))) > 0)
            {
              if (buf->len + (gsize) n > MAX_MANIFEST_BYTES)
                break;
              g_byte_array_append (buf, chunk, (guint) n);
            }
          if (n == 0)
            {
              guint8 nul = 0;
              g_byte_array_append (buf, &nul, 1);
              result = (char *) g_byte_array_free (g_steal_pointer (&buf), FALSE);
            }
          break;
        }
    }

  archive_read_free (a);
  return result;
}

gboolean
nuvashalauncher_modpack_is_curseforge_zip (const char *zip_path)
{
  if (zip_path == NULL || zip_path[0] == '\0')
    return FALSE;

  g_autofree char *manifest = read_manifest_from_zip (zip_path);
  if (manifest == NULL)
    return FALSE;

  g_autoptr (NuvashaLauncherCfModpack) pack =
    nuvashalauncher_cf_modpack_parse_manifest (manifest, -1, NULL);
  return pack != NULL;
}

NuvashaLauncherCfModpack *
nuvashalauncher_cf_modpack_read_zip (const char *zip_path, GError **error)
{
  g_return_val_if_fail (zip_path != NULL, NULL);
  g_return_val_if_fail (error == NULL || *error == NULL, NULL);

  g_autofree char *manifest = read_manifest_from_zip (zip_path);
  if (manifest == NULL)
    {
      g_set_error_literal (error, NUVASHALAUNCHER_MODPACK_ERROR,
                           NUVASHALAUNCHER_MODPACK_ERROR_FORMAT,
                           "archive does not contain manifest.json");
      return NULL;
    }

  return nuvashalauncher_cf_modpack_parse_manifest (manifest, -1, error);
}
