/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Detect and inspect Java runtimes without blocking the main loop. */

/* realpath() is provided by glibc; nuvashalauncher targets Linux. */
#define _GNU_SOURCE

#include "java.h"
#include "java-private.h"
#include "util/fs.h"
#include "util/task.h"

#include <gio/gio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

gboolean
nuvashalauncher_java_is_executable (const char *path)
{
  return path != NULL && *path != '\0' &&
         g_file_test (path, G_FILE_TEST_IS_REGULAR) &&
         g_file_test (path, G_FILE_TEST_IS_EXECUTABLE);
}

/* JDK 8 may provide both binaries. Prefer the JDK and list it only once. */
char *
java_find_executable_in_dir (const char *root)
{
  static const char *const paths[] = { JAVA_EXECUTABLE_PATH, "jre/" JAVA_EXECUTABLE_PATH };

  for (gsize i = 0; i < G_N_ELEMENTS (paths); i++)
    {
      g_autofree char *candidate = g_build_filename (root, paths[i], NULL);
      if (nuvashalauncher_java_is_executable (candidate))
        return g_steal_pointer (&candidate);
    }

  return NULL;
}

/* TRUE when <base>/lib holds AWT's X11 bridge, either straight in lib/
 * (OpenJDK 9 and newer) or under an architecture directory such as
 * lib/amd64/ (OpenJDK 8). A headless package carries
 * libawt_headless.so instead, so neither is there. */
static gboolean
home_has_xawt (const char *base)
{
  g_autofree char *lib = g_build_filename (base, "lib", NULL);
  g_autofree char *direct = g_build_filename (lib, "libawt_xawt.so", NULL);
  g_autoptr (GDir) dir = NULL;
  const char *name = NULL;

  if (g_file_test (direct, G_FILE_TEST_EXISTS))
    return TRUE;

  dir = g_dir_open (lib, 0, NULL);

  if (dir == NULL)
    return FALSE;

  while ((name = g_dir_read_name (dir)) != NULL)
    {
      g_autofree char *sub =
        g_build_filename (lib, name, "libawt_xawt.so", NULL);

      if (g_file_test (sub, G_FILE_TEST_EXISTS))
        return TRUE;
    }

  return FALSE;
}

gboolean
java_home_has_xawt (const char *base)
{
  if (base == NULL || *base == '\0')
    return FALSE;

  if (home_has_xawt (base))
    return TRUE;

  {
    g_autofree char *jre = g_build_filename (base, "jre", NULL);
    if (home_has_xawt (jre))
      return TRUE;
  }

  /* NixOS and some distro wrappers place the real JDK under <home>/lib/openjdk. */
  {
    g_autofree char *openjdk = g_build_filename (base, "lib", "openjdk", NULL);
    if (home_has_xawt (openjdk))
      return TRUE;
  }

  return FALSE;
}

/* True when this JVM can open a window: its home, or the JRE a JDK keeps
 * under jre/, holds AWT's X11 bridge. The executable is resolved first,
 * because a /usr/bin/java or a jvm/default link points somewhere else. */
gboolean
java_has_xawt (const char *executable)
{
  g_autofree char *located = NULL;
  const char *target = executable;
  g_autofree char *real = NULL;
  g_autofree char *dir = NULL;
  g_autofree char *home = NULL;

  if (executable == NULL || *executable == '\0')
    return FALSE;

  if (strchr (executable, G_DIR_SEPARATOR) == NULL)
    {
      located = g_find_program_in_path (executable);
      if (located == NULL)
        return FALSE;
      target = located;
    }

  real = realpath (target, NULL);
  if (real == NULL)
    return FALSE;

  /* <home>/bin/java -> <home>; a JDK's own JRE is <home>/jre. */
  dir = g_path_get_dirname (real);
  home = g_path_get_dirname (dir);

  return java_home_has_xawt (home);
}

GQuark
nuvashalauncher_java_error_quark (void)
{
  return g_quark_from_static_string ("nuvashalauncher-java-error");
}

void
nuvashalauncher_java_free (NuvashaLauncherJava *java)
{
  if (java == NULL)
    return;

  g_free (java->executable);
  g_free (java->real_executable);
  g_free (java->arch);
  g_free (java->version);
  g_free (java->vendor);
  g_free (java);
}

gboolean
nuvashalauncher_java_is_compatible (const NuvashaLauncherJava *java, int required_major)
{
  g_return_val_if_fail (java != NULL, FALSE);

  if (required_major <= 0)
    return java->major_version > 0;

  /* Minecraft versions requiring Java 8 (<= 1.16.5) use LWJGL 2 and
   * URLClassLoader assumptions that break on Java 9+. */
  if (required_major <= 8)
    return java->major_version == 8;

  /* Minecraft 1.17 declared Java 16 (EOL); Java 17 LTS is drop-in compatible. */
  if (required_major == 16)
    return java->major_version == 16 || java->major_version == 17;

  return java->major_version >= required_major;
}

/* The real file a path names, resolving symlinks. realpath(3) is used
 * so that the same JVM reached through two spellings counts once. */
char *
real_path (const char *path)
{
  char *resolved = realpath (path, NULL);

  if (resolved == NULL)
    return g_strdup (path);

  return resolved;
}

NuvashaLauncherJava *
nuvashalauncher_java_best_compatible (GPtrArray *javas, int required_major)
{
  NuvashaLauncherJava *best = NULL;          /* the closest one that can open a window */
  NuvashaLauncherJava *best_headless = NULL; /* fallback when no windowed runtime fits */

  g_return_val_if_fail (javas != NULL, NULL);

  for (guint i = 0; i < javas->len; i++)
    {
      NuvashaLauncherJava *java = g_ptr_array_index (javas, i);

      if (!nuvashalauncher_java_is_compatible (java, required_major))
        continue;

      /* A headless runtime cannot show the game, so one that can is
         worth a larger major version: the game wants Java N or newer,
         and a newer windowed Java runs it. */
      if (java->headless)
        {
          if (best_headless == NULL ||
              java->major_version < best_headless->major_version)
            best_headless = java;
        }
      else if (best == NULL || java->major_version < best->major_version)
        best = java;
    }

  return best != NULL ? best : best_headless;
}

/* True when @path_real resolves to the same file as the NuvashaLauncherJava this
 * entry matches. */
static gboolean
java_matches_real (NuvashaLauncherJava *java,
                   const char          *raw_path,
                   const char          *path_real)
{
  if (g_strcmp0 (java->executable, raw_path) == 0 ||
      g_strcmp0 (java->executable, path_real) == 0)
    return TRUE;

  {
    g_autofree char *java_real = real_path (java->executable);

    return g_strcmp0 (java_real, path_real) == 0;
  }
}

const NuvashaLauncherJava *
nuvashalauncher_java_select (GPtrArray  *javas,
                 const char *instance_java_path,
                 int         required_major)
{
  g_return_val_if_fail (javas != NULL, NULL);

  if (instance_java_path != NULL)
    {
      g_autofree char *path_real = real_path (instance_java_path);

      for (guint i = 0; i < javas->len; i++)
        {
          NuvashaLauncherJava *java = g_ptr_array_index (javas, i);

          if (java_matches_real (java, instance_java_path, path_real))
            {
               /* An explicit path is preferred, and any compatible runtime
                * (>= required_major) satisfies it. A zero requirement means the
                * version document did not declare one. */
                return required_major == 0 ||
                       nuvashalauncher_java_is_compatible (java, required_major)
                         ? java : NULL;
            }
        }

      /* The instance points at a Java detection cannot see; it is the
       * instance's decision either way. */
      return NULL;
    }

  /* Older version documents do not declare a Java version. Pick the
   * closest usable runtime. */
  if (required_major == 0)
    return nuvashalauncher_java_best_compatible (javas, 0);

  /* Automatic selection prefers the exact requested major version. For
   * Java 16 (Minecraft 1.17, now EOL), fall back to Java 17 LTS if 16 is absent. */
  NuvashaLauncherJava *best_headless = NULL;
  for (guint i = 0; i < javas->len; i++)
    {
      NuvashaLauncherJava *java = g_ptr_array_index (javas, i);

      if (java->major_version == required_major)
        {
          if (!java->headless)
            return java;
          if (best_headless == NULL)
            best_headless = java;
        }
    }

  if (required_major == 16)
    {
      for (guint i = 0; i < javas->len; i++)
        {
          NuvashaLauncherJava *java = g_ptr_array_index (javas, i);

          if (java->major_version == 17)
            {
              if (!java->headless)
                return java;
              if (best_headless == NULL)
                best_headless = java;
            }
        }
    }

  return best_headless;
}

char *
nuvashalauncher_java_default_dir_path (void)
{
  return nuvashalauncher_data_get_java_directory ();
}

char *
nuvashalauncher_java_get_dir (void)
{
  char *dir = nuvashalauncher_java_default_dir_path ();

  g_mkdir_with_parents (dir, 0755);
  return dir;
}
