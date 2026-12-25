/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Persistent stat-keyed cache for Java installation probes. */
#define _GNU_SOURCE

#include "java-private.h"
#include "util/fs.h"
#include "util/json.h"

#include <gio/gio.h>
#include <json-glib/json-glib.h>
#include <string.h>
#include <sys/stat.h>

typedef struct
{
  NuvashaLauncherJava *java;
  dev_t dev;
  ino_t ino;
  off_t size;
  time_t mtime_sec;
  long mtime_nsec;
} ProbeCacheEntry;

struct _NuvashaLauncherJavaProbeCache
{
  GMutex lock;
  GHashTable *entries;
  gboolean loaded;
  gboolean dirty;
};

#define JAVA_PROBE_CACHE_VERSION 3

static NuvashaLauncherJava *
java_copy (const NuvashaLauncherJava *src)
{
  NuvashaLauncherJava *copy = g_new0 (NuvashaLauncherJava, 1);

  copy->executable = g_strdup (src->executable);
  copy->arch = g_strdup (src->arch);
  copy->version = g_strdup (src->version);
  copy->vendor = g_strdup (src->vendor);
  copy->major_version = src->major_version;
  copy->headless = src->headless;
  return copy;
}

static void
probe_cache_entry_free (gpointer data)
{
  ProbeCacheEntry *entry = data;

  if (entry == NULL)
    return;
  nuvashalauncher_java_free (entry->java);
  g_free (entry);
}

NuvashaLauncherJavaProbeCache *
nuvashalauncher_java_probe_cache_new (void)
{
  NuvashaLauncherJavaProbeCache *cache = g_new0 (NuvashaLauncherJavaProbeCache, 1);

  g_mutex_init (&cache->lock);
  return cache;
}

void
nuvashalauncher_java_probe_cache_free (NuvashaLauncherJavaProbeCache *cache)
{
  if (cache == NULL)
    return;
  g_clear_pointer (&cache->entries, g_hash_table_unref);
  g_mutex_clear (&cache->lock);
  g_free (cache);
}

void
nuvashalauncher_java_probe_cache_reset (NuvashaLauncherJavaProbeCache *cache)
{
  g_return_if_fail (cache != NULL);

  g_mutex_lock (&cache->lock);
  g_clear_pointer (&cache->entries, g_hash_table_unref);
  cache->loaded = FALSE;
  cache->dirty = FALSE;
  g_mutex_unlock (&cache->lock);
}

NuvashaLauncherJavaProbeCache *
nuvashalauncher_java_probe_cache_get_default (void)
{
  static gsize init_once = 0;

  if (g_once_init_enter (&init_once))
    {
      NuvashaLauncherJavaProbeCache *cache = nuvashalauncher_java_probe_cache_new ();
      g_once_init_leave (&init_once, (gsize) cache);
    }
  return (NuvashaLauncherJavaProbeCache *) init_once;
}

static gboolean
probe_cache_stat (const char *executable, struct stat *st)
{
  g_autofree char *resolved = NULL;
  const char *target = executable;

  if (executable == NULL || *executable == '\0')
    return FALSE;

  if (strchr (executable, G_DIR_SEPARATOR) == NULL)
    {
      resolved = g_find_program_in_path (executable);
      if (resolved == NULL)
        return FALSE;
      target = resolved;
    }

  return stat (target, st) == 0 && S_ISREG (st->st_mode);
}

char *
nuvashalauncher_java_probe_cache_file_path (void)
{
  return g_build_filename (g_get_user_cache_dir (), "nuvashalauncher",
                           "java-cache.json", NULL);
}

#define json_object_get_int_checked(obj, name, out) nuvashalauncher_json_object_try_get_int ((obj), (name), (out))
#define json_object_get_string_checked(obj, name) nuvashalauncher_json_object_get_string ((obj), (name))
#define json_object_get_bool_checked(obj, name, fb) nuvashalauncher_json_object_get_boolean ((obj), (name), (fb))

static void
probe_cache_ensure_loaded_locked (NuvashaLauncherJavaProbeCache *cache,
                                  const char                    *cache_path)
{
  if (cache->loaded)
    return;

  cache->loaded = TRUE;
  if (cache->entries == NULL)
    cache->entries = g_hash_table_new_full (g_str_hash, g_str_equal,
                                            g_free, probe_cache_entry_free);

  g_autofree char *owned_path =
    cache_path == NULL ? nuvashalauncher_java_probe_cache_file_path () : NULL;
  const char *path = cache_path != NULL ? cache_path : owned_path;
  g_autofree char *contents = NULL;
  gsize length = 0;
  if (!nuvashalauncher_fs_get_contents_within (path,
                                               NUVASHALAUNCHER_FS_MAX_CONTENT_INDEX_SIZE,
                                               &contents, &length, NULL))
    return;

  g_autoptr (JsonParser) parser = json_parser_new ();
  if (!json_parser_load_from_data (parser, contents, (gssize) length, NULL))
    return;

  JsonNode *root = json_parser_get_root (parser);
  if (root == NULL || !JSON_NODE_HOLDS_OBJECT (root))
    return;

  JsonObject *root_obj = json_node_get_object (root);
  gint64 schema_version = 0;
  if (!json_object_get_int_checked (root_obj, "schema_version", &schema_version) ||
      schema_version != 1 ||
      !json_object_has_member (root_obj, "entries"))
    return;

  JsonNode *entries_node = json_object_get_member (root_obj, "entries");
  if (entries_node == NULL || !JSON_NODE_HOLDS_OBJECT (entries_node))
    return;

  JsonObject *entries = json_node_get_object (entries_node);
  JsonObjectIter iter;
  const char *exec_key = NULL;
  JsonNode *val_node = NULL;

  json_object_iter_init (&iter, entries);
  while (json_object_iter_next (&iter, &exec_key, &val_node))
    {
      gint64 dev = 0, ino = 0, size = 0, mtime_sec = 0, mtime_nsec = 0, major = 0;
      const char *arch = NULL;
      const char *vendor = NULL;

      if (exec_key == NULL || *exec_key == '\0' ||
          val_node == NULL || !JSON_NODE_HOLDS_OBJECT (val_node))
        continue;

      JsonObject *obj = json_node_get_object (val_node);
      if (!json_object_get_int_checked (obj, "dev", &dev) ||
          !json_object_get_int_checked (obj, "ino", &ino) ||
          !json_object_get_int_checked (obj, "size", &size) ||
          !json_object_get_int_checked (obj, "mtime_sec", &mtime_sec) ||
          !json_object_get_int_checked (obj, "mtime_nsec", &mtime_nsec) ||
          !json_object_get_int_checked (obj, "major_version", &major))
        continue;

      NuvashaLauncherJava *java = g_new0 (NuvashaLauncherJava, 1);
      java->executable = g_strdup (exec_key);
      java->major_version = (int) major;
      arch = json_object_get_string_checked (obj, "arch");
      if (arch != NULL)
        java->arch = g_strdup (arch);
      java->version = g_strdup (json_object_get_string_checked (obj, "runtime_version"));
      vendor = json_object_get_string_checked (obj, "vendor");
      if (vendor != NULL)
        java->vendor = g_strdup (vendor);
      java->headless = json_object_get_bool_checked (obj, "headless", FALSE);

      ProbeCacheEntry *entry = g_new0 (ProbeCacheEntry, 1);
      entry->java = java;
      entry->dev = (dev_t) dev;
      entry->ino = (ino_t) ino;
      entry->size = (off_t) size;
      entry->mtime_sec = (time_t) mtime_sec;
      entry->mtime_nsec = (long) mtime_nsec;

      g_hash_table_replace (cache->entries, g_strdup (exec_key), entry);
    }
}

static gint
cmp_cache_keys (gconstpointer a, gconstpointer b)
{
  const char *sa = *(const char *const *) a;
  const char *sb = *(const char *const *) b;
  return g_strcmp0 (sa, sb);
}

void
nuvashalauncher_java_probe_cache_save_in (NuvashaLauncherJavaProbeCache *cache,
                                          const char                    *cache_path)
{
  g_autofree char *data = NULL;
  gsize len = 0;

  g_return_if_fail (cache != NULL);

  g_mutex_lock (&cache->lock);
  if (!cache->dirty || cache->entries == NULL)
    {
      g_mutex_unlock (&cache->lock);
      return;
    }

  g_autoptr (JsonBuilder) builder = json_builder_new ();
  json_builder_begin_object (builder);
  json_builder_set_member_name (builder, "schema_version");
  json_builder_add_int_value (builder, 1);
  json_builder_set_member_name (builder, "entries");
  json_builder_begin_object (builder);

  g_autoptr (GPtrArray) sorted_keys = g_ptr_array_new ();
  GHashTableIter iter;
  gpointer key = NULL;
  gpointer value = NULL;
  g_hash_table_iter_init (&iter, cache->entries);
  while (g_hash_table_iter_next (&iter, &key, &value))
    {
      if (key != NULL && value != NULL)
        g_ptr_array_add (sorted_keys, key);
    }
  g_ptr_array_sort (sorted_keys, cmp_cache_keys);

  for (guint i = 0; i < sorted_keys->len; i++)
    {
      const char *exec_key = g_ptr_array_index (sorted_keys, i);
      const ProbeCacheEntry *entry = g_hash_table_lookup (cache->entries, exec_key);
      if (entry == NULL || entry->java == NULL)
        continue;
      if (strchr (exec_key, G_DIR_SEPARATOR) != NULL &&
          !g_file_test (exec_key, G_FILE_TEST_IS_REGULAR))
        continue;

      json_builder_set_member_name (builder, exec_key);
      json_builder_begin_object (builder);
      json_builder_set_member_name (builder, "dev");
      json_builder_add_int_value (builder, (gint64) entry->dev);
      json_builder_set_member_name (builder, "ino");
      json_builder_add_int_value (builder, (gint64) entry->ino);
      json_builder_set_member_name (builder, "size");
      json_builder_add_int_value (builder, (gint64) entry->size);
      json_builder_set_member_name (builder, "mtime_sec");
      json_builder_add_int_value (builder, (gint64) entry->mtime_sec);
      json_builder_set_member_name (builder, "mtime_nsec");
      json_builder_add_int_value (builder, (gint64) entry->mtime_nsec);
      json_builder_set_member_name (builder, "major_version");
      json_builder_add_int_value (builder, entry->java->major_version);
      if (entry->java->arch != NULL)
        {
          json_builder_set_member_name (builder, "arch");
          json_builder_add_string_value (builder, entry->java->arch);
        }
      if (entry->java->version != NULL)
        {
          json_builder_set_member_name (builder, "runtime_version");
          json_builder_add_string_value (builder, entry->java->version);
        }
      if (entry->java->vendor != NULL)
        {
          json_builder_set_member_name (builder, "vendor");
          json_builder_add_string_value (builder, entry->java->vendor);
        }
      if (entry->java->headless)
        {
          json_builder_set_member_name (builder, "headless");
          json_builder_add_boolean_value (builder, TRUE);
        }
      json_builder_end_object (builder);
    }

  json_builder_end_object (builder);
  json_builder_end_object (builder);

  g_autoptr (JsonGenerator) generator = json_generator_new ();
  g_autoptr (JsonNode) root = json_builder_get_root (builder);
  json_generator_set_pretty (generator, TRUE);
  json_generator_set_indent (generator, 2);
  json_generator_set_root (generator, root);
  data = json_generator_to_data (generator, &len);
  cache->dirty = FALSE;
  g_mutex_unlock (&cache->lock);

  g_autofree char *owned_path =
    cache_path == NULL ? nuvashalauncher_java_probe_cache_file_path () : NULL;
  const char *path = cache_path != NULL ? cache_path : owned_path;
  g_autofree char *dir = g_path_get_dirname (path);
  if (nuvashalauncher_fs_make_directory (dir, 0755, NULL))
    g_file_set_contents_full (path, data, (gssize) len,
                              G_FILE_SET_CONTENTS_CONSISTENT, 0644, NULL);
}

NuvashaLauncherJava *
nuvashalauncher_java_probe_cache_lookup_in (NuvashaLauncherJavaProbeCache *cache,
                                            const char                    *executable,
                                            const char                    *cache_path)
{
  struct stat st;
  ProbeCacheEntry *entry = NULL;

  g_return_val_if_fail (cache != NULL, NULL);

  if (!probe_cache_stat (executable, &st))
    return NULL;

  g_mutex_lock (&cache->lock);
  probe_cache_ensure_loaded_locked (cache, cache_path);
  if (cache->entries != NULL)
    entry = g_hash_table_lookup (cache->entries, executable);
  if (entry != NULL &&
      entry->dev == st.st_dev &&
      entry->ino == st.st_ino &&
      entry->size == st.st_size &&
      entry->mtime_sec == st.st_mtim.tv_sec &&
      entry->mtime_nsec == st.st_mtim.tv_nsec)
    {
      NuvashaLauncherJava *copy = java_copy (entry->java);
      g_mutex_unlock (&cache->lock);
      /* Re-check libawt_xawt.so cheaply on disk without spawning a JVM.
         For wrapper scripts (e.g. NixOS) where realpath(executable) does not
         reside under <home>/bin/java, preserve the cached headless flag if
         libawt_xawt.so is not found relative to the wrapper. */
      if (java_has_xawt (copy->executable))
        copy->headless = FALSE;
      else if (copy->headless == FALSE)
        {
          g_autofree char *resolved = realpath (copy->executable, NULL);
          if (resolved != NULL)
            {
              g_autofree char *bin_dir = g_path_get_dirname (resolved);
              g_autofree char *home_dir = g_path_get_dirname (bin_dir);
              g_autofree char *lib_dir = g_build_filename (home_dir, "lib", NULL);
              if (g_file_test (lib_dir, G_FILE_TEST_IS_DIR))
                copy->headless = TRUE;
            }
        }
      return copy;
    }
  g_mutex_unlock (&cache->lock);
  return NULL;
}

void
nuvashalauncher_java_probe_cache_store_in (NuvashaLauncherJavaProbeCache *cache,
                                           const char                    *executable,
                                           const NuvashaLauncherJava     *java,
                                           const char                    *cache_path,
                                           gboolean                       save_now)
{
  struct stat st;
  ProbeCacheEntry *entry = NULL;

  g_return_if_fail (cache != NULL);

  if (!probe_cache_stat (executable, &st))
    return;

  entry = g_new0 (ProbeCacheEntry, 1);
  entry->java = java_copy (java);
  entry->dev = st.st_dev;
  entry->ino = st.st_ino;
  entry->size = st.st_size;
  entry->mtime_sec = st.st_mtim.tv_sec;
  entry->mtime_nsec = st.st_mtim.tv_nsec;

  g_mutex_lock (&cache->lock);
  probe_cache_ensure_loaded_locked (cache, cache_path);
  g_hash_table_replace (cache->entries, g_strdup (executable), entry);
  cache->dirty = TRUE;
  g_mutex_unlock (&cache->lock);

  if (save_now)
    nuvashalauncher_java_probe_cache_save_in (cache, cache_path);
}

void
nuvashalauncher_java_cache_reset_for_tests (void)
{
  nuvashalauncher_java_probe_cache_reset (nuvashalauncher_java_probe_cache_get_default ());
}

void
nuvashalauncher_java_probe_cache_save_to_disk (const char *cache_path)
{
  nuvashalauncher_java_probe_cache_save_in (nuvashalauncher_java_probe_cache_get_default (),
                                            cache_path);
}

NuvashaLauncherJava *
nuvashalauncher_java_probe_cache_lookup (const char *executable,
                                         const char *cache_path)
{
  return nuvashalauncher_java_probe_cache_lookup_in (
    nuvashalauncher_java_probe_cache_get_default (), executable, cache_path);
}

void
nuvashalauncher_java_probe_cache_store (const char                *executable,
                                        const NuvashaLauncherJava *java,
                                        const char                *cache_path,
                                        gboolean                   save_now)
{
  nuvashalauncher_java_probe_cache_store_in (
    nuvashalauncher_java_probe_cache_get_default (), executable, java, cache_path, save_now);
}
