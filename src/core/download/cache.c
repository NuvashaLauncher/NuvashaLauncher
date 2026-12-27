/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#define _GNU_SOURCE

#include "cache.h"
#include "util/fs.h"
#include "util/task.h"

#include <glib/gstdio.h>
#include <sys/stat.h>

#define CACHE_SUBDIR "nuvashalauncher"
#define CACHE_API_MAX_BYTES (64u * 1024u * 1024u)
#define CACHE_ICONS_MAX_BYTES (64u * 1024u * 1024u)
#define CACHE_VERSIONS_MAX_BYTES (32u * 1024u * 1024u)
#define CACHE_CAPES_MAX_BYTES (64u * 1024u * 1024u)
#define CACHE_JAVA_INDEX_MAX_BYTES (4u * 1024u * 1024u)
#define CACHE_FILES_MAX_BYTES (512u * 1024u * 1024u)
#define CACHE_ICONS_MAX_AGE_SECONDS (30 * 24 * 60 * 60)
#define CACHE_VERSIONS_MAX_AGE_SECONDS (30 * 24 * 60 * 60)
#define CACHE_CAPES_MAX_AGE_SECONDS (30 * 24 * 60 * 60)
#define CACHE_PRUNE_MIN_INTERVAL_SECONDS (6 * 60 * 60)
#define CACHE_PRUNE_STAMP_NAME ".last-prune"

static const char *
cache_provider_subdir (NuvashaLauncherCacheProvider provider)
{
  switch (provider)
    {
    case NUVASHALAUNCHER_CACHE_PROVIDER_MODRINTH:
      return "modrinth";
    case NUVASHALAUNCHER_CACHE_PROVIDER_CURSEFORGE:
      return "curseforge";
    case NUVASHALAUNCHER_CACHE_PROVIDER_DEFAULT:
    default:
      return NULL;
    }
}

char *
nuvashalauncher_cache_get_root_directory (void)
{
  return g_build_filename (g_get_user_cache_dir (), CACHE_SUBDIR, NULL);
}

static char *
cache_directory (const char *child)
{
  return g_build_filename (g_get_user_cache_dir (), CACHE_SUBDIR, child, NULL);
}

static char *
cache_provider_directory (NuvashaLauncherCacheProvider provider, const char *child)
{
  const char *subdir = cache_provider_subdir (provider);

  if (subdir != NULL)
    return g_build_filename (g_get_user_cache_dir (), CACHE_SUBDIR, subdir, child, NULL);
  return cache_directory (child);
}

char *
nuvashalauncher_cache_get_provider_api_directory (NuvashaLauncherCacheProvider provider)
{
  return cache_provider_directory (provider, "api");
}

char *
nuvashalauncher_cache_get_provider_files_directory (NuvashaLauncherCacheProvider provider)
{
  return cache_provider_directory (provider, "files");
}

char *
nuvashalauncher_cache_get_api_directory (void)
{
  return nuvashalauncher_cache_get_provider_api_directory (NUVASHALAUNCHER_CACHE_PROVIDER_DEFAULT);
}

char *
nuvashalauncher_cache_get_files_directory (void)
{
  return nuvashalauncher_cache_get_provider_files_directory (NUVASHALAUNCHER_CACHE_PROVIDER_DEFAULT);
}

char *
nuvashalauncher_cache_get_versions_directory (void)
{
  return cache_directory ("versions");
}

char *
nuvashalauncher_cache_get_images_external_directory (void)
{
  return g_build_filename (g_get_user_cache_dir (), CACHE_SUBDIR, "images", "external", NULL);
}

char *
nuvashalauncher_cache_get_images_local_directory (void)
{
  return g_build_filename (g_get_user_cache_dir (), CACHE_SUBDIR, "images", "local", NULL);
}

char *
nuvashalauncher_cache_get_capes_directory (void)
{
  return g_build_filename (g_get_user_cache_dir (), CACHE_SUBDIR, "images", "capes", NULL);
}

char *
nuvashalauncher_cache_get_java_file (void)
{
  return cache_directory ("java-cache.json");
}

static NuvashaLauncherTaskScope *
cache_clear_async (const char *path, GAsyncReadyCallback callback,
                   gpointer user_data)
{
  return nuvashalauncher_fs_remove_tree_async (path, callback, user_data);
}

NuvashaLauncherTaskScope *
nuvashalauncher_cache_clear_all_async (GAsyncReadyCallback callback, gpointer user_data)
{
  g_autofree char *path = nuvashalauncher_cache_get_root_directory ();
  return cache_clear_async (path, callback, user_data);
}

typedef struct
{
  char *path;
  guint64 size;
  gint64 mtime;
} PruneEntry;

static void
prune_entry_free (gpointer data)
{
  PruneEntry *entry = data;

  if (entry == NULL)
    return;
  g_free (entry->path);
  g_free (entry);
}

static int
prune_entry_compare_oldest (gconstpointer a, gconstpointer b)
{
  const PruneEntry *ea = *(const PruneEntry * const *) a;
  const PruneEntry *eb = *(const PruneEntry * const *) b;

  if (ea->mtime < eb->mtime)
    return -1;
  if (ea->mtime > eb->mtime)
    return 1;
  return 0;
}

static void
prune_directory (const char   *directory,
                 gint64        max_age_seconds,
                 guint64       max_bytes,
                 GCancellable *cancellable)
{
  GDir *dir = g_dir_open (directory, 0, NULL);
  const char *name = NULL;
  g_autoptr (GPtrArray) entries =
    g_ptr_array_new_with_free_func (prune_entry_free);
  guint64 total_bytes = 0;
  gint64 now = g_get_real_time () / G_USEC_PER_SEC;

  if (dir == NULL)
    return;

  while (!g_cancellable_is_cancelled (cancellable) &&
         (name = g_dir_read_name (dir)) != NULL)
    {
      g_autofree char *path = g_build_filename (directory, name, NULL);
      GStatBuf st;

      if (g_lstat (path, &st) != 0 || !S_ISREG (st.st_mode))
        continue;

      /* Skip active temporary files unless they are stale orphans (> 1 hour). */
      if (g_str_has_prefix (name, ".nuvashalauncher-") &&
          now - (gint64) st.st_mtime < 3600)
        continue;

      if (max_age_seconds > 0 && now - (gint64) st.st_mtime > max_age_seconds)
        {
          g_unlink (path);
          continue;
        }

      PruneEntry *entry = g_new0 (PruneEntry, 1);
      entry->path = g_steal_pointer (&path);
      entry->size = st.st_size > 0 ? (guint64) st.st_size : 0;
      entry->mtime = (gint64) st.st_mtime;
      total_bytes += entry->size;
      g_ptr_array_add (entries, entry);
    }
  g_dir_close (dir);

  if (max_bytes > 0 && total_bytes > max_bytes &&
      !g_cancellable_is_cancelled (cancellable))
    {
      g_ptr_array_sort (entries, prune_entry_compare_oldest);
      for (guint i = 0; i < entries->len && total_bytes > max_bytes; i++)
        {
          PruneEntry *entry = g_ptr_array_index (entries, i);
          if (g_unlink (entry->path) == 0)
            total_bytes -= MIN (total_bytes, entry->size);
        }
    }
}

typedef struct
{
  gint64 api_max_age_seconds;
  NuvashaLauncherTaskScope *scope;
} CachePruneData;

static void
cache_prune_data_free (CachePruneData *data)
{
  if (data == NULL)
    return;
  g_clear_pointer (&data->scope, nuvashalauncher_task_scope_unref);
  g_free (data);
}

static void
cache_prune_thread (GTask        *task G_GNUC_UNUSED,
                    gpointer      source_object G_GNUC_UNUSED,
                    gpointer      task_data,
                    GCancellable *cancellable)
{
  CachePruneData *data = task_data;
  g_autofree char *api_dir = nuvashalauncher_cache_get_api_directory ();
  g_autofree char *modrinth_api_dir =
    nuvashalauncher_cache_get_provider_api_directory (NUVASHALAUNCHER_CACHE_PROVIDER_MODRINTH);
  g_autofree char *curseforge_api_dir =
    nuvashalauncher_cache_get_provider_api_directory (NUVASHALAUNCHER_CACHE_PROVIDER_CURSEFORGE);
  g_autofree char *images_external_dir = nuvashalauncher_cache_get_images_external_directory ();
  g_autofree char *images_local_dir = nuvashalauncher_cache_get_images_local_directory ();
  g_autofree char *versions_dir = nuvashalauncher_cache_get_versions_directory ();
  g_autofree char *capes_dir = nuvashalauncher_cache_get_capes_directory ();
  g_autofree char *java_cache_file = nuvashalauncher_cache_get_java_file ();
  g_autofree char *files_dir = nuvashalauncher_cache_get_files_directory ();
  g_autofree char *modrinth_files_dir =
    nuvashalauncher_cache_get_provider_files_directory (NUVASHALAUNCHER_CACHE_PROVIDER_MODRINTH);
  g_autofree char *curseforge_files_dir =
    nuvashalauncher_cache_get_provider_files_directory (NUVASHALAUNCHER_CACHE_PROVIDER_CURSEFORGE);
  gint64 api_max_age = data->api_max_age_seconds > 0 ? data->api_max_age_seconds : 3600;

  prune_directory (api_dir, api_max_age, CACHE_API_MAX_BYTES, cancellable);
  prune_directory (modrinth_api_dir, api_max_age, CACHE_API_MAX_BYTES, cancellable);
  prune_directory (curseforge_api_dir, api_max_age, CACHE_API_MAX_BYTES, cancellable);
  prune_directory (images_external_dir, CACHE_ICONS_MAX_AGE_SECONDS,
                   CACHE_ICONS_MAX_BYTES, cancellable);
  prune_directory (images_local_dir, CACHE_ICONS_MAX_AGE_SECONDS,
                   CACHE_ICONS_MAX_BYTES, cancellable);
  prune_directory (versions_dir, CACHE_VERSIONS_MAX_AGE_SECONDS,
                   CACHE_VERSIONS_MAX_BYTES, cancellable);
  prune_directory (capes_dir, CACHE_CAPES_MAX_AGE_SECONDS,
                   CACHE_CAPES_MAX_BYTES, cancellable);
  {
    GStatBuf st;
    gint64 now = g_get_real_time () / G_USEC_PER_SEC;

    if (!g_cancellable_is_cancelled (cancellable) &&
        g_lstat (java_cache_file, &st) == 0 && S_ISREG (st.st_mode) &&
        ((now - (gint64) st.st_mtime > CACHE_ICONS_MAX_AGE_SECONDS) ||
         (st.st_size > 0 && (guint64) st.st_size > CACHE_JAVA_INDEX_MAX_BYTES)))
      g_unlink (java_cache_file);
  }
  prune_directory (files_dir, 0, CACHE_FILES_MAX_BYTES, cancellable);
  prune_directory (modrinth_files_dir, 0, CACHE_FILES_MAX_BYTES, cancellable);
  prune_directory (curseforge_files_dir, 0, CACHE_FILES_MAX_BYTES, cancellable);

  if (!g_cancellable_is_cancelled (cancellable))
    {
      g_autofree char *cache_dir = nuvashalauncher_cache_get_root_directory ();
      g_autofree char *stamp_path = g_build_filename (cache_dir, CACHE_PRUNE_STAMP_NAME, NULL);

      if (nuvashalauncher_fs_make_directory (cache_dir, 0755, NULL))
        nuvashalauncher_fs_replace_contents (stamp_path, "", 0, 0644, NULL);
    }

  if (!nuvashalauncher_task_scope_return_error_if_cancelled (data->scope))
    nuvashalauncher_task_scope_return_boolean (data->scope, TRUE);

  /* Break the scope -> task -> task_data -> scope cycle before returning to GLib. */
  g_clear_pointer (&data->scope, nuvashalauncher_task_scope_unref);
}

NuvashaLauncherTaskScope *
nuvashalauncher_cache_prune_async (gint64              api_max_age_seconds,
                                 GAsyncReadyCallback callback,
                                 gpointer            user_data)
{
  g_autoptr (NuvashaLauncherTaskScope) scope =
    nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
  GTask *task = nuvashalauncher_task_scope_task (scope);
  CachePruneData *data = g_new0 (CachePruneData, 1);

  data->api_max_age_seconds = api_max_age_seconds;
  data->scope = nuvashalauncher_task_scope_ref (scope);
  g_task_set_task_data (task, data, (GDestroyNotify) cache_prune_data_free);
  g_task_run_in_thread (task, cache_prune_thread);
  return g_steal_pointer (&scope);
}

NuvashaLauncherTaskScope *
nuvashalauncher_cache_prune_if_due_async (gint64              api_max_age_seconds,
                                          GAsyncReadyCallback callback,
                                          gpointer            user_data)
{
  g_autofree char *stamp_path = cache_directory (CACHE_PRUNE_STAMP_NAME);
  GStatBuf st;

  if (g_lstat (stamp_path, &st) == 0 && S_ISREG (st.st_mode))
    {
      gint64 now = g_get_real_time () / G_USEC_PER_SEC;

      if (now >= (gint64) st.st_mtime &&
          (now - (gint64) st.st_mtime) < CACHE_PRUNE_MIN_INTERVAL_SECONDS)
        {
          if (callback == NULL)
            return NULL;

          g_autoptr (NuvashaLauncherTaskScope) scope =
            nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
          nuvashalauncher_task_scope_return_boolean (scope, FALSE);
          return g_steal_pointer (&scope);
        }
    }

  return nuvashalauncher_cache_prune_async (api_max_age_seconds, callback, user_data);
}
