/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Java probing and installation discovery. */
#define _GNU_SOURCE

#include "java.h"
#include "java-private.h"
#include "fs.h"
#include "settings.h"
#include "task.h"

#include <gio/gio.h>
#include <json-glib/json-glib.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct
{
  NuvashaLauncherJava *java;
  dev_t dev;
  ino_t ino;
  off_t size;
  time_t mtime_sec;
  long mtime_nsec;
} ProbeCacheEntry;

#define JAVA_PROBE_CACHE_VERSION 1

G_LOCK_DEFINE_STATIC (probe_cache);
static GHashTable *probe_cache;
static gboolean probe_cache_loaded = FALSE;
static gboolean probe_cache_dirty = FALSE;

static NuvashaLauncherJava *
java_copy (const NuvashaLauncherJava *src)
{
  NuvashaLauncherJava *copy = g_new0 (NuvashaLauncherJava, 1);

  copy->executable = g_strdup (src->executable);
  copy->arch = g_strdup (src->arch);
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

static char *
probe_cache_file_path (void)
{
  return g_build_filename (g_get_user_cache_dir (), "nuvashalauncher",
                           "java-cache.json", NULL);
}

static void
probe_cache_ensure_loaded_locked (const char *cache_path)
{
  if (probe_cache_loaded)
    return;

  probe_cache_loaded = TRUE;
  if (probe_cache == NULL)
    probe_cache = g_hash_table_new_full (g_str_hash, g_str_equal,
                                         g_free, probe_cache_entry_free);

  g_autofree char *owned_path = cache_path == NULL ? probe_cache_file_path () : NULL;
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
  if (!json_object_has_member (root_obj, "version") ||
      json_object_get_int_member (root_obj, "version") != JAVA_PROBE_CACHE_VERSION ||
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
      if (exec_key == NULL || *exec_key == '\0' ||
          val_node == NULL || !JSON_NODE_HOLDS_OBJECT (val_node))
        continue;

      JsonObject *obj = json_node_get_object (val_node);
      if (!json_object_has_member (obj, "dev") ||
          !json_object_has_member (obj, "ino") ||
          !json_object_has_member (obj, "size") ||
          !json_object_has_member (obj, "mtime_sec") ||
          !json_object_has_member (obj, "mtime_nsec") ||
          !json_object_has_member (obj, "major_version"))
        continue;

      NuvashaLauncherJava *java = g_new0 (NuvashaLauncherJava, 1);
      java->executable = g_strdup (exec_key);
      java->major_version = (int) json_object_get_int_member (obj, "major_version");
      if (json_object_has_member (obj, "arch") &&
          !json_object_get_null_member (obj, "arch"))
        java->arch = g_strdup (json_object_get_string_member (obj, "arch"));
      if (json_object_has_member (obj, "vendor") &&
          !json_object_get_null_member (obj, "vendor"))
        java->vendor = g_strdup (json_object_get_string_member (obj, "vendor"));
      if (json_object_has_member (obj, "headless"))
        java->headless = json_object_get_boolean_member (obj, "headless");

      ProbeCacheEntry *entry = g_new0 (ProbeCacheEntry, 1);
      entry->java = java;
      entry->dev = (dev_t) json_object_get_int_member (obj, "dev");
      entry->ino = (ino_t) json_object_get_int_member (obj, "ino");
      entry->size = (off_t) json_object_get_int_member (obj, "size");
      entry->mtime_sec = (time_t) json_object_get_int_member (obj, "mtime_sec");
      entry->mtime_nsec = (long) json_object_get_int_member (obj, "mtime_nsec");

      g_hash_table_replace (probe_cache, g_strdup (exec_key), entry);
    }
}

static void
probe_cache_save_to_disk (const char *cache_path)
{
  g_autofree char *data = NULL;
  gsize len = 0;

  G_LOCK (probe_cache);
  if (!probe_cache_dirty || probe_cache == NULL)
    {
      G_UNLOCK (probe_cache);
      return;
    }

  g_autoptr (JsonBuilder) builder = json_builder_new ();
  json_builder_begin_object (builder);
  json_builder_set_member_name (builder, "version");
  json_builder_add_int_value (builder, JAVA_PROBE_CACHE_VERSION);
  json_builder_set_member_name (builder, "entries");
  json_builder_begin_object (builder);

  GHashTableIter iter;
  gpointer key = NULL;
  gpointer value = NULL;
  g_hash_table_iter_init (&iter, probe_cache);
  while (g_hash_table_iter_next (&iter, &key, &value))
    {
      const char *exec_key = key;
      const ProbeCacheEntry *entry = value;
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
      if (entry->java->vendor != NULL)
        {
          json_builder_set_member_name (builder, "vendor");
          json_builder_add_string_value (builder, entry->java->vendor);
        }
      json_builder_set_member_name (builder, "headless");
      json_builder_add_boolean_value (builder, entry->java->headless);
      json_builder_end_object (builder);
    }

  json_builder_end_object (builder);
  json_builder_end_object (builder);

  g_autoptr (JsonGenerator) generator = json_generator_new ();
  g_autoptr (JsonNode) root = json_builder_get_root (builder);
  json_generator_set_root (generator, root);
  data = json_generator_to_data (generator, &len);
  probe_cache_dirty = FALSE;
  G_UNLOCK (probe_cache);

  g_autofree char *owned_path = cache_path == NULL ? probe_cache_file_path () : NULL;
  const char *path = cache_path != NULL ? cache_path : owned_path;
  g_autofree char *dir = g_path_get_dirname (path);
  if (nuvashalauncher_fs_make_directory (dir, 0755, NULL))
    g_file_set_contents_full (path, data, (gssize) len,
                              G_FILE_SET_CONTENTS_CONSISTENT, 0644, NULL);
}

void
nuvashalauncher_java_cache_reset_for_tests (void)
{
  G_LOCK (probe_cache);
  g_clear_pointer (&probe_cache, g_hash_table_unref);
  probe_cache_loaded = FALSE;
  probe_cache_dirty = FALSE;
  G_UNLOCK (probe_cache);
}

static NuvashaLauncherJava *
probe_cache_lookup (const char *executable, const char *cache_path)
{
  struct stat st;
  ProbeCacheEntry *entry = NULL;

  if (!probe_cache_stat (executable, &st))
    return NULL;

  G_LOCK (probe_cache);
  probe_cache_ensure_loaded_locked (cache_path);
  if (probe_cache != NULL)
    entry = g_hash_table_lookup (probe_cache, executable);
  if (entry != NULL &&
      entry->dev == st.st_dev &&
      entry->ino == st.st_ino &&
      entry->size == st.st_size &&
      entry->mtime_sec == st.st_mtim.tv_sec &&
      entry->mtime_nsec == st.st_mtim.tv_nsec)
    {
      NuvashaLauncherJava *copy = java_copy (entry->java);
      G_UNLOCK (probe_cache);
      /* Re-check libawt_xawt.so cheaply on disk without spawning a JVM. */
      copy->headless = !java_has_xawt (copy->executable);
      return copy;
    }
  G_UNLOCK (probe_cache);
  return NULL;
}

static void
probe_cache_store (const char *executable,
                   const NuvashaLauncherJava *java,
                   const char *cache_path,
                   gboolean save_now)
{
  struct stat st;
  ProbeCacheEntry *entry = NULL;

  if (!probe_cache_stat (executable, &st))
    return;

  entry = g_new0 (ProbeCacheEntry, 1);
  entry->java = java_copy (java);
  entry->dev = st.st_dev;
  entry->ino = st.st_ino;
  entry->size = st.st_size;
  entry->mtime_sec = st.st_mtim.tv_sec;
  entry->mtime_nsec = st.st_mtim.tv_nsec;

  G_LOCK (probe_cache);
  probe_cache_ensure_loaded_locked (cache_path);
  g_hash_table_replace (probe_cache, g_strdup (executable), entry);
  probe_cache_dirty = TRUE;
  G_UNLOCK (probe_cache);

  if (save_now)
    probe_cache_save_to_disk (cache_path);
}

typedef struct
{
  NuvashaLauncherTaskScope *scope;
  char *executable;
  char *cache_path;
  GSubprocess *process;
  NuvashaLauncherJava *resolved_java;
  gboolean defer_cache_save;
} Probe;

static void
probe_destroyed (gpointer data)
{
  Probe *probe = data;

  g_clear_pointer (&probe->executable, g_free);
  g_clear_pointer (&probe->cache_path, g_free);
  g_clear_pointer (&probe->resolved_java, nuvashalauncher_java_free);
  g_clear_object (&probe->process);
  g_clear_pointer (&probe->scope, nuvashalauncher_task_scope_unref);
  g_free (probe);
}

static void
probe_save_worker_thread (GTask        *task,
                          gpointer      source_object G_GNUC_UNUSED,
                          gpointer      task_data,
                          GCancellable *cancellable G_GNUC_UNUSED)
{
  Probe *probe = task_data;
  NuvashaLauncherJava *java = probe->resolved_java;

  java->headless = !java_has_xawt (java->executable);
  probe_cache_store (java->executable, java, probe->cache_path,
                     !probe->defer_cache_save);
  g_task_return_boolean (task, TRUE);
}

static void
probe_save_ready (GObject      *source G_GNUC_UNUSED,
                  GAsyncResult *result,
                  gpointer      user_data)
{
  Probe *probe = user_data;
  g_autoptr (GError) error = NULL;

  g_task_propagate_boolean (G_TASK (result), &error);

  if (g_cancellable_is_cancelled (nuvashalauncher_task_scope_get_cancellable (probe->scope)))
    {
      nuvashalauncher_task_scope_return_error (
        probe->scope,
        g_error_new_literal (G_IO_ERROR, G_IO_ERROR_CANCELLED, "Cancelled"));
      probe_destroyed (probe);
      return;
    }

  nuvashalauncher_task_scope_return_pointer (probe->scope,
                                 g_steal_pointer (&probe->resolved_java),
                                 (GDestroyNotify) nuvashalauncher_java_free);
  probe_destroyed (probe);
}

static void
probe_communicate (GObject      *source G_GNUC_UNUSED,
                   GAsyncResult *result,
                   gpointer      user_data)
{
  Probe *probe = user_data;
  g_autofree char *output = NULL;
  g_autoptr (GError) error = NULL;

  if (!g_subprocess_communicate_utf8_finish (G_SUBPROCESS (source), result,
                                             &output, NULL, &error))
    {
      g_subprocess_force_exit (G_SUBPROCESS (source));
      nuvashalauncher_task_scope_return_error (probe->scope, g_steal_pointer (&error));
      probe_destroyed (probe);
      return;
    }

  int major = 0;
  char *arch = NULL;
  char *vendor_out = NULL;

  if (!g_subprocess_get_if_exited (G_SUBPROCESS (source)) ||
      g_subprocess_get_exit_status (G_SUBPROCESS (source)) != 0 ||
      !nuvashalauncher_java_parse_version (output, -1, &major, &arch, &vendor_out))
    {
      nuvashalauncher_task_scope_return_error (
        probe->scope,
        g_error_new (NUVASHALAUNCHER_JAVA_ERROR, NUVASHALAUNCHER_JAVA_ERROR_PARSE,
                     "\"%s\" did not report a version", probe->executable));
      g_free (arch);
      g_free (vendor_out);
      probe_destroyed (probe);
      return;
    }

  NuvashaLauncherJava *java = g_new0 (NuvashaLauncherJava, 1);

  java->executable = g_steal_pointer (&probe->executable);
  java->major_version = major;
  java->arch = g_steal_pointer (&arch);
  java->vendor = g_steal_pointer (&vendor_out);
  probe->resolved_java = java;

  {
    g_autoptr (GTask) save_task =
      g_task_new (NULL, nuvashalauncher_task_scope_get_cancellable (probe->scope),
                  probe_save_ready, probe);
    g_task_set_check_cancellable (save_task, FALSE);
    g_task_set_task_data (save_task, probe, NULL);
    g_task_run_in_thread (save_task, probe_save_worker_thread);
  }
}

static char *
strip_release_quotes (const char *raw)
{
  if (raw == NULL)
    return NULL;

  g_autofree char *trimmed = g_strdup (raw);
  g_strstrip (trimmed);
  gsize len = strlen (trimmed);
  if (len >= 2 &&
      ((trimmed[0] == '"' && trimmed[len - 1] == '"') ||
       (trimmed[0] == '\'' && trimmed[len - 1] == '\'')))
    return g_strndup (trimmed + 1, len - 2);
  return g_steal_pointer (&trimmed);
}

static gboolean
read_release_file_bounded (const char *path, char **contents)
{
  struct stat st;
  gsize len = 0;

  if (stat (path, &st) != 0 || !S_ISREG (st.st_mode) ||
      st.st_size <= 0 || st.st_size > 65536)
    return FALSE;

  return g_file_get_contents (path, contents, &len, NULL) &&
         *contents != NULL && len <= 65536;
}

/* Fast path for JDK 9+ (and JDK 8 with a top-level release file): read the
 * static `<java_home>/release` key-value file instead of spawning a JVM. */
static NuvashaLauncherJava *
try_probe_from_release (const char *executable)
{
  g_autofree char *resolved_in_path = NULL;
  const char *target = executable;
  g_autofree char *real_exec = NULL;
  g_autofree char *bin_dir = NULL;
  g_autofree char *bin_name = NULL;
  g_autofree char *home_dir = NULL;
  g_autofree char *home_name = NULL;
  g_autofree char *release_path = NULL;
  g_autofree char *contents = NULL;

  if (executable == NULL || *executable == '\0')
    return NULL;

  if (strchr (executable, G_DIR_SEPARATOR) == NULL)
    {
      resolved_in_path = g_find_program_in_path (executable);
      if (resolved_in_path == NULL)
        return NULL;
      target = resolved_in_path;
    }

  if (!g_file_test (target, G_FILE_TEST_IS_REGULAR) ||
      access (target, X_OK) != 0)
    return NULL;

  real_exec = real_path (target);
  bin_dir = g_path_get_dirname (real_exec);
  bin_name = g_path_get_basename (bin_dir);
  if (g_strcmp0 (bin_name, "bin") != 0)
    return NULL;

  home_dir = g_path_get_dirname (bin_dir);
  release_path = g_build_filename (home_dir, "release", NULL);
  if (!read_release_file_bounded (release_path, &contents))
    {
      home_name = g_path_get_basename (home_dir);
      if (g_strcmp0 (home_name, "jre") == 0)
        {
          g_autofree char *jdk_dir = g_path_get_dirname (home_dir);
          g_autofree char *jdk_release = g_build_filename (jdk_dir, "release", NULL);
          if (!read_release_file_bounded (jdk_release, &contents))
            return NULL;
        }
      else
        return NULL;
    }

  g_auto (GStrv) lines = g_strsplit (contents, "\n", 0);
  g_autofree char *java_version = NULL;
  g_autofree char *os_arch = NULL;
  g_autofree char *implementor = NULL;
  g_autofree char *impl_version = NULL;

  for (guint i = 0; lines[i] != NULL; i++)
    {
      const char *line = lines[i];
      if (java_version == NULL && g_str_has_prefix (line, "JAVA_VERSION="))
        java_version = strip_release_quotes (line + strlen ("JAVA_VERSION="));
      else if (os_arch == NULL && g_str_has_prefix (line, "OS_ARCH="))
        os_arch = strip_release_quotes (line + strlen ("OS_ARCH="));
      else if (implementor == NULL && g_str_has_prefix (line, "IMPLEMENTOR="))
        implementor = strip_release_quotes (line + strlen ("IMPLEMENTOR="));
      else if (impl_version == NULL && g_str_has_prefix (line, "IMPLEMENTOR_VERSION="))
        impl_version = strip_release_quotes (line + strlen ("IMPLEMENTOR_VERSION="));
    }

  int major = 0;
  if (java_version == NULL ||
      !nuvashalauncher_java_parse_major (java_version, &major) || major <= 0)
    return NULL;

  char *vendor = NULL;
  if (impl_version != NULL && g_str_has_prefix (impl_version, "Temurin-"))
    vendor = g_strdup ("Temurin");
  else if (implementor != NULL && *implementor != '\0' &&
           g_strcmp0 (implementor, "N/A") != 0)
    vendor = g_strdup (implementor);

  NuvashaLauncherJava *java = g_new0 (NuvashaLauncherJava, 1);
  java->executable = g_strdup (executable);
  java->major_version = major;
  java->arch = (os_arch != NULL && *os_arch != '\0') ? g_steal_pointer (&os_arch) : NULL;
  java->vendor = vendor;
  java->headless = !java_has_xawt (java->executable);
  return java;
}

static void
fast_probe_thread (GTask        *task,
                   gpointer      source_object G_GNUC_UNUSED,
                   gpointer      task_data,
                   GCancellable *cancellable)
{
  Probe *probe = task_data;
  NuvashaLauncherJava *cached = NULL;

  if (g_cancellable_is_cancelled (cancellable))
    {
      g_task_return_boolean (task, FALSE);
      return;
    }

  cached = probe_cache_lookup (probe->executable, probe->cache_path);
  if (cached == NULL)
    {
      cached = try_probe_from_release (probe->executable);
      if (cached != NULL)
        probe_cache_store (cached->executable, cached, probe->cache_path,
                           !probe->defer_cache_save);
    }

  probe->resolved_java = cached;
  g_task_return_boolean (task, cached != NULL);
}

static void
fast_probe_ready (GObject      *source G_GNUC_UNUSED,
                  GAsyncResult *result,
                  gpointer      user_data)
{
  Probe *probe = user_data;
  g_autoptr (GError) error = NULL;
  const char * const argv[] = { probe->executable, "-XshowSettings:properties",
                                "-version", NULL };

  g_task_propagate_boolean (G_TASK (result), &error);

  if (g_cancellable_is_cancelled (nuvashalauncher_task_scope_get_cancellable (probe->scope)))
    {
      nuvashalauncher_task_scope_return_error (
        probe->scope,
        g_error_new_literal (G_IO_ERROR, G_IO_ERROR_CANCELLED, "Cancelled"));
      probe_destroyed (probe);
      return;
    }

  if (probe->resolved_java != NULL)
    {
      nuvashalauncher_task_scope_return_pointer (probe->scope,
                                     g_steal_pointer (&probe->resolved_java),
                                     (GDestroyNotify) nuvashalauncher_java_free);
      probe_destroyed (probe);
      return;
    }

  probe->process = g_subprocess_newv (argv,
                                      G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                                        G_SUBPROCESS_FLAGS_STDERR_MERGE,
                                      &error);
  if (probe->process == NULL)
    {
      nuvashalauncher_task_scope_return_error (probe->scope,
                                            g_steal_pointer (&error));
      probe_destroyed (probe);
      return;
    }

  g_subprocess_communicate_utf8_async (probe->process, NULL,
                                       nuvashalauncher_task_scope_get_cancellable (probe->scope),
                                       probe_communicate, probe);
}

static NuvashaLauncherTaskScope *
java_probe_async_internal (const char         *executable,
                           gboolean            defer_cache_save,
                           GAsyncReadyCallback callback,
                           gpointer            user_data)
{
  g_autoptr (NuvashaLauncherTaskScope) scope =
    nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
  Probe *probe = NULL;
  g_autoptr (GTask) fast_task = NULL;

  nuvashalauncher_task_scope_set_check_cancellable (scope, FALSE);

  probe = g_new0 (Probe, 1);
  probe->scope = nuvashalauncher_task_scope_ref (scope);
  probe->executable = g_strdup (executable);
  probe->cache_path = probe_cache_file_path ();
  probe->defer_cache_save = defer_cache_save;

  fast_task = g_task_new (NULL, nuvashalauncher_task_scope_get_cancellable (scope),
                          fast_probe_ready, probe);
  g_task_set_check_cancellable (fast_task, FALSE);
  g_task_set_task_data (fast_task, probe, NULL);
  g_task_run_in_thread (fast_task, fast_probe_thread);

  return g_steal_pointer (&scope);
}

NuvashaLauncherTaskScope *
nuvashalauncher_java_probe_async (const char         *executable,
                      GAsyncReadyCallback callback,
                      gpointer            user_data)
{
  return java_probe_async_internal (executable, FALSE, callback, user_data);
}

NuvashaLauncherJava *
nuvashalauncher_java_probe_finish (GAsyncResult  *result,
                       GError       **error)
{
  g_return_val_if_fail (nuvashalauncher_task_result_is_valid (result, "nuvashalauncher-task-scope"), NULL);

  return g_task_propagate_pointer (G_TASK (result), error);
}

/* ---------------------------------------------------------- *
 * Dedup + bounded-parallel probing over a list of candidates
 * ---------------------------------------------------------- */

#define JAVA_PROBE_CONCURRENCY 4

typedef struct
{
  char **executables;
  guint total;
  guint next;
  guint in_flight;
  NuvashaLauncherJava **results;
  GPtrArray *javas;   /* NuvashaLauncherJava*, element free nuvashalauncher_java_free */
  GHashTable *seen;   /* resolved real paths, for dedup */
  NuvashaLauncherTaskScope *scope;
  gboolean finished;
} ProbeList;

typedef struct
{
  ProbeList *list;
  guint index;
} ProbeSlot;

static void
probe_list_destroyed (gpointer data)
{
  ProbeList *list = data;

  if (list->results != NULL)
    {
      for (guint i = 0; i < list->total; i++)
        nuvashalauncher_java_free (list->results[i]);
      g_free (list->results);
    }
  g_strfreev (list->executables);
  g_clear_pointer (&list->javas, g_ptr_array_unref);
  g_clear_pointer (&list->seen, g_hash_table_unref);
  g_clear_pointer (&list->scope, nuvashalauncher_task_scope_unref);
  g_free (list);
}

static NuvashaLauncherJava *
nuvashalauncher_java_add_unique (GPtrArray  *javas,
                     GHashTable *seen,
                     NuvashaLauncherJava    *java)
{
  g_autofree char *resolved = real_path (java->executable);

  if (g_hash_table_contains (seen, resolved))
    {
      nuvashalauncher_java_free (java);
      return NULL;
    }

  g_hash_table_insert (seen, g_steal_pointer (&resolved), GINT_TO_POINTER (1));
  g_ptr_array_add (javas, java);

  return java;
}

static void probe_list_slot_probed (GObject *source, GAsyncResult *result,
                                    gpointer user_data);

static void
probe_list_save_thread (GTask        *task,
                        gpointer      source_object G_GNUC_UNUSED,
                        gpointer      task_data,
                        GCancellable *cancellable G_GNUC_UNUSED)
{
  const char *cache_path = task_data;
  probe_cache_save_to_disk (cache_path);
  g_task_return_boolean (task, TRUE);
}

static void
probe_list_save_ready (GObject      *source G_GNUC_UNUSED,
                       GAsyncResult *result,
                       gpointer      user_data)
{
  ProbeList *list = user_data;
  GCancellable *cancellable = nuvashalauncher_task_scope_get_cancellable (list->scope);

  g_task_propagate_boolean (G_TASK (result), NULL);

  if (g_cancellable_is_cancelled (cancellable))
    {
      nuvashalauncher_task_scope_return_error (
        list->scope,
        g_error_new_literal (G_IO_ERROR, G_IO_ERROR_CANCELLED, "Cancelled"));
    }
  else
    {
      for (guint i = 0; i < list->total; i++)
        {
          if (list->results[i] != NULL)
            {
              nuvashalauncher_java_add_unique (list->javas, list->seen,
                                               list->results[i]);
              list->results[i] = NULL;
            }
        }
      nuvashalauncher_task_scope_return_pointer (
        list->scope, g_steal_pointer (&list->javas),
        (GDestroyNotify) g_ptr_array_unref);
    }
  probe_list_destroyed (list);
}

static void
probe_list_pump (ProbeList *list)
{
  GCancellable *cancellable = nuvashalauncher_task_scope_get_cancellable (list->scope);

  if (list->finished)
    return;

  while (!g_cancellable_is_cancelled (cancellable) &&
         list->in_flight < JAVA_PROBE_CONCURRENCY &&
         list->next < list->total)
    {
      ProbeSlot *slot = g_new0 (ProbeSlot, 1);
      NuvashaLauncherTaskScope *probe = NULL;

      slot->list = list;
      slot->index = list->next++;
      list->in_flight++;

      probe = java_probe_async_internal (list->executables[slot->index], TRUE,
                                         probe_list_slot_probed, slot);
      nuvashalauncher_task_scope_follow_cancellable (probe, cancellable);
      nuvashalauncher_task_scope_unref_when_done (probe);
    }

  if (list->in_flight == 0 &&
      (g_cancellable_is_cancelled (cancellable) || list->next >= list->total))
    {
      list->finished = TRUE;
      g_autoptr (GTask) save_task =
        g_task_new (NULL, NULL, probe_list_save_ready, list);
      g_task_set_task_data (save_task, probe_cache_file_path (), g_free);
      g_task_run_in_thread (save_task, probe_list_save_thread);
    }
}

static void
probe_list_slot_probed (GObject      *source G_GNUC_UNUSED,
                        GAsyncResult *result,
                        gpointer      user_data)
{
  ProbeSlot *slot = user_data;
  ProbeList *list = slot->list;
  guint index = slot->index;
  g_autoptr (GError) error = NULL;
  NuvashaLauncherJava *java = nuvashalauncher_java_probe_finish (result, &error);

  g_free (slot);
  list->in_flight--;

  if (java != NULL)
    list->results[index] = java;

  probe_list_pump (list);
}

NuvashaLauncherTaskScope *
nuvashalauncher_java_probe_list_async (char            **executables,
                           GAsyncReadyCallback callback,
                           gpointer         user_data)
{
  g_autoptr (NuvashaLauncherTaskScope) scope =
    nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
  ProbeList *list = NULL;

  g_return_val_if_fail (executables != NULL, NULL);

  nuvashalauncher_task_scope_set_check_cancellable (scope, FALSE);

  list = g_new0 (ProbeList, 1);
  list->executables = executables; /* the caller gives up the array */
  list->total = g_strv_length (executables);
  list->results = list->total > 0 ? g_new0 (NuvashaLauncherJava *, list->total) : NULL;
  list->javas = g_ptr_array_new_with_free_func (
    (GDestroyNotify) nuvashalauncher_java_free);
  list->seen = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  list->scope = nuvashalauncher_task_scope_ref (scope);

  probe_list_pump (list);
  return g_steal_pointer (&scope);
}

GPtrArray *
nuvashalauncher_java_probe_list_finish (GAsyncResult  *result,
                            GError       **error)
{
  g_return_val_if_fail (nuvashalauncher_task_result_is_valid (result, "nuvashalauncher-task-scope"), NULL);

  return g_task_propagate_pointer (G_TASK (result), error);
}

/* ---------------------------------------------------------- *
 * Detecting the installations on this machine
 * ---------------------------------------------------------- */

static gboolean
add_candidate (GPtrArray  *candidates,
               const char *path);

/* Search-gate: prefer @home/bin/java and only fall back to @home/jre/bin/java
 * when @home/bin/java is absent. JDK 8 installations contain both as separate
 * binaries, so checking both would list the same JDK twice. */
static void
add_jvm_home (GPtrArray  *candidates,
              const char *home)
{
  g_autofree char *bin_java = g_build_filename (home, "bin", "java", NULL);

  if (add_candidate (candidates, bin_java))
    return;

  g_autofree char *jre_java =
    g_build_filename (home, "jre", "bin", "java", NULL);
  add_candidate (candidates, jre_java);
}

static void
add_root_scandir (GPtrArray  *candidates,
                  const char *root)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GDir) dir = g_dir_open (root, 0, &error);

  if (dir == NULL)
    return;

  for (const char *name = g_dir_read_name (dir); name != NULL;
       name = g_dir_read_name (dir))
    {
      g_autofree char *home = g_build_filename (root, name, NULL);

      add_jvm_home (candidates, home);
    }
}

/* Built-in subtrees whose subdirectories are treated as JVM homes. */
static char **
default_roots (void)
{
  const char *home = g_get_home_dir ();
  static const char *system[] = {
    "/usr/lib/jvm",
    "/usr/lib64/jvm",
    "/usr/java",
    "/usr/local/java",
    "/opt",
    NULL
  };
  g_autofree char *jdks = g_build_filename (home, ".jdks", NULL);
  g_autofree char *sdkman = g_build_filename (home, ".sdkman",
                                              "candidates", "java", NULL);
  g_autofree char *asdf = g_build_filename (home, ".asdf", "installs",
                                            "java", NULL);
  g_autofree char *mise = g_build_filename (home, ".local", "share", "mise",
                                            "installs", "java", NULL);
  g_autofree char *launcher_java = nuvashalauncher_java_default_dir_path ();
  char **out = g_new0 (char *, G_N_ELEMENTS (system) + 6);
  guint n = 0;

  for (guint i = 0; system[i] != NULL; i++)
    out[n++] = g_strdup (system[i]);

  out[n++] = g_steal_pointer (&jdks);
  out[n++] = g_steal_pointer (&sdkman);
  out[n++] = g_steal_pointer (&asdf);
  out[n++] = g_steal_pointer (&mise);
  out[n++] = g_steal_pointer (&launcher_java);
  out[n++] = NULL;

  return out;
}

static gboolean
add_candidate (GPtrArray  *candidates,
               const char *path)
{
  if (path == NULL || *path == '\0')
    return FALSE;

  if (g_file_test (path, G_FILE_TEST_IS_REGULAR) &&
      g_file_test (path, G_FILE_TEST_IS_EXECUTABLE))
    {
      g_ptr_array_add (candidates, g_strdup (path));
      return TRUE;
    }

  return FALSE;
}

void
nuvashalauncher_java_register_custom_path (const char *executable)
{
  g_autoptr (GSettings) settings = NULL;
  g_auto (GStrv) stored = NULL;
  g_autoptr (GPtrArray) paths = g_ptr_array_new_with_free_func (g_free);

  if (executable == NULL || *executable == '\0')
    return;

  settings = nuvashalauncher_settings_open_gsettings ();
  if (settings == NULL)
    return;
  stored = g_settings_get_strv (settings, "custom-java-paths");
  for (guint i = 0; stored != NULL && stored[i] != NULL; i++)
    {
      if (g_strcmp0 (stored[i], executable) == 0)
        return;
      g_ptr_array_add (paths, g_strdup (stored[i]));
    }

  g_ptr_array_add (paths, g_strdup (executable));
  g_ptr_array_add (paths, NULL);
  g_settings_set_strv (settings, "custom-java-paths",
                       (const char * const *) paths->pdata);
}

/* The system the Fedora, Arch etc. layout plus $JAVA_HOME and PATH.
 * Inputs from GSettings/env are captured on the main thread so the filesystem
 * scan and realpath() deduplication can run safely on a worker thread. */
static char **
collect_candidates_from_inputs (char * const *roots,
                                const char   *java_home,
                                const char   *on_path,
                                char * const *custom,
                                char       ***out_valid_custom,
                                gboolean     *out_pruned)
{
  g_autoptr (GPtrArray) candidates =
    g_ptr_array_new_with_free_func (g_free);
  g_autoptr (GPtrArray) valid_custom = g_ptr_array_new_with_free_func (g_free);
  gboolean pruned = FALSE;

  for (guint i = 0; roots != NULL && roots[i] != NULL; i++)
    add_root_scandir (candidates, roots[i]);

  if (java_home != NULL && *java_home != '\0')
    {
      g_autofree char *candidate =
        g_build_filename (java_home, "bin", "java", NULL);

      add_candidate (candidates, candidate);
    }

  for (guint i = 0; custom != NULL && custom[i] != NULL; i++)
    {
      if (g_file_test (custom[i], G_FILE_TEST_IS_REGULAR) &&
          g_file_test (custom[i], G_FILE_TEST_IS_EXECUTABLE))
        {
          g_ptr_array_add (candidates, g_strdup (custom[i]));
          g_ptr_array_add (valid_custom, g_strdup (custom[i]));
        }
      else
        pruned = TRUE;
    }

  add_candidate (candidates, on_path);

  if (out_pruned != NULL)
    *out_pruned = pruned;
  if (out_valid_custom != NULL && pruned)
    {
      g_ptr_array_add (valid_custom, NULL);
      *out_valid_custom = (char **) g_ptr_array_free (g_steal_pointer (&valid_custom), FALSE);
    }

  g_ptr_array_add (candidates, NULL);
  return (char **) g_ptr_array_free (g_steal_pointer (&candidates), FALSE);
}

static char **
collect_candidates_list (char **roots)
{
  g_autoptr (GPtrArray) candidates =
    g_ptr_array_new_with_free_func (g_free);

  for (guint i = 0; roots != NULL && roots[i] != NULL; i++)
    add_root_scandir (candidates, roots[i]);

  g_ptr_array_add (candidates, NULL);

  return (char **) g_ptr_array_free (g_steal_pointer (&candidates), FALSE);
}

/* The same real installation can be reached through several spellings
 * (/usr/lib/jvm/default vs /usr/lib/jvm/java-25-openjdk): probe the
 * first path for each, no second one. */
static char **
dedupe_candidates (char **candidates)
{
  g_autoptr (GHashTable) seen =
    g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  g_autoptr (GPtrArray) out =
    g_ptr_array_new_with_free_func (g_free);

  for (guint i = 0; candidates != NULL && candidates[i] != NULL; i++)
    {
      g_autofree char *real = realpath (candidates[i], NULL);
      const char *key = real != NULL ? real : candidates[i];

      if (!g_hash_table_contains (seen, key))
        {
          g_hash_table_insert (seen, g_strdup (key), GINT_TO_POINTER (1));
          /* Probe the canonical path when there is one: the result
           * always points at the real install, not a symlink. */
          g_ptr_array_add (out, g_strdup (key));
        }
    }

  g_ptr_array_add (out, NULL);

  return (char **) g_ptr_array_free (g_steal_pointer (&out), FALSE);
}

typedef struct
{
  NuvashaLauncherTaskScope *scope;
} Detect;

static void
detected (GObject      *source G_GNUC_UNUSED,
          GAsyncResult *result,
          gpointer      user_data)
{
  Detect *detect = user_data;
  g_autoptr (GError) error = NULL;
  GPtrArray *javas = nuvashalauncher_java_probe_list_finish (result, &error);

  /* The reference this detection held is handed back to the operation,
     which releases it once the answer is in. The answer is also deferred:
     an empty machine answers before the call that asked is over. */
  nuvashalauncher_task_scope_unref_when_done (detect->scope);

  if (javas == NULL)
    nuvashalauncher_task_scope_return_error_deferred (detect->scope,
                                          g_steal_pointer (&error));
  else
    nuvashalauncher_task_scope_return_pointer_deferred (detect->scope, javas,
                                            (GDestroyNotify) g_ptr_array_unref);

  g_free (detect);
}

typedef struct
{
  NuvashaLauncherTaskScope *scope;
  gboolean use_custom_roots;
  GStrv roots;
  char *java_home;
  char *on_path;
  GStrv custom;
  GStrv valid_custom;
  gboolean pruned;
  GStrv candidates;
} CandidateScan;

static void
candidate_scan_free (CandidateScan *scan)
{
  if (scan->scope != NULL)
    nuvashalauncher_task_scope_unref (scan->scope);
  g_strfreev (scan->roots);
  g_free (scan->java_home);
  g_free (scan->on_path);
  g_strfreev (scan->custom);
  g_strfreev (scan->valid_custom);
  g_strfreev (scan->candidates);
  g_free (scan);
}

static void
candidate_scan_thread (GTask *task,
                       gpointer source_object G_GNUC_UNUSED,
                       gpointer task_data,
                       GCancellable *cancellable G_GNUC_UNUSED)
{
  CandidateScan *scan = task_data;
  g_auto (GStrv) collected = NULL;

  if (scan->use_custom_roots)
    collected = collect_candidates_list (scan->roots);
  else
    {
      scan->roots = default_roots ();
      scan->on_path = g_find_program_in_path ("java");
      collected = collect_candidates_from_inputs (
        scan->roots, scan->java_home, scan->on_path, scan->custom,
        &scan->valid_custom, &scan->pruned);
    }

  scan->candidates = dedupe_candidates (collected);
  g_task_return_boolean (task, TRUE);
}

static void
candidate_scan_ready (GObject *source G_GNUC_UNUSED,
                      GAsyncResult *result,
                      gpointer user_data)
{
  CandidateScan *scan = user_data;
  g_autoptr (GError) error = NULL;
  NuvashaLauncherTaskScope *scope = scan->scope;
  Detect *detect = NULL;
  NuvashaLauncherTaskScope *listing = NULL;

  g_task_propagate_boolean (G_TASK (result), &error);

  if (g_cancellable_is_cancelled (nuvashalauncher_task_scope_get_cancellable (scope)))
    {
      nuvashalauncher_task_scope_return_error (
        scope, g_error_new_literal (G_IO_ERROR, G_IO_ERROR_CANCELLED, "cancelled"));
      candidate_scan_free (scan);
      return;
    }

  if (!scan->use_custom_roots && scan->pruned && scan->valid_custom != NULL)
    {
      g_autoptr (GSettings) settings = nuvashalauncher_settings_open_gsettings ();
      if (settings != NULL)
        g_settings_set_strv (settings, "custom-java-paths",
                             (const char * const *) scan->valid_custom);
    }

  detect = g_new0 (Detect, 1);
  detect->scope = nuvashalauncher_task_scope_ref (scope);

  listing = nuvashalauncher_java_probe_list_async (
    g_steal_pointer (&scan->candidates), detected, detect);
  nuvashalauncher_task_scope_follow_cancellable (
    listing, nuvashalauncher_task_scope_get_cancellable (scope));
  nuvashalauncher_task_scope_unref_when_done (listing);

  candidate_scan_free (scan);
}

NuvashaLauncherTaskScope *
nuvashalauncher_java_detect_async (GAsyncReadyCallback callback, gpointer user_data)
{
  g_autoptr (NuvashaLauncherTaskScope) scope =
    nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
  g_autoptr (GSettings) settings = nuvashalauncher_settings_open_gsettings ();
  CandidateScan *scan = g_new0 (CandidateScan, 1);
  g_autoptr (GTask) task = NULL;

  nuvashalauncher_task_scope_set_check_cancellable (scope, FALSE);

  scan->scope = nuvashalauncher_task_scope_ref (scope);
  scan->use_custom_roots = FALSE;
  scan->java_home = g_strdup (g_getenv ("JAVA_HOME"));
  scan->custom = settings != NULL
                   ? g_settings_get_strv (settings, "custom-java-paths")
                   : NULL;

  task = g_task_new (NULL, nuvashalauncher_task_scope_get_cancellable (scope),
                     candidate_scan_ready, scan);
  g_task_set_task_data (task, scan, NULL);
  g_task_run_in_thread (task, candidate_scan_thread);

  return g_steal_pointer (&scope);
}

NuvashaLauncherTaskScope *
nuvashalauncher_java_detect_list_async (char            **roots,
                            GAsyncReadyCallback callback,
                            gpointer         user_data)
{
  g_autoptr (NuvashaLauncherTaskScope) scope =
    nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
  CandidateScan *scan = g_new0 (CandidateScan, 1);
  g_autoptr (GTask) task = NULL;

  nuvashalauncher_task_scope_set_check_cancellable (scope, FALSE);

  scan->scope = nuvashalauncher_task_scope_ref (scope);
  scan->use_custom_roots = TRUE;
  scan->roots = g_strdupv (roots);

  task = g_task_new (NULL, nuvashalauncher_task_scope_get_cancellable (scope),
                     candidate_scan_ready, scan);
  g_task_set_task_data (task, scan, NULL);
  g_task_run_in_thread (task, candidate_scan_thread);

  return g_steal_pointer (&scope);
}

GPtrArray *
nuvashalauncher_java_detect_finish (GAsyncResult  *result,
                        GError       **error)
{
  g_return_val_if_fail (nuvashalauncher_task_result_is_valid (result, "nuvashalauncher-task-scope"), NULL);

  return g_task_propagate_pointer (G_TASK (result), error);
}
