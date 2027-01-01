/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "saved-games.h"
#include "instance/instance.h"
#include "nbt.h"

void
nuvashalauncher_world_entry_free (NuvashaLauncherWorldEntry *w)
{
  if (w == NULL)
    return;
  g_free (w->folder_name);
  g_free (w->path);
  g_free (w->level_dat_path);
  g_free (w->icon_path);
  g_free (w->name);
  g_free (w->mc_version);
  g_free (w->search_key);
  g_free (w);
}

void
nuvashalauncher_server_entry_free (NuvashaLauncherServerEntry *s)
{
  if (s == NULL)
    return;
  g_free (s->name);
  g_free (s->ip);
  g_free (s->icon_b64);
  g_free (s->search_key);
  g_free (s);
}

static NuvashaLauncherWorldEntry *
read_world (const char *saves_dir, const char *folder_name, gboolean folders_only)
{
  g_autofree char *world_path = g_build_filename (saves_dir, folder_name, NULL);
  g_autofree char *level_dat = g_build_filename (world_path, NUVASHALAUNCHER_WORLD_LEVEL_FILE, NULL);

  if (!g_file_test (world_path, G_FILE_TEST_IS_DIR) ||
      !g_file_test (level_dat, G_FILE_TEST_IS_REGULAR))
    return NULL;

  NuvashaLauncherWorldEntry *w = g_new0 (NuvashaLauncherWorldEntry, 1);
  w->folder_name = g_strdup (folder_name);
  w->path = g_steal_pointer (&world_path);
  w->level_dat_path = g_steal_pointer (&level_dat);
  if (folders_only)
    return w;
  w->game_type = -1;

  g_autofree char *icon = g_build_filename (w->path, NUVASHALAUNCHER_WORLD_ICON_FILE, NULL);
  if (g_file_test (icon, G_FILE_TEST_IS_REGULAR))
    w->icon_path = g_steal_pointer (&icon);

  g_autoptr (NuvashaLauncherNbtTag) root =
    nuvashalauncher_nbt_parse_file (w->level_dat_path, NULL);
  NuvashaLauncherNbtTag *data =
    root != NULL ? nuvashalauncher_nbt_compound_get (root, "Data") : NULL;

  if (data != NULL)
    {
      const char *lvl = nuvashalauncher_nbt_compound_get_string (data, "LevelName");
      w->name = g_strdup (lvl != NULL && *lvl != '\0' ? lvl : folder_name);
      w->game_type = nuvashalauncher_nbt_compound_get_int (data, "GameType", -1);
      w->hardcore = nuvashalauncher_nbt_compound_get_byte (data, "hardcore", 0) != 0;
      w->allow_commands = nuvashalauncher_nbt_compound_get_byte (data, "allowCommands", 0) != 0;
      w->last_played = nuvashalauncher_nbt_compound_get_long (data, "LastPlayed", 0);

      NuvashaLauncherNbtTag *ver = nuvashalauncher_nbt_compound_get (data, "Version");
      if (ver != NULL)
        {
          const char *vname = nuvashalauncher_nbt_compound_get_string (ver, "Name");
          if (vname != NULL && *vname != '\0')
            w->mc_version = g_strdup (vname);
        }

      NuvashaLauncherNbtTag *wgs =
        nuvashalauncher_nbt_compound_get (data, "WorldGenSettings");
      if (wgs != NULL && nuvashalauncher_nbt_compound_get (wgs, "seed") != NULL)
        {
          w->seed = nuvashalauncher_nbt_compound_get_long (wgs, "seed", 0);
          w->has_seed = TRUE;
        }
      else if (nuvashalauncher_nbt_compound_get (data, "RandomSeed") != NULL)
        {
          w->seed = nuvashalauncher_nbt_compound_get_long (data, "RandomSeed", 0);
          w->has_seed = TRUE;
        }
    }
  else
    {
      w->name = g_strdup (folder_name);
    }

  return w;
}

GPtrArray *
nuvashalauncher_read_worlds (const char *saves_dir, gboolean folders_only,
                            GCancellable *cancellable)
{
  GPtrArray *worlds = g_ptr_array_new_with_free_func ((GDestroyNotify) nuvashalauncher_world_entry_free);
  g_autoptr (GDir) dir = saves_dir ? g_dir_open (saves_dir, 0, NULL) : NULL;
  const char *name;
  while (dir && !g_cancellable_is_cancelled (cancellable) && (name = g_dir_read_name (dir)))
    {
      NuvashaLauncherWorldEntry *world = read_world (saves_dir, name, folders_only);
      if (world)
        g_ptr_array_add (worlds, world);
    }
  return worlds;
}

GPtrArray *
nuvashalauncher_read_servers (const char *path, GCancellable *cancellable)
{
  GPtrArray *servers = nuvashalauncher_read_servers_checked (path, cancellable, NULL);
  return servers ? servers : g_ptr_array_new_with_free_func ((GDestroyNotify) nuvashalauncher_server_entry_free);
}

GPtrArray *
nuvashalauncher_read_servers_checked (const char *path, GCancellable *cancellable, GError **error)
{
  g_autoptr (GPtrArray) servers =
    g_ptr_array_new_with_free_func ((GDestroyNotify) nuvashalauncher_server_entry_free);

  if (path != NULL && (g_file_test (path, G_FILE_TEST_EXISTS) || errno != ENOENT))
    {
      g_autoptr (NuvashaLauncherNbtTag) root =
        nuvashalauncher_nbt_parse_file (path, error);
      if (root == NULL)
        return NULL;
      GPtrArray *items = nuvashalauncher_nbt_compound_get_list (root, "servers");
      if (items == NULL)
        {
          g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "Missing server list");
          return NULL;
        }
      for (guint i = 0; i < items->len; i++)
        {
          NuvashaLauncherNbtTag *c = g_ptr_array_index (items, i);
          if (g_cancellable_is_cancelled (cancellable))
            break;
          if (c->type != NUVASHALAUNCHER_NBT_COMPOUND)
            continue;

          NuvashaLauncherServerEntry *s = g_new0 (NuvashaLauncherServerEntry, 1);
          s->name = g_strdup (nuvashalauncher_nbt_compound_get_string (c, "name"));
          s->ip = g_strdup (nuvashalauncher_nbt_compound_get_string (c, "ip"));
          s->icon_b64 = g_strdup (nuvashalauncher_nbt_compound_get_string (c, "icon"));
          s->has_accept_textures =
            nuvashalauncher_nbt_compound_get (c, "acceptTextures") != NULL;
          s->accept_textures =
            nuvashalauncher_nbt_compound_get_byte (c, "acceptTextures", 0);
          s->has_hidden = nuvashalauncher_nbt_compound_get (c, "hidden") != NULL;
          s->hidden = nuvashalauncher_nbt_compound_get_byte (c, "hidden", 0);
          g_ptr_array_add (servers, s);
        }
    }

  return g_steal_pointer (&servers);
}
