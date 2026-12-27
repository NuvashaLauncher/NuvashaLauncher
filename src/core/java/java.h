/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* NuvashaLauncherJava: a usable Java runtime on this machine, and how to find it.
 *
 * Detection runs the well-known locations of a JDK on Linux and asks
 * each candidate executable what it is, so nothing here hard-codes a
 * version or a path. Parsing the output of `java -version` is plain
 * synchronous work; probing a candidate is a GSubprocess on the main
 * context. */

#ifndef NUVASHALAUNCHER_JAVA_H
#define NUVASHALAUNCHER_JAVA_H

#include <gio/gio.h>

#include "util/task.h"

G_BEGIN_DECLS

/* Checks file type and permissions only. Runtime detection probes the JVM. */
gboolean nuvashalauncher_java_is_executable (const char *path);

#define NUVASHALAUNCHER_JAVA_ERROR (nuvashalauncher_java_error_quark ())

typedef enum {
  NUVASHALAUNCHER_JAVA_ERROR_IO,   /* the subprocess could not be run or read */
  NUVASHALAUNCHER_JAVA_ERROR_PARSE /* the output was not a version report */
} NuvashaLauncherJavaError;

GQuark nuvashalauncher_java_error_quark (void);

/* One Java runtime. @executable is the path that was probed, @arch the
 * os.arch of that JVM ("64-bit"/"32-bit" when only the -version
 * banner could be read), @vendor what `java -version` reports, e.g.
 * "OpenJDK". @headless is TRUE when the JVM is missing AWT's X11
 * bridge and cannot run a game. */
typedef struct {
  char *executable;
  char *real_executable;
  char *arch;
  char *vendor;
  int major_version; /* 8, 17, 21, 25, ... */
  char *version; /* full runtime version, e.g. 21.0.5 */
  gboolean headless;
} NuvashaLauncherJava;

void nuvashalauncher_java_free (NuvashaLauncherJava *java);

G_DEFINE_AUTOPTR_CLEANUP_FUNC (NuvashaLauncherJava, nuvashalauncher_java_free)

/* FALSE when this Java is older than the one the version document
 * wants (its javaVersion.majorVersion). */
gboolean nuvashalauncher_java_is_compatible (const NuvashaLauncherJava *java, int required_major);

/* The argument of `java -version`, straight from the executable:
 * "1.8.0_x" is 8, "17.0.x" is 17, "21" is 21. Works on the banner
 * alone and on the full -XshowSettings:properties output when that is
 * what is given. Returns FALSE when there is nothing to parse. */
gboolean nuvashalauncher_java_parse_version (const char  *output,
                                 gssize       length,
                                 int         *major_version,
                                 char       **architecture,
                                 char       **vendor);

/* The closest Java that still satisfies the instance: the compatible
 * one with the smallest major version, NULL when none fits. A runtime
 * that can open a window beats a headless one, even a newer major,
 * because a headless runtime cannot show the game at all. */
NuvashaLauncherJava *nuvashalauncher_java_best_compatible (GPtrArray *javas, int required_major);

/* Picks the Java an instance will run with: the instance setting wins,
 * and when it names none the exact required major is selected when it is
 * detected. There is no automatic fallback to another major, and no global
 * default: a runtime is the instance's own choice.
 * @javas holds what detection found; nothing here requires every
 * candidate to be in it. */
const NuvashaLauncherJava *nuvashalauncher_java_select (GPtrArray *javas,
                                const char *instance_java_path,
                                int         required_major);

/* Runs "<executable> -XshowSettings:properties -version" (stderr is merged
 * into stdout) and parses what comes back. */
NuvashaLauncherTaskScope *nuvashalauncher_java_probe_async (const char *executable,
                                     GAsyncReadyCallback callback,
                                     gpointer user_data);

/* Persists a successfully probed custom runtime for all instance rows. */
void nuvashalauncher_java_register_custom_path (const char *executable);

/* (transfer full). Errors from the spawn, from NUVASHALAUNCHER_JAVA_ERROR and
 * G_IO_ERROR_CANCELLED for a cancelled caller. */
NuvashaLauncherJava *nuvashalauncher_java_probe_finish (GAsyncResult  *result,
                                GError       **error);

/* One async probe per candidate, skipping the ones that do not report a
 * version, deduplicated by the resolved real path of @executables
 * (elements are stolen into the result in the order they were probed).
 * @executables is NULL-terminated. */
NuvashaLauncherTaskScope *nuvashalauncher_java_probe_list_async (char **executables,
                                         GAsyncReadyCallback callback,
                                         gpointer user_data);

/* (transfer full). The array holds NuvashaLauncherJava* with nuvashalauncher_java_free() as
 * the element and the array free function, so
 * g_ptr_array_unref() drops everything. */
GPtrArray *nuvashalauncher_java_probe_list_finish (GAsyncResult  *result,
                                       GError       **error);

/* Probes every candidate Linux has at hand: bin/java and
 * jre/bin/java inside each entry of the default search roots
 * (/usr/lib/jvm, /usr/lib64/jvm, /usr/java, /usr/local/java, /opt,
 * ~/.jdks, ~/.sdkman/candidates/java, ~/.asdf/installs/java,
 * ~/.local/share/mise/installs/java), $JAVA_HOME/bin/java and the
 * "java" on $PATH. Same result shape as nuvashalauncher_java_probe_list_finish(). */
NuvashaLauncherTaskScope *nuvashalauncher_java_detect_async (GAsyncReadyCallback callback,
                                     gpointer user_data);

GPtrArray *nuvashalauncher_java_detect_finish (GAsyncResult  *result,
                                   GError       **error);

/* Same as nuvashalauncher_java_detect_async(), but over caller-given roots only:
 * for each root every subdirectory is treated as a possible JVM home
 * with both <home>/bin/java and <home>/jre/bin/java checked. This is
 * what a headless test uses to scan fake VMs in a temp directory.
 * Unlike nuvashalauncher_java_detect_async() it never reaches $JAVA_HOME, $PATH
 * or anything outside the given roots. */
NuvashaLauncherTaskScope *nuvashalauncher_java_detect_list_async (char **roots,
                                          GAsyncReadyCallback callback,
                                          gpointer user_data);

/* Returns the launcher-managed Java directory below g_get_user_data_dir(),
 * creating it if it does not yet exist. In Flatpak, this resolves to
 * ~/.var/app/io.github.nuvashalauncher.nuvashalauncher/data/nuvashalauncher/java;
 * otherwise ~/.local/share/nuvashalauncher/java. */
char *nuvashalauncher_java_get_dir (void);
char *nuvashalauncher_java_default_dir_path (void);

typedef struct _NuvashaLauncherJavaProbeCache NuvashaLauncherJavaProbeCache;

NuvashaLauncherJavaProbeCache *nuvashalauncher_java_probe_cache_new (void);
void nuvashalauncher_java_probe_cache_free (NuvashaLauncherJavaProbeCache *cache);
NuvashaLauncherJavaProbeCache *nuvashalauncher_java_probe_cache_get_default (void);

G_END_DECLS

#endif /* NUVASHALAUNCHER_JAVA_H */
