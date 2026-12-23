/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* PrismLauncher / MultiMC .zip instance importer. */

#include "modpack-prism.h"

#include "modpack.h"
#include "util/fs.h"

#include <archive.h>
#include <archive_entry.h>
#include <json-glib/json-glib.h>
#include <string.h>

#define MAX_METADATA_BYTES (4 * 1024 * 1024)

static gboolean
path_is_safe_rel (const char *rel)
{
  if (rel == NULL || rel[0] == '\0' || rel[0] == '/' || strchr (rel, '\\') != NULL)
    return FALSE;

  g_auto (GStrv) parts = g_strsplit (rel, "/", -1);
  for (guint i = 0; parts[i] != NULL; i++)
    {
      if (parts[i][0] == '\0' || g_str_equal (parts[i], ".") || g_str_equal (parts[i], ".."))
        return FALSE;
    }
  return TRUE;
}

static char *
read_archive_entry_string (struct archive *a, gsize max_bytes)
{
  g_autoptr (GByteArray) buf = g_byte_array_new ();
  guint8 chunk[8192];
  la_ssize_t n;

  while ((n = archive_read_data (a, chunk, sizeof (chunk))) > 0)
    {
      if (buf->len + (gsize) n > max_bytes)
        return NULL;
      g_byte_array_append (buf, chunk, (guint) n);
    }

  if (n < 0)
    return NULL;

  guint8 nul = 0;
  g_byte_array_append (buf, &nul, 1);
  return (char *) g_byte_array_free (g_steal_pointer (&buf), FALSE);
}

/* Strips optional single top-level directory prefix from @entry_path if it
 * matches @prefix (which includes trailing '/'). Returns borrowed pointer. */
static const char *
strip_prefix (const char *entry_path, const char *prefix)
{
  if (entry_path == NULL)
    return NULL;
  while (*entry_path == '/')
    entry_path++;
  if (prefix != NULL && prefix[0] != '\0')
    {
      if (!g_str_has_prefix (entry_path, prefix))
        return NULL;
      entry_path += strlen (prefix);
    }
  return entry_path;
}

static gboolean
find_mmc_pack_prefix (const char *zip_path, char **out_prefix)
{
  struct archive *a = archive_read_new ();
  struct archive_entry *entry = NULL;
  gboolean found = FALSE;

  archive_read_support_format_zip (a);
  if (archive_read_open_filename (a, zip_path, 16384) != ARCHIVE_OK)
    {
      archive_read_free (a);
      return FALSE;
    }

  while (archive_read_next_header (a, &entry) == ARCHIVE_OK)
    {
      const char *p = archive_entry_pathname (entry);
      if (p == NULL)
        continue;
      while (*p == '/')
        p++;

      if (g_str_equal (p, "mmc-pack.json"))
        {
          if (out_prefix != NULL)
            *out_prefix = g_strdup ("");
          found = TRUE;
          break;
        }

      if (g_str_has_suffix (p, "/mmc-pack.json"))
        {
          const char *slash = strchr (p, '/');
          if (slash != NULL && g_str_equal (slash + 1, "mmc-pack.json"))
            {
              if (out_prefix != NULL)
                *out_prefix = g_strndup (p, (gsize) (slash - p + 1));
              found = TRUE;
              break;
            }
        }
    }

  archive_read_free (a);
  return found;
}

gboolean
nuvashalauncher_modpack_is_prism_zip (const char *zip_path)
{
  if (zip_path == NULL || zip_path[0] == '\0')
    return FALSE;

  return find_mmc_pack_prefix (zip_path, NULL);
}

static char *
parse_instance_cfg_name (const char *cfg_text)
{
  if (cfg_text == NULL)
    return NULL;

  g_auto (GStrv) lines = g_strsplit (cfg_text, "\n", -1);
  for (guint i = 0; lines[i] != NULL; i++)
    {
      char *line = g_strstrip (lines[i]);
      if (g_str_has_prefix (line, "name="))
        {
          const char *val = line + 5;
          if (val[0] != '\0')
            return g_strdup (val);
        }
    }
  return NULL;
}

static gboolean
parse_mmc_pack_metadata (const char             *json_text,
                         char                  **out_mc_version,
                         NuvashaLauncherLoader  *out_loader,
                         char                  **out_loader_version,
                         gboolean                has_patches,
                         GError                **error)
{
  g_autoptr (JsonParser) parser = json_parser_new ();
  if (!json_parser_load_from_data (parser, json_text, -1, error))
    return FALSE;

  JsonNode *root = json_parser_get_root (parser);
  if (root == NULL || !JSON_NODE_HOLDS_OBJECT (root))
    {
      g_set_error_literal (error, NUVASHALAUNCHER_MODPACK_ERROR,
                           NUVASHALAUNCHER_MODPACK_ERROR_FORMAT,
                           "mmc-pack.json must be a JSON object");
      return FALSE;
    }

  JsonObject *obj = json_node_get_object (root);
  if (!json_object_has_member (obj, "components") ||
      !JSON_NODE_HOLDS_ARRAY (json_object_get_member (obj, "components")))
    {
      g_set_error_literal (error, NUVASHALAUNCHER_MODPACK_ERROR,
                           NUVASHALAUNCHER_MODPACK_ERROR_FORMAT,
                           "mmc-pack.json is missing components array");
      return FALSE;
    }

  JsonArray *comps = json_node_get_array (json_object_get_member (obj, "components"));
  g_autofree char *mc_version = NULL;
  NuvashaLauncherLoader loader = NUVASHALAUNCHER_LOADER_VANILLA;
  g_autofree char *loader_version = NULL;
  gboolean has_custom_component = has_patches;

  for (guint i = 0; i < json_array_get_length (comps); i++)
    {
      JsonNode *elem = json_array_get_element (comps, i);
      if (elem == NULL || !JSON_NODE_HOLDS_OBJECT (elem))
        continue;
      JsonObject *c = json_node_get_object (elem);
      const char *uid = json_object_has_member (c, "uid")
        ? json_object_get_string_member_with_default (c, "uid", NULL) : NULL;
      const char *ver = json_object_has_member (c, "version")
        ? json_object_get_string_member_with_default (c, "version", NULL) : NULL;
      if (uid == NULL || ver == NULL || ver[0] == '\0')
        continue;

      if (g_str_equal (uid, "net.minecraft"))
        {
          g_free (mc_version);
          mc_version = g_strdup (ver);
        }
      else if (g_str_equal (uid, "net.fabricmc.fabric-loader"))
        {
          loader = NUVASHALAUNCHER_LOADER_FABRIC;
          g_free (loader_version);
          loader_version = g_strdup (ver);
        }
      else if (g_str_equal (uid, "org.quiltmc.quilt-loader"))
        {
          loader = NUVASHALAUNCHER_LOADER_QUILT;
          g_free (loader_version);
          loader_version = g_strdup (ver);
        }
      else if (g_str_equal (uid, "net.minecraftforge"))
        {
          loader = NUVASHALAUNCHER_LOADER_FORGE;
          g_free (loader_version);
          loader_version = g_strdup (ver);
        }
      else if (g_str_equal (uid, "net.neoforged"))
        {
          loader = NUVASHALAUNCHER_LOADER_NEOFORGE;
          g_free (loader_version);
          loader_version = g_strdup (ver);
        }
      else if (!g_str_has_prefix (uid, "org.lwjgl") &&
               !g_str_equal (uid, "net.fabricmc.intermediary") &&
               !g_str_equal (uid, "org.quiltmc.hashed"))
        {
          has_custom_component = TRUE;
        }
    }

  if (mc_version == NULL)
    {
      g_set_error_literal (error, NUVASHALAUNCHER_MODPACK_ERROR,
                           NUVASHALAUNCHER_MODPACK_ERROR_LOADER,
                           "mmc-pack.json does not specify a Minecraft version");
      return FALSE;
    }

  if (has_custom_component && loader == NUVASHALAUNCHER_LOADER_VANILLA)
    {
      loader = NUVASHALAUNCHER_LOADER_CUSTOM;
      g_clear_pointer (&loader_version, g_free);
    }

  *out_mc_version = g_steal_pointer (&mc_version);
  *out_loader = loader;
  *out_loader_version = g_steal_pointer (&loader_version);
  return TRUE;
}

NuvashaLauncherInstance *
nuvashalauncher_modpack_import_prism_zip (NuvashaLauncherInstanceManager *manager,
                                          const char                     *zip_path,
                                          const char                     *instances_root,
                                          GError                        **error)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (manager), NULL);
  g_return_val_if_fail (zip_path != NULL, NULL);
  g_return_val_if_fail (error == NULL || *error == NULL, NULL);

  g_autofree char *prefix = NULL;
  if (!find_mmc_pack_prefix (zip_path, &prefix))
    {
      g_set_error_literal (error, NUVASHALAUNCHER_MODPACK_ERROR,
                           NUVASHALAUNCHER_MODPACK_ERROR_FORMAT,
                           "archive does not contain mmc-pack.json");
      return NULL;
    }

  /* Pass 1: read mmc-pack.json, optional instance.cfg, and check for patches/. */
  g_autofree char *mmc_pack_text = NULL;
  g_autofree char *instance_cfg_text = NULL;
  gboolean has_patches = FALSE;

  {
    struct archive *a = archive_read_new ();
    struct archive_entry *entry = NULL;
    archive_read_support_format_zip (a);
    if (archive_read_open_filename (a, zip_path, 16384) != ARCHIVE_OK)
      {
        g_set_error (error, NUVASHALAUNCHER_MODPACK_ERROR,
                     NUVASHALAUNCHER_MODPACK_ERROR_ARCHIVE,
                     "cannot open archive: %s", archive_error_string (a));
        archive_read_free (a);
        return NULL;
      }

    while (archive_read_next_header (a, &entry) == ARCHIVE_OK)
      {
        const char *rel = strip_prefix (archive_entry_pathname (entry), prefix);
        if (rel == NULL || rel[0] == '\0')
          continue;

        if (g_str_equal (rel, "mmc-pack.json"))
          mmc_pack_text = read_archive_entry_string (a, MAX_METADATA_BYTES);
        else if (g_str_equal (rel, "instance.cfg"))
          instance_cfg_text = read_archive_entry_string (a, MAX_METADATA_BYTES);
        else if (g_str_has_prefix (rel, "patches/") && g_str_has_suffix (rel, ".json"))
          has_patches = TRUE;
      }

    archive_read_free (a);
  }

  if (mmc_pack_text == NULL)
    {
      g_set_error_literal (error, NUVASHALAUNCHER_MODPACK_ERROR,
                           NUVASHALAUNCHER_MODPACK_ERROR_FORMAT,
                           "could not read mmc-pack.json");
      return NULL;
    }

  g_autofree char *mc_version = NULL;
  NuvashaLauncherLoader loader = NUVASHALAUNCHER_LOADER_VANILLA;
  g_autofree char *loader_version = NULL;
  if (!parse_mmc_pack_metadata (mmc_pack_text, &mc_version, &loader,
                                &loader_version, has_patches, error))
    return NULL;

  g_autofree char *name = parse_instance_cfg_name (instance_cfg_text);
  if (name == NULL)
    {
      g_autofree char *base = g_path_get_basename (zip_path);
      if (g_str_has_suffix (base, ".zip"))
        base[strlen (base) - 4] = '\0';
      name = nuvashalauncher_instance_sanitize_name (base);
    }

  g_autoptr (NuvashaLauncherInstance) instance =
    nuvashalauncher_instance_manager_create (manager, name, instances_root,
                                             mc_version, loader, loader_version, error);
  if (instance == NULL)
    return NULL;

  g_autofree char *dest_dir = NULL;
  g_object_get (instance, "directory", &dest_dir, NULL);

  /* Pass 2: extract mmc-pack.json, patches/, libraries/, and minecraft/ files. */
  struct archive *a = archive_read_new ();
  struct archive_entry *entry = NULL;
  archive_read_support_format_zip (a);
  if (archive_read_open_filename (a, zip_path, 16384) != ARCHIVE_OK)
    {
      g_set_error (error, NUVASHALAUNCHER_MODPACK_ERROR,
                   NUVASHALAUNCHER_MODPACK_ERROR_ARCHIVE,
                   "cannot reopen archive: %s", archive_error_string (a));
      archive_read_free (a);
      return NULL;
    }

  guint entries = 0;
  guint64 total_bytes = 0;

  while (archive_read_next_header (a, &entry) == ARCHIVE_OK)
    {
      if (++entries > NUVASHALAUNCHER_MODPACK_MAX_ENTRIES)
        {
          g_set_error_literal (error, NUVASHALAUNCHER_MODPACK_ERROR,
                               NUVASHALAUNCHER_MODPACK_ERROR_BOMB,
                               "archive has too many entries");
          archive_read_free (a);
          return NULL;
        }

      if (archive_entry_filetype (entry) != AE_IFREG)
        continue;

      const char *rel = strip_prefix (archive_entry_pathname (entry), prefix);
      if (rel == NULL || rel[0] == '\0')
        continue;

      const char *target_rel = NULL;
      if (g_str_equal (rel, "mmc-pack.json") ||
          g_str_has_prefix (rel, "patches/") ||
          g_str_has_prefix (rel, "libraries/"))
        target_rel = rel;
      else if (g_str_has_prefix (rel, "minecraft/"))
        target_rel = rel + strlen ("minecraft/");
      else if (g_str_has_prefix (rel, ".minecraft/"))
        target_rel = rel + strlen (".minecraft/");
      else
        continue;

      if (!path_is_safe_rel (target_rel))
        continue;

      g_autofree char *full_dest = g_build_filename (dest_dir, target_rel, NULL);
      g_autofree char *parent = g_path_get_dirname (full_dest);
      if (!nuvashalauncher_fs_make_directory (parent, 0755, error))
        {
          archive_read_free (a);
          return NULL;
        }

      g_autoptr (GFile) out_file = g_file_new_for_path (full_dest);
      g_autoptr (GFileOutputStream) out =
        g_file_replace (out_file, NULL, FALSE, G_FILE_CREATE_REPLACE_DESTINATION, NULL, error);
      if (out == NULL)
        {
          archive_read_free (a);
          return NULL;
        }

      guint8 buf[16384];
      la_ssize_t n;
      while ((n = archive_read_data (a, buf, sizeof (buf))) > 0)
        {
          total_bytes += (guint64) n;
          if (total_bytes > NUVASHALAUNCHER_MODPACK_MAX_CONTENT_SIZE)
            {
              g_set_error_literal (error, NUVASHALAUNCHER_MODPACK_ERROR,
                                   NUVASHALAUNCHER_MODPACK_ERROR_BOMB,
                                   "archive exceeds maximum size");
              archive_read_free (a);
              return NULL;
            }
          if (!g_output_stream_write_all (G_OUTPUT_STREAM (out), buf, (gsize) n, NULL, NULL, error))
            {
              archive_read_free (a);
              return NULL;
            }
        }
    }

  archive_read_free (a);
  return g_steal_pointer (&instance);
}
