/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Java probing and installation discovery. */
#define _GNU_SOURCE

#include "java.h"
#include "java-private.h"
#include "util/fs.h"
#include "util/settings.h"
#include "util/task.h"

#include <gio/gio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <unistd.h>

typedef struct
{
  NuvashaLauncherTaskScope *scope;
  char *executable;
  char *cache_path;
  char *java_home;
  GSubprocess *process;
  guint timeout_source;
  NuvashaLauncherJava *resolved_java;
  gboolean defer_cache_save;
} Probe;

static void
probe_destroyed (gpointer data)
{
  Probe *probe = data;

  g_clear_pointer (&probe->executable, g_free);
  g_clear_pointer (&probe->cache_path, g_free);
  g_clear_pointer (&probe->java_home, g_free);
  g_clear_pointer (&probe->resolved_java, nuvashalauncher_java_free);
  g_clear_handle_id (&probe->timeout_source, g_source_remove);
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
  gboolean has_xawt = (probe->java_home != NULL &&
                       java_home_has_xawt (probe->java_home)) ||
                      java_has_xawt (java->executable);

  java->headless = !has_xawt;
  nuvashalauncher_java_probe_cache_store (java->executable, java, probe->cache_path,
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
  g_autofree char *version = NULL;

  if (!g_subprocess_get_if_exited (G_SUBPROCESS (source)) ||
      g_subprocess_get_exit_status (G_SUBPROCESS (source)) != 0 ||
      !nuvashalauncher_java_parse_version_full (output, -1, &major, &arch,
                                                &vendor_out, &probe->java_home, &version))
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
  java->real_executable = realpath (java->executable, NULL);
  java->major_version = major;
  java->arch = g_steal_pointer (&arch);
  java->version = g_steal_pointer (&version);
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

  /* Verify OS_ARCH matches the host machine so a foreign-arch JDK release
   * file is not accepted without actually probing the binary. */
  if (os_arch != NULL && *os_arch != '\0')
    {
      struct utsname uts;

      if (uname (&uts) == 0)
        {
          gboolean host_x64 = g_strcmp0 (uts.machine, "x86_64") == 0 ||
                              g_strcmp0 (uts.machine, "amd64") == 0;
          gboolean host_arm64 = g_strcmp0 (uts.machine, "aarch64") == 0 ||
                                g_strcmp0 (uts.machine, "arm64") == 0;
          gboolean release_x64 = g_strcmp0 (os_arch, "amd64") == 0 ||
                                 g_strcmp0 (os_arch, "x86_64") == 0 ||
                                 g_strcmp0 (os_arch, "x64") == 0;
          gboolean release_arm64 = g_strcmp0 (os_arch, "aarch64") == 0 ||
                                   g_strcmp0 (os_arch, "arm64") == 0;

          if ((host_x64 && !release_x64) || (host_arm64 && !release_arm64))
            return NULL;
        }
    }

  char *vendor = NULL;
  if (impl_version != NULL && g_str_has_prefix (impl_version, "Temurin-"))
    vendor = g_strdup ("Temurin");
  else if (implementor != NULL && *implementor != '\0' &&
           g_strcmp0 (implementor, "N/A") != 0)
    vendor = g_strdup (implementor);
  else
    /* Some Mojang runtimes omit IMPLEMENTOR. Ask the JVM for java.vendor. */
    return NULL;

  NuvashaLauncherJava *java = g_new0 (NuvashaLauncherJava, 1);
  java->executable = g_strdup (executable);
  java->real_executable = realpath (java->executable, NULL);
  java->major_version = major;
  java->arch = (os_arch != NULL && *os_arch != '\0') ? g_steal_pointer (&os_arch) : NULL;
  java->version = g_steal_pointer (&java_version);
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

  cached = nuvashalauncher_java_probe_cache_lookup (probe->executable, probe->cache_path);
  if (cached == NULL)
    {
      cached = try_probe_from_release (probe->executable);
      if (cached != NULL)
        nuvashalauncher_java_probe_cache_store (cached->executable, cached, probe->cache_path,
                                                !probe->defer_cache_save);
    }

  probe->resolved_java = cached;
  g_task_return_boolean (task, cached != NULL);
}

static gboolean
on_probe_timeout (gpointer user_data)
{
  Probe *probe = user_data;

  probe->timeout_source = 0;
  if (probe->process != NULL)
    g_subprocess_force_exit (probe->process);
  return G_SOURCE_REMOVE;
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

  probe->timeout_source = g_timeout_add_seconds (10, on_probe_timeout, probe);
  nuvashalauncher_task_scope_track_source (probe->scope, probe->timeout_source);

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
  probe->cache_path = nuvashalauncher_java_probe_cache_file_path ();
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
  nuvashalauncher_java_probe_cache_save_to_disk (cache_path);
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
      g_task_set_task_data (save_task, nuvashalauncher_java_probe_cache_file_path (), g_free);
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
    "/usr/local/lib/jvm",
    "/usr/java",
    "/usr/local/java",
    "/run/current-system/sw/lib/jvm",
    "/nix/var/nix/profiles/default/lib/jvm",
    "/opt",
    NULL
  };
  g_autoptr (GPtrArray) out = g_ptr_array_new_with_free_func (g_free);

  for (guint i = 0; system[i] != NULL; i++)
    g_ptr_array_add (out, g_strdup (system[i]));

  /* Flatpak OpenJDK SDK extensions (/usr/lib/sdk/openjdk<N>/jvm). */
  {
    g_autoptr (GDir) sdk_dir = g_dir_open ("/usr/lib/sdk", 0, NULL);
    const char *name;

    if (sdk_dir != NULL)
      {
        while ((name = g_dir_read_name (sdk_dir)) != NULL)
          {
            if (g_str_has_prefix (name, "openjdk"))
              {
                g_autofree char *jvm_dir =
                  g_build_filename ("/usr/lib/sdk", name, "jvm", NULL);
                if (g_file_test (jvm_dir, G_FILE_TEST_IS_DIR))
                  g_ptr_array_add (out, g_steal_pointer (&jvm_dir));
              }
          }
      }
  }

  g_ptr_array_add (out, g_build_filename (home, ".jdks", NULL));
  g_ptr_array_add (out, g_build_filename (home, ".sdkman", "candidates", "java", NULL));
  g_ptr_array_add (out, g_build_filename (home, ".asdf", "installs", "java", NULL));
  g_ptr_array_add (out, g_build_filename (home, ".local", "share", "mise", "installs", "java", NULL));
  g_ptr_array_add (out, g_build_filename (home, ".gradle", "jdks", NULL));
  g_ptr_array_add (out, g_build_filename (home, ".jenv", "versions", NULL));
  g_ptr_array_add (out, nuvashalauncher_java_default_dir_path ());
  g_ptr_array_add (out, NULL);

  return (char **) g_ptr_array_free (g_steal_pointer (&out), FALSE);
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
  stored = g_settings_get_strv (settings, NUVASHALAUNCHER_SETTINGS_CUSTOM_JAVA_PATHS_KEY);
  for (guint i = 0; stored != NULL && stored[i] != NULL; i++)
    {
      if (g_strcmp0 (stored[i], executable) == 0)
        return;
      g_ptr_array_add (paths, g_strdup (stored[i]));
    }

  g_ptr_array_add (paths, g_strdup (executable));
  g_ptr_array_add (paths, NULL);
  g_settings_set_strv (settings, NUVASHALAUNCHER_SETTINGS_CUSTOM_JAVA_PATHS_KEY,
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

  /* Direct JVM homes such as Flatpak's /app/jdk and $JAVA_HOME. */
  add_jvm_home (candidates, "/app/jdk");
  if (java_home != NULL && *java_home != '\0')
    add_jvm_home (candidates, java_home);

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
        {
          g_auto (GStrv) current = g_settings_get_strv (settings, NUVASHALAUNCHER_SETTINGS_CUSTOM_JAVA_PATHS_KEY);
          g_autoptr (GHashTable) initial_set =
            g_hash_table_new (g_str_hash, g_str_equal);
          g_autoptr (GHashTable) valid_set =
            g_hash_table_new (g_str_hash, g_str_equal);
          g_autoptr (GPtrArray) merged = g_ptr_array_new ();

          for (guint i = 0; scan->custom != NULL && scan->custom[i] != NULL; i++)
            g_hash_table_add (initial_set, scan->custom[i]);
          for (guint i = 0; scan->valid_custom[i] != NULL; i++)
            g_hash_table_add (valid_set, scan->valid_custom[i]);

          for (guint i = 0; current != NULL && current[i] != NULL; i++)
            {
              if (g_hash_table_contains (valid_set, current[i]) ||
                  !g_hash_table_contains (initial_set, current[i]))
                g_ptr_array_add (merged, current[i]);
            }
          g_ptr_array_add (merged, NULL);
          g_settings_set_strv (settings, NUVASHALAUNCHER_SETTINGS_CUSTOM_JAVA_PATHS_KEY,
                               (const char * const *) merged->pdata);
        }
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
                   ? g_settings_get_strv (settings, NUVASHALAUNCHER_SETTINGS_CUSTOM_JAVA_PATHS_KEY)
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
