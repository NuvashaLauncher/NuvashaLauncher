/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_CACHE_H
#define NUVASHALAUNCHER_CACHE_H

#include <gio/gio.h>
#include "util/task.h"

G_BEGIN_DECLS

typedef enum {
  NUVASHALAUNCHER_CACHE_PROVIDER_DEFAULT = 0,
  NUVASHALAUNCHER_CACHE_PROVIDER_MODRINTH,
  NUVASHALAUNCHER_CACHE_PROVIDER_CURSEFORGE
} NuvashaLauncherCacheProvider;

char *nuvashalauncher_cache_get_root_directory (void);
char *nuvashalauncher_cache_get_api_directory (void);
char *nuvashalauncher_cache_get_files_directory (void);
char *nuvashalauncher_cache_get_provider_api_directory (NuvashaLauncherCacheProvider provider);
char *nuvashalauncher_cache_get_provider_files_directory (NuvashaLauncherCacheProvider provider);
char *nuvashalauncher_cache_get_versions_directory (void);
char *nuvashalauncher_cache_get_images_external_directory (void);
char *nuvashalauncher_cache_get_images_local_directory (void);
char *nuvashalauncher_cache_get_capes_directory (void);
char *nuvashalauncher_cache_get_java_file (void);

/* Removes the contents of the global nuvashalauncher cache tree. It never traverses
 * instance directories, so installed content and its metadata indexes stay
 * untouched. The callback receives a GTask boolean result. */
NuvashaLauncherTaskScope *nuvashalauncher_cache_clear_all_async (GAsyncReadyCallback callback,
                                         gpointer            user_data);

/* Prunes expired or oversized entries from the global cache tree
 * (provider and shared api/files, images/{external,local,capes}, versions,
 * and java-cache.json) in a background thread. */
NuvashaLauncherTaskScope *nuvashalauncher_cache_prune_async (gint64              api_max_age_seconds,
                                         GAsyncReadyCallback callback,
                                         gpointer            user_data);

/* Like nuvashalauncher_cache_prune_async(), but skips the directory walk when
 * a prune already completed within the cooldown window. Returns NULL when
 * skipped and @callback is NULL; otherwise completes with FALSE. */
NuvashaLauncherTaskScope *nuvashalauncher_cache_prune_if_due_async (gint64              api_max_age_seconds,
                                                                    GAsyncReadyCallback callback,
                                                                    gpointer            user_data);

G_END_DECLS

#endif /* NUVASHALAUNCHER_CACHE_H */
