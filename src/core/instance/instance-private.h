/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_INSTANCE_PRIVATE_H
#define NUVASHALAUNCHER_INSTANCE_PRIVATE_H
#include "instance.h"

GBytes *instance_icon_png (const char *path, GError **error);
gboolean instance_icon_has_extension (const char *name);

#define INSTANCE_SCHEMA_VERSION 1

/* Longest sanitized instance name in bytes, so that the directory leaf
 * "<name>-<short id>" always fits into a file name. */
#define NUVASHALAUNCHER_INSTANCE_MAX_NAME_BYTES 64

/* Default JVM arguments of a new instance: none. The version document
 * already carries the heap the game needs, and a guess that is wrong for
 * a machine the user never asked about is worse than nothing. */
#define DEFAULT_JVM_ARGS ""


struct _NuvashaLauncherInstance
{
  GObject parent_instance;
  char *id;
  char *name;
  char *name_key; /* Cached casefold of the normalized name. */
  char *directory;
  char *minecraft_version;
  NuvashaLauncherLoader loader;
  char *loader_version;
  char *icon;
  gboolean unavailable;
  gboolean unknown_identity;
  gboolean pending_default_icon;
  char *java_path;
  char *jvm_args;
  guint memory_mib;
  guint min_memory_mib;
  guint permgen_mib;
  char *account_id;
  guint game_width;
  guint game_height;
  gint game_fullscreen; /* -1 = global default, 0 = windowed, 1 = fullscreen */
  gint use_dedicated_gpu; /* -1 = global default, 0 = off, 1 = on */
  gint use_gamemode;      /* -1 = global default, 0 = off, 1 = on */
  gint use_mangohud;      /* -1 = global default, 0 = off, 1 = on */
  guint64 play_seconds;
  gint64 last_played_at;
  gint64 created_at;
  guint launch_count;
  guint crash_count;
  GHashTable *components;
};
#endif
