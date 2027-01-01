/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#pragma once

#include <gio/gio.h>

typedef struct {
  char *folder_name;
  char *path;
  char *level_dat_path;
  char *icon_path;
  char *name;
  char *mc_version;
  char *search_key;
  gint32 game_type;
  gboolean hardcore;
  gboolean allow_commands;
  gint64 last_played;
  gint64 seed;
  gboolean has_seed;
} NuvashaLauncherWorldEntry;

typedef struct {
  char *name;
  char *ip;
  char *icon_b64;
  char *search_key;
  gint8 accept_textures; /* 1=always, 0=never, absent=ask */
  gboolean has_accept_textures;
  gint8 hidden;
  gboolean has_hidden;
} NuvashaLauncherServerEntry;

void nuvashalauncher_world_entry_free (NuvashaLauncherWorldEntry *world);
void nuvashalauncher_server_entry_free (NuvashaLauncherServerEntry *server);

/* Folder completion skips the potentially expensive level.dat parse. */
GPtrArray *nuvashalauncher_read_worlds (const char *saves_dir, gboolean folders_only,
                                      GCancellable *cancellable);
GPtrArray *nuvashalauncher_read_servers_checked (const char *path, GCancellable *cancellable, GError **error);
GPtrArray *nuvashalauncher_read_servers (const char *path, GCancellable *cancellable);
