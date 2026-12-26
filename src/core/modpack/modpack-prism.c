/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* PrismLauncher / MultiMC .zip instance importer. */

#include "modpack-prism.h"

#include "modpack.h"
#include "content/content-index.h"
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
  guint n = 0;
  for (guint i = 0; parts[i] != NULL; i++)
    {
      if (parts[i][0] == '\0' || g_str_equal (parts[i], ".") || g_str_equal (parts[i], ".."))
        return FALSE;
      n = i + 1;
    }

  /* Block reserved launcher metadata files from being overwritten by archives. */
  if (n == 1 &&
      (g_str_equal (parts[0], "instance.json") ||
       g_str_equal (parts[0], "instance.json.corrupt") ||
       g_str_equal (parts[0], NUVASHALAUNCHER_MODPACK_INVENTORY_FILE) ||
       g_str_equal (parts[0], ".modpack-update-pending.json") ||
       g_str_equal (parts[0], ".nuvasha-modpack-pending")))
    return FALSE;
  if (n > 0 &&
      (g_str_equal (parts[n - 1], ".index.json") ||
       g_str_equal (parts[n - 1], ".index.json.corrupt")))
    return FALSE;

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

typedef struct {
  char *name;
  char *icon_key;
  gboolean override_memory;
  guint max_mem_alloc;
  gboolean override_java_args;
  char *jvm_args;
  char *managed_pack_type;
  char *managed_pack_id;
  char *managed_pack_name;
  char *managed_pack_version_id;
  char *managed_pack_version_name;
} PrismCfgMeta;

static void
prism_cfg_meta_clear (PrismCfgMeta *m)
{
  g_free (m->name);
  g_free (m->icon_key);
  g_free (m->jvm_args);
  g_free (m->managed_pack_type);
  g_free (m->managed_pack_id);
  g_free (m->managed_pack_name);
  g_free (m->managed_pack_version_id);
  g_free (m->managed_pack_version_name);
}
G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC (PrismCfgMeta, prism_cfg_meta_clear)

static void
parse_instance_cfg (const char *cfg_text, PrismCfgMeta *out)
{
  memset (out, 0, sizeof (*out));
  if (cfg_text == NULL)
    return;

  g_auto (GStrv) lines = g_strsplit (cfg_text, "\n", -1);
  for (guint i = 0; lines[i] != NULL; i++)
    {
      char *line = g_strstrip (lines[i]);
      const char *eq = strchr (line, '=');
      if (eq == NULL || eq == line)
        continue;
      g_autofree char *key = g_strndup (line, (gsize) (eq - line));
      const char *val = eq + 1;
      if (val[0] == '\0')
        continue;

      if (g_str_equal (key, "name"))
        {
          g_free (out->name);
          out->name = g_strdup (val);
        }
      else if (g_str_equal (key, "iconKey"))
        {
          g_free (out->icon_key);
          out->icon_key = g_strdup (val);
        }
      else if (g_str_equal (key, "OverrideMemory"))
        out->override_memory = g_ascii_strcasecmp (val, "true") == 0;
      else if (g_str_equal (key, "MaxMemAlloc"))
        {
          gint64 v = g_ascii_strtoll (val, NULL, 10);
          if (v > 0 && v <= 1048576)
            out->max_mem_alloc = (guint) v;
        }
      else if (g_str_equal (key, "OverrideJavaArgs"))
        out->override_java_args = g_ascii_strcasecmp (val, "true") == 0;
      else if (g_str_equal (key, "JvmArgs"))
        {
          g_free (out->jvm_args);
          out->jvm_args = g_strdup (val);
        }
      else if (g_str_equal (key, "ManagedPackType"))
        {
          g_free (out->managed_pack_type);
          out->managed_pack_type = g_strdup (val);
        }
      else if (g_str_equal (key, "ManagedPackID"))
        {
          g_free (out->managed_pack_id);
          out->managed_pack_id = g_strdup (val);
        }
      else if (g_str_equal (key, "ManagedPackName"))
        {
          g_free (out->managed_pack_name);
          out->managed_pack_name = g_strdup (val);
        }
      else if (g_str_equal (key, "ManagedPackVersionID"))
        {
          g_free (out->managed_pack_version_id);
          out->managed_pack_version_id = g_strdup (val);
        }
      else if (g_str_equal (key, "ManagedPackVersionName"))
        {
          g_free (out->managed_pack_version_name);
          out->managed_pack_version_name = g_strdup (val);
        }
    }
}

static char *
parse_toml_string_val (const char *val)
{
  if (val == NULL)
    return NULL;
  while (*val == ' ' || *val == '\t')
    val++;
  if (*val == '\'' || *val == '"')
    {
      char q = *val++;
      g_autoptr (GString) out = g_string_new (NULL);
      for (const char *p = val; *p != '\0'; p++)
        {
          if (q == '"' && *p == '\\' && p[1] != '\0')
            {
              p++;
              if (*p == 'n')
                g_string_append_c (out, '\n');
              else if (*p == 't')
                g_string_append_c (out, '\t');
              else if (*p == 'r')
                g_string_append_c (out, '\r');
              else
                g_string_append_c (out, *p);
              continue;
            }
          if (*p == q)
            return g_string_free (g_steal_pointer (&out), FALSE);
          g_string_append_c (out, *p);
        }
      return g_string_free (g_steal_pointer (&out), FALSE);
    }
  const char *hash = strchr (val, '#');
  char *raw = hash != NULL ? g_strndup (val, (gsize) (hash - val)) : g_strdup (val);
  return g_strstrip (raw);
}

static void
import_packwiz_index_folder (const char *dest_dir,
                             NuvashaLauncherContentType type,
                             const char *folder_name)
{
  g_autofree char *index_dir = g_build_filename (dest_dir, folder_name, ".index", NULL);
  g_autoptr (GDir) dir = g_dir_open (index_dir, 0, NULL);
  if (dir == NULL)
    return;

  g_autoptr (GPtrArray) batch = g_ptr_array_new_with_free_func (
    (GDestroyNotify) nuvashalauncher_content_index_entry_free);

  const char *fname = NULL;
  while ((fname = g_dir_read_name (dir)) != NULL)
    {
      if (!g_str_has_suffix (fname, ".pw.toml"))
        continue;
      g_autofree char *toml_path = g_build_filename (index_dir, fname, NULL);
      g_autofree char *contents = NULL;
      if (!g_file_get_contents (toml_path, &contents, NULL, NULL))
        continue;

      g_autofree char *filename = NULL;
      g_autofree char *name = NULL;
      g_autofree char *url = NULL;
      g_autofree char *hash_format = NULL;
      g_autofree char *hash = NULL;
      g_autofree char *provider = NULL;
      g_autofree char *project_id = NULL;
      g_autofree char *version_id = NULL;
      g_autofree char *version_name = NULL;
      g_autofree char *section = g_strdup ("");

      g_auto (GStrv) lines = g_strsplit (contents, "\n", -1);
      for (guint i = 0; lines[i] != NULL; i++)
        {
          char *line = g_strstrip (lines[i]);
          if (line[0] == '\0' || line[0] == '#')
            continue;
          if (line[0] == '[')
            {
              char *close = strchr (line, ']');
              if (close != NULL)
                {
                  g_free (section);
                  section = g_strndup (line + 1, (gsize) (close - line - 1));
                }
              continue;
            }
          char *eq = strchr (line, '=');
          if (eq == NULL)
            continue;
          g_autofree char *key = g_strstrip (g_strndup (line, (gsize) (eq - line)));
          g_autofree char *val = parse_toml_string_val (eq + 1);
          if (val == NULL || val[0] == '\0')
            continue;

          if (section[0] == '\0')
            {
              if (g_str_equal (key, "filename"))
                { g_free (filename); filename = g_steal_pointer (&val); }
              else if (g_str_equal (key, "name"))
                { g_free (name); name = g_steal_pointer (&val); }
              else if (g_str_equal (key, "x-prismlauncher-version-number"))
                { g_free (version_name); version_name = g_steal_pointer (&val); }
            }
          else if (g_str_equal (section, "download"))
            {
              if (g_str_equal (key, "url"))
                { g_free (url); url = g_steal_pointer (&val); }
              else if (g_str_equal (key, "hash-format"))
                { g_free (hash_format); hash_format = g_steal_pointer (&val); }
              else if (g_str_equal (key, "hash"))
                { g_free (hash); hash = g_steal_pointer (&val); }
            }
          else if (g_str_equal (section, "update.curseforge"))
            {
              g_free (provider);
              provider = g_strdup ("CurseForge");
              if (g_str_equal (key, "project-id"))
                { g_free (project_id); project_id = g_steal_pointer (&val); }
              else if (g_str_equal (key, "file-id"))
                { g_free (version_id); version_id = g_steal_pointer (&val); }
            }
          else if (g_str_equal (section, "update.modrinth"))
            {
              g_free (provider);
              provider = g_strdup ("Modrinth");
              if (g_str_equal (key, "mod-id"))
                { g_free (project_id); project_id = g_steal_pointer (&val); }
              else if (g_str_equal (key, "version"))
                { g_free (version_id); version_id = g_steal_pointer (&val); }
            }
        }

      if (filename == NULL || filename[0] == '\0' ||
          g_str_equal (filename, ".") || g_str_equal (filename, "..") ||
          strchr (filename, '/') != NULL || strchr (filename, '\\') != NULL)
        continue;

      g_autofree char *item_path = g_build_filename (dest_dir, folder_name, filename, NULL);
      if (!g_file_test (item_path, G_FILE_TEST_IS_REGULAR))
        {
          g_autofree char *dis = g_strconcat (item_path, ".disabled", NULL);
          if (g_file_test (dis, G_FILE_TEST_IS_REGULAR))
            {
              g_free (item_path);
              item_path = g_steal_pointer (&dis);
            }
          else
            continue;
        }
      g_autoptr (GFile) gfile = g_file_new_for_path (item_path);
      g_autoptr (GFileInfo) info = g_file_query_info (
        gfile, G_FILE_ATTRIBUTE_STANDARD_SIZE "," G_FILE_ATTRIBUTE_TIME_MODIFIED "," G_FILE_ATTRIBUTE_TIME_MODIFIED_USEC,
        G_FILE_QUERY_INFO_NONE, NULL, NULL);
      if (info == NULL)
        continue;

      NuvashaLauncherContentIndexEntry *entry = g_new0 (NuvashaLauncherContentIndexEntry, 1);
      entry->filename = g_steal_pointer (&filename);
      if (info != NULL)
        {
          entry->size = (guint64) g_file_info_get_size (info);
          g_autoptr (GDateTime) dt = g_file_info_get_modification_date_time (info);
          if (dt != NULL)
            entry->mtime_usec = g_date_time_to_unix (dt) * G_USEC_PER_SEC +
                                g_date_time_get_microsecond (dt);
        }
      if (g_strcmp0 (hash_format, "sha512") == 0)
        entry->hash512 = g_steal_pointer (&hash);
      else if (g_strcmp0 (hash_format, "sha1") == 0)
        entry->hash = g_steal_pointer (&hash);
      entry->download_url = g_steal_pointer (&url);
      entry->provider = g_steal_pointer (&provider);
      entry->project_id = g_steal_pointer (&project_id);
      entry->project_name = g_steal_pointer (&name);
      entry->version_id = g_steal_pointer (&version_id);
      entry->version_name = g_steal_pointer (&version_name);

      g_ptr_array_add (batch, entry);
    }

  if (batch->len > 0)
    nuvashalauncher_content_index_update_batch_sync (dest_dir, type, batch, NULL);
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
  else if (loader_version != NULL && loader_version[0] != '\0')
    {
      char *normalized = nuvashalauncher_loader_version_normalize (loader, mc_version, loader_version);
      g_free (loader_version);
      loader_version = normalized;
    }

  *out_mc_version = g_steal_pointer (&mc_version);
  *out_loader = loader;
  *out_loader_version = g_steal_pointer (&loader_version);
  return TRUE;
}

static gboolean
rel_matches_prism_icon (const char *rel, const char *icon_key)
{
  if (rel == NULL || strchr (rel, '/') != NULL)
    return FALSE;
  static const char * const exts[] = { ".png", ".jpg", ".jpeg", ".webp", ".svg" };
  if (icon_key != NULL && icon_key[0] != '\0')
    {
      gsize klen = strlen (icon_key);
      if (g_str_has_prefix (rel, icon_key))
        {
          const char *rest = rel + klen;
          for (gsize i = 0; i < G_N_ELEMENTS (exts); i++)
            if (g_ascii_strcasecmp (rest, exts[i]) == 0)
              return TRUE;
        }
    }
  return g_ascii_strcasecmp (rel, "icon.png") == 0;
}

static void
cleanup_failed_prism_instance (NuvashaLauncherInstanceManager *manager,
                               NuvashaLauncherInstance        *instance,
                               const char                     *dest_dir)
{
  if (dest_dir != NULL && dest_dir[0] != '\0')
    nuvashalauncher_fs_remove_tree (dest_dir);
  GListStore *store = nuvashalauncher_instance_manager_get_instances (manager);
  guint pos = 0;
  if (store != NULL && g_list_store_find (store, instance, &pos))
    {
      g_list_store_remove (store, pos);
      nuvashalauncher_instance_manager_save (manager, NULL);
    }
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

  /* Pass 1: discover optional top-level prefix and read mmc-pack.json,
   * optional instance.cfg, and check for patches/ in a single scan. */
  g_autofree char *prefix = NULL;
  g_autofree char *mmc_pack_text = NULL;
  g_autofree char *instance_cfg_text = NULL;
  gboolean has_patches = FALSE;
  gboolean found_mmc_pack = FALSE;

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
        const char *p = archive_entry_pathname (entry);
        if (p == NULL)
          continue;
        while (*p == '/')
          p++;

        if (!found_mmc_pack)
          {
            if (g_str_equal (p, "mmc-pack.json"))
              {
                prefix = g_strdup ("");
                found_mmc_pack = TRUE;
                g_free (mmc_pack_text);
                mmc_pack_text = read_archive_entry_string (a, MAX_METADATA_BYTES);
                continue;
              }
            if (g_str_has_suffix (p, "/mmc-pack.json"))
              {
                const char *slash = strchr (p, '/');
                if (slash != NULL && g_str_equal (slash + 1, "mmc-pack.json"))
                  {
                    prefix = g_strndup (p, (gsize) (slash - p + 1));
                    found_mmc_pack = TRUE;
                    g_free (mmc_pack_text);
                    mmc_pack_text = read_archive_entry_string (a, MAX_METADATA_BYTES);
                    continue;
                  }
              }
          }

        const char *rel = found_mmc_pack ? strip_prefix (p, prefix) : p;
        if (rel == NULL || rel[0] == '\0')
          continue;

        /* Only inspect candidate instance.cfg / patches/ at the same level
         * when mmc-pack.json hasn't been seen yet (never strip minecraft/). */
        const char *check = rel;
        if (!found_mmc_pack)
          {
            if (g_str_has_prefix (p, "minecraft/") || g_str_has_prefix (p, ".minecraft/"))
              continue;
            const char *slash = strchr (p, '/');
            if (slash != NULL)
              check = slash + 1;
          }

        if (g_str_equal (check, "mmc-pack.json"))
          {
            g_free (mmc_pack_text);
            mmc_pack_text = read_archive_entry_string (a, MAX_METADATA_BYTES);
          }
        else if (g_str_equal (check, "instance.cfg"))
          {
            g_free (instance_cfg_text);
            instance_cfg_text = read_archive_entry_string (a, MAX_METADATA_BYTES);
          }
        else if (g_str_has_prefix (check, "patches/") && g_str_has_suffix (check, ".json"))
          has_patches = TRUE;
      }

    archive_read_free (a);
  }

  if (!found_mmc_pack)
    {
      g_set_error_literal (error, NUVASHALAUNCHER_MODPACK_ERROR,
                           NUVASHALAUNCHER_MODPACK_ERROR_FORMAT,
                           "archive does not contain mmc-pack.json");
      return NULL;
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

  g_auto (PrismCfgMeta) cfg = { 0 };
  parse_instance_cfg (instance_cfg_text, &cfg);

  g_autofree char *name = (cfg.name != NULL && cfg.name[0] != '\0')
    ? nuvashalauncher_instance_sanitize_name (cfg.name) : NULL;
  if (name == NULL || name[0] == '\0')
    {
      g_clear_pointer (&name, g_free);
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

  /* Apply optional memory, JVM args, and managed pack metadata from instance.cfg. */
  gboolean meta_changed = FALSE;
  if (cfg.override_memory && cfg.max_mem_alloc > 0)
    {
      g_object_set (instance, "memory-mib", cfg.max_mem_alloc, NULL);
      meta_changed = TRUE;
    }
  if (cfg.override_java_args && cfg.jvm_args != NULL && cfg.jvm_args[0] != '\0')
    {
      g_object_set (instance, "jvm-args", cfg.jvm_args, NULL);
      meta_changed = TRUE;
    }
  if (meta_changed)
    nuvashalauncher_instance_manager_save (manager, NULL);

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
      cleanup_failed_prism_instance (manager, instance, dest_dir);
      return NULL;
    }

  guint entries = 0;
  guint64 total_bytes = 0;
  g_autofree char *extracted_icon_rel = NULL;
  int hdr_status = ARCHIVE_OK;

  while ((hdr_status = archive_read_next_header (a, &entry)) == ARCHIVE_OK)
    {
      if (++entries > NUVASHALAUNCHER_MODPACK_MAX_ENTRIES)
        {
          g_set_error_literal (error, NUVASHALAUNCHER_MODPACK_ERROR,
                               NUVASHALAUNCHER_MODPACK_ERROR_BOMB,
                               "archive has too many entries");
          archive_read_free (a);
          cleanup_failed_prism_instance (manager, instance, dest_dir);
          return NULL;
        }

      if (archive_entry_filetype (entry) != AE_IFREG)
        continue;

      const char *rel = strip_prefix (archive_entry_pathname (entry), prefix);
      if (rel == NULL || rel[0] == '\0')
        continue;

      g_autofree char *icon_target = NULL;
      const char *target_rel = NULL;
      if (g_str_equal (rel, "mmc-pack.json") ||
          g_str_has_prefix (rel, "patches/") ||
          g_str_has_prefix (rel, "libraries/"))
        target_rel = rel;
      else if (g_str_has_prefix (rel, "minecraft/"))
        target_rel = rel + strlen ("minecraft/");
      else if (g_str_has_prefix (rel, ".minecraft/"))
        target_rel = rel + strlen (".minecraft/");
      else if (rel_matches_prism_icon (rel, cfg.icon_key))
        {
          const char *dot = strrchr (rel, '.');
          g_autofree char *ext = dot != NULL ? g_ascii_strdown (dot, -1) : g_strdup (".png");
          icon_target = g_strconcat ("icon", ext, NULL);
          target_rel = icon_target;
          g_free (extracted_icon_rel);
          extracted_icon_rel = g_strdup (icon_target);
        }
      else
        continue;

      if (!path_is_safe_rel (target_rel))
        continue;

      g_autofree char *full_dest = g_build_filename (dest_dir, target_rel, NULL);
      g_autofree char *parent = g_path_get_dirname (full_dest);
      if (!nuvashalauncher_fs_make_directory (parent, 0755, error))
        {
          archive_read_free (a);
          cleanup_failed_prism_instance (manager, instance, dest_dir);
          return NULL;
        }

      g_autoptr (GFile) out_file = g_file_new_for_path (full_dest);
      g_autoptr (GFileOutputStream) out =
        g_file_replace (out_file, NULL, FALSE, G_FILE_CREATE_REPLACE_DESTINATION, NULL, error);
      if (out == NULL)
        {
          archive_read_free (a);
          cleanup_failed_prism_instance (manager, instance, dest_dir);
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
              cleanup_failed_prism_instance (manager, instance, dest_dir);
              return NULL;
            }
          if (!g_output_stream_write_all (G_OUTPUT_STREAM (out), buf, (gsize) n, NULL, NULL, error))
            {
              archive_read_free (a);
              cleanup_failed_prism_instance (manager, instance, dest_dir);
              return NULL;
            }
        }
      if (n < 0)
        {
          g_set_error (error, NUVASHALAUNCHER_MODPACK_ERROR,
                       NUVASHALAUNCHER_MODPACK_ERROR_ARCHIVE,
                       "corrupted archive entry: %s", archive_error_string (a));
          archive_read_free (a);
          cleanup_failed_prism_instance (manager, instance, dest_dir);
          return NULL;
        }
    }

  if (hdr_status != ARCHIVE_EOF)
    {
      g_set_error (error, NUVASHALAUNCHER_MODPACK_ERROR,
                   NUVASHALAUNCHER_MODPACK_ERROR_ARCHIVE,
                   "corrupted archive: %s", archive_error_string (a));
      archive_read_free (a);
      cleanup_failed_prism_instance (manager, instance, dest_dir);
      return NULL;
    }

  archive_read_free (a);

  if (extracted_icon_rel != NULL)
    {
      g_autofree char *icon_path = g_build_filename (dest_dir, extracted_icon_rel, NULL);
      g_object_set (instance, "icon", icon_path, NULL);
      nuvashalauncher_instance_manager_save (manager, NULL);
    }

  /* Convert Prism's .index pw.toml files into Nuvasha's .index.json. */
  import_packwiz_index_folder (dest_dir, NUVASHALAUNCHER_CONTENT_MOD, "mods");
  import_packwiz_index_folder (dest_dir, NUVASHALAUNCHER_CONTENT_RESOURCE_PACK, "resourcepacks");
  import_packwiz_index_folder (dest_dir, NUVASHALAUNCHER_CONTENT_SHADER_PACK, "shaderpacks");

  /* Preserve Prism ManagedPack info in modpack.json when supported. */
  if (cfg.managed_pack_type != NULL &&
      cfg.managed_pack_id != NULL && cfg.managed_pack_id[0] != '\0' &&
      cfg.managed_pack_version_id != NULL && cfg.managed_pack_version_id[0] != '\0' &&
      (g_str_equal (cfg.managed_pack_type, "flame") ||
       g_str_equal (cfg.managed_pack_type, "modrinth")))
    {
      NuvashaLauncherModpackMetadata meta = {
        .provider = (char *) (g_str_equal (cfg.managed_pack_type, "flame") ? "CurseForge" : "Modrinth"),
        .name = cfg.managed_pack_name,
        .project_id = cfg.managed_pack_id,
        .version_id = cfg.managed_pack_version_id,
        .version_name = cfg.managed_pack_version_name,
      };
      nuvashalauncher_modpack_metadata_write (dest_dir, &meta, NULL);
    }

  return g_steal_pointer (&instance);
}

typedef struct {
  char                  *zip_path;
  char                  *instances_root;
  char                  *staging_dir;
  char                  *name;
  char                  *mc_version;
  NuvashaLauncherLoader  loader;
  char                  *loader_version;
  char                  *extracted_icon_rel;
  PrismCfgMeta           cfg;
} PrismStageResult;

static void
prism_stage_result_free (gpointer data)
{
  PrismStageResult *r = data;
  if (r == NULL)
    return;
  if (r->staging_dir != NULL)
    {
      nuvashalauncher_fs_remove_tree (r->staging_dir);
      g_clear_pointer (&r->staging_dir, g_free);
    }
  g_free (r->zip_path);
  g_free (r->instances_root);
  g_free (r->name);
  g_free (r->mc_version);
  g_free (r->loader_version);
  g_free (r->extracted_icon_rel);
  prism_cfg_meta_clear (&r->cfg);
  g_free (r);
}

static void
prism_import_stage_thread (GTask        *task,
                           gpointer      source_object G_GNUC_UNUSED,
                           gpointer      task_data,
                           GCancellable *cancellable)
{
  PrismStageResult *r = task_data;
  g_autoptr (GError) error = NULL;
  g_autofree char *prefix = NULL;
  g_autofree char *mmc_pack_text = NULL;
  g_autofree char *instance_cfg_text = NULL;
  gboolean has_patches = FALSE;
  gboolean found_mmc_pack = FALSE;

  if (g_cancellable_set_error_if_cancelled (cancellable, &error))
    {
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  /* Pass 1: discover prefix and read mmc-pack.json + instance.cfg. */
  {
    struct archive *a = archive_read_new ();
    struct archive_entry *entry = NULL;
    archive_read_support_format_zip (a);
    if (archive_read_open_filename (a, r->zip_path, 16384) != ARCHIVE_OK)
      {
        g_task_return_new_error (task, NUVASHALAUNCHER_MODPACK_ERROR,
                                 NUVASHALAUNCHER_MODPACK_ERROR_ARCHIVE,
                                 "cannot open archive: %s", archive_error_string (a));
        archive_read_free (a);
        return;
      }

    while (archive_read_next_header (a, &entry) == ARCHIVE_OK)
      {
        if (g_cancellable_set_error_if_cancelled (cancellable, &error))
          {
            archive_read_free (a);
            g_task_return_error (task, g_steal_pointer (&error));
            return;
          }

        const char *p = archive_entry_pathname (entry);
        if (p == NULL)
          continue;
        while (*p == '/')
          p++;

        if (!found_mmc_pack)
          {
            if (g_str_equal (p, "mmc-pack.json"))
              {
                prefix = g_strdup ("");
                found_mmc_pack = TRUE;
                g_free (mmc_pack_text);
                mmc_pack_text = read_archive_entry_string (a, MAX_METADATA_BYTES);
                continue;
              }
            if (g_str_has_suffix (p, "/mmc-pack.json"))
              {
                const char *slash = strchr (p, '/');
                if (slash != NULL && g_str_equal (slash + 1, "mmc-pack.json"))
                  {
                    prefix = g_strndup (p, (gsize) (slash - p + 1));
                    found_mmc_pack = TRUE;
                    g_free (mmc_pack_text);
                    mmc_pack_text = read_archive_entry_string (a, MAX_METADATA_BYTES);
                    continue;
                  }
              }
          }

        const char *rel = found_mmc_pack ? strip_prefix (p, prefix) : p;
        if (rel == NULL || rel[0] == '\0')
          continue;

        const char *check = rel;
        if (!found_mmc_pack)
          {
            if (g_str_has_prefix (p, "minecraft/") || g_str_has_prefix (p, ".minecraft/"))
              continue;
            const char *slash = strchr (p, '/');
            if (slash != NULL)
              check = slash + 1;
          }

        if (g_str_equal (check, "mmc-pack.json"))
          {
            g_free (mmc_pack_text);
            mmc_pack_text = read_archive_entry_string (a, MAX_METADATA_BYTES);
          }
        else if (g_str_equal (check, "instance.cfg"))
          {
            g_free (instance_cfg_text);
            instance_cfg_text = read_archive_entry_string (a, MAX_METADATA_BYTES);
          }
        else if (g_str_has_prefix (check, "patches/") && g_str_has_suffix (check, ".json"))
          has_patches = TRUE;
      }

    archive_read_free (a);
  }

  if (!found_mmc_pack || mmc_pack_text == NULL)
    {
      g_task_return_new_error (task, NUVASHALAUNCHER_MODPACK_ERROR,
                               NUVASHALAUNCHER_MODPACK_ERROR_FORMAT,
                               "%s", found_mmc_pack
                                 ? "could not read mmc-pack.json"
                                 : "archive does not contain mmc-pack.json");
      return;
    }

  if (!parse_mmc_pack_metadata (mmc_pack_text, &r->mc_version, &r->loader,
                                &r->loader_version, has_patches, &error))
    {
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  parse_instance_cfg (instance_cfg_text, &r->cfg);
  r->name = (r->cfg.name != NULL && r->cfg.name[0] != '\0')
    ? nuvashalauncher_instance_sanitize_name (r->cfg.name) : NULL;
  if (r->name == NULL || r->name[0] == '\0')
    {
      g_clear_pointer (&r->name, g_free);
      g_autofree char *base = g_path_get_basename (r->zip_path);
      if (g_str_has_suffix (base, ".zip"))
        base[strlen (base) - 4] = '\0';
      r->name = nuvashalauncher_instance_sanitize_name (base);
    }

  r->staging_dir = g_dir_make_tmp ("nuvasha-prism-XXXXXX", &error);
  if (r->staging_dir == NULL)
    {
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  /* Pass 2: extract into staging directory off the main thread. */
  struct archive *a = archive_read_new ();
  struct archive_entry *entry = NULL;
  archive_read_support_format_zip (a);
  if (archive_read_open_filename (a, r->zip_path, 16384) != ARCHIVE_OK)
    {
      g_task_return_new_error (task, NUVASHALAUNCHER_MODPACK_ERROR,
                               NUVASHALAUNCHER_MODPACK_ERROR_ARCHIVE,
                               "cannot reopen archive: %s", archive_error_string (a));
      archive_read_free (a);
      return;
    }

  guint entries = 0;
  guint64 total_bytes = 0;
  int hdr_status = ARCHIVE_OK;

  while ((hdr_status = archive_read_next_header (a, &entry)) == ARCHIVE_OK)
    {
      if (g_cancellable_set_error_if_cancelled (cancellable, &error))
        {
          archive_read_free (a);
          g_task_return_error (task, g_steal_pointer (&error));
          return;
        }

      if (++entries > NUVASHALAUNCHER_MODPACK_MAX_ENTRIES)
        {
          archive_read_free (a);
          g_task_return_new_error (task, NUVASHALAUNCHER_MODPACK_ERROR,
                                   NUVASHALAUNCHER_MODPACK_ERROR_BOMB,
                                   "archive has too many entries");
          return;
        }

      if (archive_entry_filetype (entry) != AE_IFREG)
        continue;

      const char *rel = strip_prefix (archive_entry_pathname (entry), prefix);
      if (rel == NULL || rel[0] == '\0')
        continue;

      g_autofree char *icon_target = NULL;
      const char *target_rel = NULL;
      if (g_str_equal (rel, "mmc-pack.json") ||
          g_str_has_prefix (rel, "patches/") ||
          g_str_has_prefix (rel, "libraries/"))
        target_rel = rel;
      else if (g_str_has_prefix (rel, "minecraft/"))
        target_rel = rel + strlen ("minecraft/");
      else if (g_str_has_prefix (rel, ".minecraft/"))
        target_rel = rel + strlen (".minecraft/");
      else if (rel_matches_prism_icon (rel, r->cfg.icon_key))
        {
          const char *dot = strrchr (rel, '.');
          g_autofree char *ext = dot != NULL ? g_ascii_strdown (dot, -1) : g_strdup (".png");
          icon_target = g_strconcat ("icon", ext, NULL);
          target_rel = icon_target;
          g_free (r->extracted_icon_rel);
          r->extracted_icon_rel = g_strdup (icon_target);
        }
      else
        continue;

      if (!path_is_safe_rel (target_rel))
        continue;

      g_autofree char *full_dest = g_build_filename (r->staging_dir, target_rel, NULL);
      g_autofree char *parent = g_path_get_dirname (full_dest);
      if (!nuvashalauncher_fs_make_directory (parent, 0755, &error))
        {
          archive_read_free (a);
          g_task_return_error (task, g_steal_pointer (&error));
          return;
        }

      g_autoptr (GFile) out_file = g_file_new_for_path (full_dest);
      g_autoptr (GFileOutputStream) out =
        g_file_replace (out_file, NULL, FALSE, G_FILE_CREATE_REPLACE_DESTINATION, cancellable, &error);
      if (out == NULL)
        {
          archive_read_free (a);
          g_task_return_error (task, g_steal_pointer (&error));
          return;
        }

      guint8 buf[16384];
      la_ssize_t n;
      while ((n = archive_read_data (a, buf, sizeof (buf))) > 0)
        {
          total_bytes += (guint64) n;
          if (total_bytes > NUVASHALAUNCHER_MODPACK_MAX_CONTENT_SIZE)
            {
              archive_read_free (a);
              g_task_return_new_error (task, NUVASHALAUNCHER_MODPACK_ERROR,
                                       NUVASHALAUNCHER_MODPACK_ERROR_BOMB,
                                       "archive exceeds maximum size");
              return;
            }
          if (!g_output_stream_write_all (G_OUTPUT_STREAM (out), buf, (gsize) n, NULL, cancellable, &error))
            {
              archive_read_free (a);
              g_task_return_error (task, g_steal_pointer (&error));
              return;
            }
        }
      if (n < 0)
        {
          g_task_return_new_error (task, NUVASHALAUNCHER_MODPACK_ERROR,
                                   NUVASHALAUNCHER_MODPACK_ERROR_ARCHIVE,
                                   "corrupted archive entry: %s", archive_error_string (a));
          archive_read_free (a);
          return;
        }
    }

  if (hdr_status != ARCHIVE_EOF)
    {
      g_task_return_new_error (task, NUVASHALAUNCHER_MODPACK_ERROR,
                               NUVASHALAUNCHER_MODPACK_ERROR_ARCHIVE,
                               "corrupted archive: %s", archive_error_string (a));
      archive_read_free (a);
      return;
    }

  archive_read_free (a);

  import_packwiz_index_folder (r->staging_dir, NUVASHALAUNCHER_CONTENT_MOD, "mods");
  import_packwiz_index_folder (r->staging_dir, NUVASHALAUNCHER_CONTENT_RESOURCE_PACK, "resourcepacks");
  import_packwiz_index_folder (r->staging_dir, NUVASHALAUNCHER_CONTENT_SHADER_PACK, "shaderpacks");

  if (r->cfg.managed_pack_type != NULL &&
      r->cfg.managed_pack_id != NULL && r->cfg.managed_pack_id[0] != '\0' &&
      r->cfg.managed_pack_version_id != NULL && r->cfg.managed_pack_version_id[0] != '\0' &&
      (g_str_equal (r->cfg.managed_pack_type, "flame") ||
       g_str_equal (r->cfg.managed_pack_type, "modrinth")))
    {
      NuvashaLauncherModpackMetadata meta = {
        .provider = (char *) (g_str_equal (r->cfg.managed_pack_type, "flame") ? "CurseForge" : "Modrinth"),
        .name = r->cfg.managed_pack_name,
        .project_id = r->cfg.managed_pack_id,
        .version_id = r->cfg.managed_pack_version_id,
        .version_name = r->cfg.managed_pack_version_name,
      };
      nuvashalauncher_modpack_metadata_write (r->staging_dir, &meta, NULL);
    }

  g_task_return_boolean (task, TRUE);
}

void
nuvashalauncher_modpack_import_prism_zip_async (NuvashaLauncherInstanceManager *manager,
                                                const char                     *zip_path,
                                                const char                     *instances_root,
                                                GCancellable                   *cancellable,
                                                GAsyncReadyCallback             callback,
                                                gpointer                        user_data)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (manager));
  g_return_if_fail (zip_path != NULL && *zip_path != '\0');

  g_autoptr (GTask) task = g_task_new (manager, cancellable, callback, user_data);
  PrismStageResult *r = g_new0 (PrismStageResult, 1);
  r->zip_path = g_strdup (zip_path);
  r->instances_root = g_strdup (instances_root);
  g_task_set_task_data (task, r, prism_stage_result_free);
  g_task_run_in_thread (task, prism_import_stage_thread);
}

NuvashaLauncherInstance *
nuvashalauncher_modpack_import_prism_zip_finish (NuvashaLauncherInstanceManager  *manager,
                                                 GAsyncResult                    *result,
                                                 GError                         **error)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (manager), NULL);
  g_return_val_if_fail (G_IS_TASK (result), NULL);
  g_return_val_if_fail (error == NULL || *error == NULL, NULL);

  if (!g_task_propagate_boolean (G_TASK (result), error))
    return NULL;

  PrismStageResult *r = g_task_get_task_data (G_TASK (result));
  g_autoptr (NuvashaLauncherInstance) instance =
    nuvashalauncher_instance_manager_create (manager, r->name, r->instances_root,
                                             r->mc_version, r->loader, r->loader_version, error);
  if (instance == NULL)
    return NULL;

  g_autofree char *dest_dir = NULL;
  g_object_get (instance, "directory", &dest_dir, NULL);

  g_autoptr (GFile) src_file = g_file_new_for_path (r->staging_dir);
  g_autoptr (GFile) dst_file = g_file_new_for_path (dest_dir);
  if (!nuvashalauncher_fs_copy_tree (src_file, dst_file, NULL, error))
    {
      cleanup_failed_prism_instance (manager, instance, dest_dir);
      return NULL;
    }

  gboolean meta_changed = FALSE;
  if (r->cfg.override_memory && r->cfg.max_mem_alloc > 0)
    {
      g_object_set (instance, "memory-mib", r->cfg.max_mem_alloc, NULL);
      meta_changed = TRUE;
    }
  if (r->cfg.override_java_args && r->cfg.jvm_args != NULL && r->cfg.jvm_args[0] != '\0')
    {
      g_object_set (instance, "jvm-args", r->cfg.jvm_args, NULL);
      meta_changed = TRUE;
    }
  if (r->extracted_icon_rel != NULL)
    {
      g_autofree char *icon_path = g_build_filename (dest_dir, r->extracted_icon_rel, NULL);
      g_object_set (instance, "icon", icon_path, NULL);
      meta_changed = TRUE;
    }
  if (meta_changed)
    nuvashalauncher_instance_manager_save (manager, NULL);

  return g_steal_pointer (&instance);
}
