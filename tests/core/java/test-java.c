/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Tests for nuvashalauncher-java.
 *
 * String parsing is pure; the GSubprocess machinery is covered with
 * fake "java" shell scripts in a temporary directory that print one of
 * the known version report shapes. Everything runs headless. */

/* symlink(), like realpath(), only exists under glibc's defaults. */
#define _GNU_SOURCE

#include "java/java.h"
#include "java/java-private.h"

#include <glib.h>
#include <glib/gstdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ---------------------------------------------------------- *
 * The same async wait the download tests use
 * ---------------------------------------------------------- */

typedef struct
{
  GMainLoop *loop;
  guint watchdog;
  gboolean timed_out;
} AsyncRun;

static gboolean
async_timeout (gpointer user_data)
{
  AsyncRun *run = user_data;

  run->timed_out = TRUE;
  g_main_loop_quit (run->loop);

  return G_SOURCE_REMOVE;
}

static void
run_one (AsyncRun *run)
{
  run->loop = g_main_loop_new (NULL, FALSE);
  run->watchdog = g_timeout_add_seconds (30, async_timeout, run);
  g_main_loop_run (run->loop);
  if (!run->timed_out)
    g_source_remove (run->watchdog);
  g_assert_false (run->timed_out);
  g_main_loop_unref (run->loop);
  run->loop = NULL;
}

/* ---------------------------------------------------------- *
 * Known version reports, the shapes OpenJDK, Temurin and the
 * support-era VMs publish
 * ---------------------------------------------------------- */

static const char *report_openjdk_25 =
  "openjdk version \"25.0.4.1\" 2026-08-18\n"
  "OpenJDK Runtime Environment (build 25.0.4.1)\n"
  "OpenJDK 64-Bit Server VM (build 25.0.4.1, mixed mode, sharing)\n";

static const char *report_openjdk_21 =
  "openjdk version \"21.0.3\" 2024-04-16 LTS\n"
  "OpenJDK Runtime Environment (build 21.0.3+9-LTS)\n"
  "OpenJDK 64-Bit Server VM (build 21.0.3+9-LTS, mixed mode, sharing)\n";

static const char *report_openjdk_17 =
  "openjdk version \"17.0.9\" 2023-10-17 LTS\n"
  "OpenJDK Runtime Environment (build 17.0.9+9-LTS)\n"
  "OpenJDK 64-Bit Server VM (build 17.0.9+9-LTS, mixed mode, sharing)\n";

static const char *report_oracle_18 =
  "java version \"1.8.0_382\"\n"
  "Java(TM) SE Runtime Environment (build 1.8.0_382-b05)\n"
  "Java HotSpot(TM) 64-Bit Server VM (build 25.382-b05, mixed mode)\n";

static const char *report_with_settings =
  "Property settings:\n"
  "    file.encoding = UTF-8\n"
  "    java.home = /usr/lib/jvm/java-25-openjdk\n"
  "    os.arch = amd64\n"
  "    os.version = 7.2.7-arch1-1\n"
  "\n"
  "openjdk version \"21.0.3\" 2024-04-16\n"
  "OpenJDK Runtime Environment (build 21.0.3+9)\n"
  "OpenJDK 64-Bit Server VM (build 21.0.3+9, mixed mode, sharing)\n";

static const char *report_adoptium =
  "openjdk version \"17.0.11\" 2024-04-16 LTS\n"
  "Eclipse Temurin 17 (build 17.0.11+9-LTS)\n"
  "Eclipse OpenJ9 64-Bit Server VM (build 17.0.11+9-LTS, mixed, sharing)\n";

static void
test_parse_banner_modern (void)
{
  g_autofree char *arch = NULL;
  g_autofree char *vendor = NULL;
  int major = 0;

  g_assert_true (nuvashalauncher_java_parse_version_full (report_openjdk_25, -1, &major,
                                         &arch, &vendor, NULL, NULL));
  g_assert_cmpint (major, ==, 25);
  g_assert_cmpstr (arch, ==, "64-bit");
  g_assert_cmpstr (vendor, ==, "OpenJDK");

  g_clear_pointer (&arch, g_free);
  g_clear_pointer (&vendor, g_free);
  g_assert_true (nuvashalauncher_java_parse_version_full (report_openjdk_21, -1, &major,
                                         &arch, &vendor, NULL, NULL));
  g_assert_cmpint (major, ==, 21);

  g_clear_pointer (&arch, g_free);
  g_clear_pointer (&vendor, g_free);
  g_assert_true (nuvashalauncher_java_parse_version_full (report_openjdk_17, -1, &major,
                                         &arch, &vendor, NULL, NULL));
  g_assert_cmpint (major, ==, 17);
}

static void
test_parse_banner_legacy_1_8 (void)
{
  g_autofree char *arch = NULL;
  g_autofree char *vendor = NULL;
  int major = 0;

  g_assert_true (nuvashalauncher_java_parse_version_full (report_oracle_18, -1, &major,
                                         &arch, &vendor, NULL, NULL));
  g_assert_cmpint (major, ==, 8);
  g_assert_cmpstr (arch, ==, "64-bit");
  g_assert_cmpstr (vendor, ==, "Java(TM) SE");
}

static void
test_parse_show_settings_picks_os_arch (void)
{
  g_autofree char *arch = NULL;
  g_autofree char *vendor = NULL;
  int major = 0;

  g_assert_true (nuvashalauncher_java_parse_version_full (report_with_settings, -1, &major,
                                         &arch, &vendor, NULL, NULL));
  g_assert_cmpint (major, ==, 21);
  g_assert_cmpstr (arch, ==, "amd64");
  g_assert_cmpstr (vendor, ==, "OpenJDK");
}

static void
test_parse_odd_reports_still_parse (void)
{
  g_autofree char *arch = NULL;
  g_autofree char *vendor = NULL;
  int major = 0;

  /* No "Runtime Environment" phrasing at all: the parser keeps what
   * it has instead of failing. */
  g_assert_true (nuvashalauncher_java_parse_version_full (report_adoptium, -1, &major,
                                         &arch, &vendor, NULL, NULL));
  g_assert_cmpint (major, ==, 17);
  g_assert_null (vendor);

  g_assert_false (nuvashalauncher_java_parse_version_full (
    "java version \"-1\"\n", -1, NULL, NULL, NULL, NULL, NULL));
  g_assert_false (nuvashalauncher_java_parse_version_full (
    "java version \"4294967317\"\n", -1, NULL, NULL, NULL, NULL, NULL));
  g_assert_false (nuvashalauncher_java_parse_version_full ("hello\nworld\n", -1, &major,
                                          &arch, &vendor, NULL, NULL));
  g_assert_false (nuvashalauncher_java_parse_version_full ("", -1, &major, &arch, &vendor, NULL, NULL));
  g_assert_false (nuvashalauncher_java_parse_version_full ("java version \"\"\n", -1, &major,
                                          &arch, &vendor, NULL, NULL));
}

/* ---------------------------------------------------------- *
 * Compatibility and selection
 * ---------------------------------------------------------- */

static GPtrArray *
fake_java_list (void)
{
  GPtrArray *list = g_ptr_array_new_with_free_func (
    (GDestroyNotify) nuvashalauncher_java_free);
  int majors[] = { 8, 17, 21, 25 };

  for (guint i = 0; i < G_N_ELEMENTS (majors); i++)
    {
      NuvashaLauncherJava *java = g_new0 (NuvashaLauncherJava, 1);

      java->executable =
        g_strdup_printf ("/fake/jdk/%d/bin/java", majors[i]);
      java->vendor = g_strdup ("OpenJDK");
      java->arch = g_strdup ("amd64");
      java->major_version = majors[i];
      g_ptr_array_add (list, java);
    }

  return list;
}

static void
test_best_compatible_prefers_closest (void)
{
  g_autoptr (GPtrArray) list = fake_java_list ();
  NuvashaLauncherJava *best;

  best = nuvashalauncher_java_best_compatible (list, 21);
  g_assert_nonnull (best);
  g_assert_cmpint (best->major_version, ==, 21);

  best = nuvashalauncher_java_best_compatible (list, 9);
  g_assert_nonnull (best);
  g_assert_cmpint (best->major_version, ==, 17);

  best = nuvashalauncher_java_best_compatible (list, 8);
  g_assert_nonnull (best);
  g_assert_cmpint (best->major_version, ==, 8);

  /* Newer than everything installed: there is no compatible Java. */
  g_assert_null (nuvashalauncher_java_best_compatible (list, 26));
}

/* A headless runtime cannot show the game, so a windowed one that is
 * newer wins over it; a headless one is still the answer when it is the
 * only thing that fits. */
static void
test_best_compatible_prefers_windowed (void)
{
  g_autoptr (GPtrArray) list =
    g_ptr_array_new_with_free_func ((GDestroyNotify) nuvashalauncher_java_free);
  NuvashaLauncherJava *head = g_new0 (NuvashaLauncherJava, 1);
  NuvashaLauncherJava *windowed = g_new0 (NuvashaLauncherJava, 1);
  NuvashaLauncherJava *best = NULL;

  head->executable = g_strdup ("/headless/17/bin/java");
  head->major_version = 17;
  head->headless = TRUE;

  windowed->executable = g_strdup ("/windowed/21/bin/java");
  windowed->major_version = 21;
  windowed->headless = FALSE;

  g_ptr_array_add (list, head);
  g_ptr_array_add (list, windowed);

  best = nuvashalauncher_java_best_compatible (list, 17);
  g_assert_nonnull (best);
  g_assert_cmpint (best->major_version, ==, 21);
  g_assert_false (best->headless);

  g_ptr_array_remove_index (list, 1);

  best = nuvashalauncher_java_best_compatible (list, 17);
  g_assert_nonnull (best);
  g_assert_true (best->headless);

  g_print ("ok - a windowed Java beats a headless one\n");
}

static void
test_compatibility_rule (void)
{
  g_autoptr (GPtrArray) list = fake_java_list ();
  NuvashaLauncherJava *java = g_ptr_array_index (list, 0); /* major 8 */

  g_assert_true (nuvashalauncher_java_is_compatible (java, 8));
  g_assert_true (nuvashalauncher_java_is_compatible (java, 1));
  g_assert_false (nuvashalauncher_java_is_compatible (java, 17));
}

static void
test_select_instance_then_closest (void)
{
  g_autoptr (GPtrArray) list = fake_java_list ();
  const NuvashaLauncherJava *picked;

  /* An explicitly selected newer compatible runtime is allowed for Java 17+,
   * while Java 8 requires Java 8 specifically. */
  picked = nuvashalauncher_java_select (list, "/fake/jdk/25/bin/java", 17);
  g_assert_nonnull (picked);
  g_assert_cmpint (picked->major_version, ==, 25);
  g_assert_null (nuvashalauncher_java_select (list, "/fake/jdk/25/bin/java", 8));

  /* Java 16 (Minecraft 1.17) falls back to Java 17 when 16 is not installed. */
  picked = nuvashalauncher_java_select (list, NULL, 16);
  g_assert_nonnull (picked);
  g_assert_cmpint (picked->major_version, ==, 17);

  /* An instance setting cannot force Java 8 onto Java 17. */
  g_assert_null (nuvashalauncher_java_select (list, "/fake/jdk/8/bin/java", 17));
  g_assert_null (nuvashalauncher_java_select (list, "/fake/jdk/25/bin/java", 26));

  /* Selection itself does not hide the configured runtime's headless state;
   * the launcher can then explain why it cannot run the game with it. */
  ((NuvashaLauncherJava *) g_ptr_array_index (list, 1))->headless = TRUE;
  picked = nuvashalauncher_java_select (list, "/fake/jdk/17/bin/java", 17);
  g_assert_nonnull (picked);
  g_assert_true (picked->headless);

  /* Older version documents omit javaVersion: zero means any usable Java,
   * both for an explicit instance choice and for automatic selection. */
  picked = nuvashalauncher_java_select (list, "/fake/jdk/17/bin/java", 0);
  g_assert_nonnull (picked);
  g_assert_cmpint (picked->major_version, ==, 17);
  picked = nuvashalauncher_java_select (list, NULL, 0);
  g_assert_nonnull (picked);
  g_assert_cmpint (picked->major_version, ==, 8);

  picked = nuvashalauncher_java_select (list, NULL, 21);
  g_assert_nonnull (picked);
  g_assert_cmpint (picked->major_version, ==, 21);

  /* Do not select a different major when the requested one is absent. */
  g_assert_null (nuvashalauncher_java_select (list, NULL, 22));

  /* An instance path detection never saw is not something this module
   * can fake: selection answers nothing. */
  g_assert_null (nuvashalauncher_java_select (list, "/elsewhere/bin/java", 8));
  g_assert_null (nuvashalauncher_java_select (list, NULL, 30));
}

/* ---------------------------------------------------------- *
 * Fake executables that print a known report
 * ---------------------------------------------------------- */

static char *
fake_java_dir (void)
{
  g_autofree char *dir = g_dir_make_tmp ("nuvashalauncher-test-java-XXXXXX", NULL);

  return g_steal_pointer (&dir);
}

static char *
write_fake_java (const char *dir,
                 const char *name,
                 const char *report)
{
  g_autofree char *path = g_build_filename (dir, name, NULL);
  g_autofree char *script = NULL;

  script = g_strdup_printf ("#!/bin/sh\n"
                            "cat <<'NUVASHALAUNCHER_REPORT'\n"
                            "%s"
                            "NUVASHALAUNCHER_REPORT\n",
                            report);

  if (!g_file_set_contents (path, script, -1, NULL) ||
      g_chmod (path, 0755) != 0)
    g_error ("the fake java at \"%s\" cannot be written", path);

  return g_steal_pointer (&path);
}

typedef struct
{
  AsyncRun run;
  GPtrArray *javas;
  GError *error;
  NuvashaLauncherJava *single;
  NuvashaLauncherTaskScope *operation;
} JavaCall;

static void
list_finished (GObject *source G_GNUC_UNUSED,
               GAsyncResult *result,
               gpointer user_data)
{
  JavaCall *call = user_data;

  call->javas = nuvashalauncher_java_probe_list_finish (result, &call->error);
  nuvashalauncher_task_scope_unref (call->operation);
  call->operation = NULL;
  g_main_loop_quit (call->run.loop);
}

static void
single_finished (GObject *source G_GNUC_UNUSED,
                 GAsyncResult *result,
                 gpointer user_data)
{
  JavaCall *call = user_data;

  call->single = nuvashalauncher_java_probe_finish (result, &call->error);
  nuvashalauncher_task_scope_unref (call->operation);
  call->operation = NULL;
  g_main_loop_quit (call->run.loop);
}

static void
test_probing_fake_scripts_and_dedup (void)
{
  g_autofree char *dir = fake_java_dir ();
  g_autofree char *script8 = write_fake_java (dir, "java-8",
                                              report_oracle_18);
  g_autofree char *script17 = write_fake_java (dir, "java-17",
                                               report_openjdk_17);
  g_autofree char *link8 = g_build_filename (dir, "java-8-link", NULL);
  char *executables[5];
  JavaCall call = { 0 };
  guint found8 = 0;
  guint found17 = 0;

   g_assert_cmpint (symlink (script8, link8), ==, 0);

  /* script8 and its symlink are the same real path, so only one of
   * them can be listed; a script exiting badly is skipped. */
  executables[0] = script8;
  executables[1] = link8;
  executables[2] = script17;
  executables[3] = "/definitely/not/a/java";
  executables[4] = NULL;

  call.javas = NULL;
  call.operation = nuvashalauncher_java_probe_list_async (g_strdupv (executables),
                                             list_finished, &call);
  run_one (&call.run);

  g_assert_no_error (call.error);
  g_assert_nonnull (call.javas);
  g_assert_cmpuint (call.javas->len, ==, 2);

  for (guint i = 0; i < call.javas->len; i++)
    {
      NuvashaLauncherJava *java = g_ptr_array_index (call.javas, i);

      if (java->major_version == 8)
        found8++;
      else if (java->major_version == 17)
        found17++;
    }

  g_assert_cmpuint (found8, ==, 1);
  g_assert_cmpuint (found17, ==, 1);
  g_ptr_array_free (call.javas, TRUE);
}

/* The same GSubprocess test harness, pointed at a roots list. */
static void
test_detect_list_jre_layout_and_dedup (void)
{
  g_autofree char *base = g_dir_make_tmp ("nuvashalauncher-detect-XXXXXX", NULL);
  g_autofree char *root = g_build_filename (base, "jvm", NULL);
  g_autofree char *jre_home = g_build_filename (root, "jre-8-home", NULL);
  g_autofree char *jre_home_bin =
    g_build_filename (jre_home, "jre", "bin", NULL);
  g_autofree char *jre_home_lib =
    g_build_filename (jre_home, "jre", "lib", NULL);
  g_autofree char *jdk8_home = g_build_filename (root, "jdk-8-home", NULL);
  g_autofree char *jdk8_bin = g_build_filename (jdk8_home, "bin", NULL);
  g_autofree char *jdk8_jre_bin = g_build_filename (jdk8_home, "jre", "bin", NULL);
  g_autofree char *jdk8_libawt_dir = g_build_filename (jdk8_home, "jre", "lib", "amd64", NULL);
  g_autofree char *jdk8_libawt = g_build_filename (jdk8_libawt_dir, "libawt_xawt.so", NULL);
  g_autofree char *real_home = g_build_filename (root, "real-25", NULL);
  g_autofree char *std_link = g_build_filename (root, "default", NULL);
  g_autofree char *plain = g_build_filename (root, "plain", NULL);
  g_autofree char *plain_bin = g_build_filename (plain, "bin", NULL);
  g_autofree char *head_home = g_build_filename (root, "headless-25", NULL);
  char *roots[3];
  JavaCall call = { 0 };
  guint found_jre = 0;
  guint found_jdk8 = 0;
  guint found_real = 0;
  guint found_head = 0;

  g_assert_cmpint (g_mkdir_with_parents (root, 0755), ==, 0);
  g_assert_cmpint (g_mkdir_with_parents (jre_home_bin, 0755), ==, 0);
  g_assert_cmpint (g_mkdir_with_parents (jre_home_lib, 0755), ==, 0);
  g_autofree char *real_home_bin = g_build_filename (real_home, "bin", NULL);
  g_autofree char *real_home_lib = g_build_filename (real_home, "lib", NULL);
  g_autofree char *head_home_bin = g_build_filename (head_home, "bin", NULL);
  g_autofree char *real_libawt =
    g_build_filename (real_home, "lib", "libawt_xawt.so", NULL);
  /* An OpenJDK 8 JRE keeps the bridge under an architecture directory,
     jre/lib/amd64/libawt_xawt.so. */
  g_autofree char *jre_libawt_dir =
    g_build_filename (jre_home_lib, "amd64", NULL);
  g_autofree char *jre_libawt =
    g_build_filename (jre_libawt_dir, "libawt_xawt.so", NULL);
  g_assert_cmpint (g_mkdir_with_parents (real_home_bin, 0755), ==, 0);
  g_assert_cmpint (g_mkdir_with_parents (real_home_lib, 0755), ==, 0);
  g_assert_cmpint (g_mkdir_with_parents (plain_bin, 0755), ==, 0);
  g_assert_cmpint (g_mkdir_with_parents (head_home_bin, 0755), ==, 0);

  /* Real installs fake relevant files. */
  g_autofree char *jre_java =
    write_fake_java (jre_home_bin, "java", report_oracle_18);
  g_assert_cmpint (g_mkdir_with_parents (jdk8_bin, 0755), ==, 0);
  g_assert_cmpint (g_mkdir_with_parents (jdk8_jre_bin, 0755), ==, 0);
  g_assert_cmpint (g_mkdir_with_parents (jdk8_libawt_dir, 0755), ==, 0);
  g_autofree char *jdk8_java =
    write_fake_java (jdk8_bin, "java", report_oracle_18);
  g_autofree char *jdk8_jre_java =
    write_fake_java (jdk8_jre_bin, "java", report_oracle_18);
  g_file_set_contents (jdk8_libawt, "fake", -1, NULL);
  g_assert_false (nuvashalauncher_java_is_executable (NULL));
  g_assert_false (nuvashalauncher_java_is_executable (""));
  g_assert_false (nuvashalauncher_java_is_executable (jdk8_bin));
  g_autofree char *preferred = java_find_executable_in_dir (jdk8_home);
  g_assert_cmpstr (preferred, ==, jdk8_java);
  g_assert_cmpint (g_chmod (jdk8_java, 0644), ==, 0);
  g_autofree char *fallback = java_find_executable_in_dir (jdk8_home);
  g_assert_cmpstr (fallback, ==, jdk8_jre_java);
  g_assert_cmpint (g_chmod (jdk8_java, 0755), ==, 0);
  g_autofree char *real_java = write_fake_java (real_home_bin, "java",
                                                report_openjdk_25);
  g_autofree char *head_java = write_fake_java (head_home_bin, "java",
                                                report_openjdk_25);

  /* The real java 8 layout carries it under jre/lib/amd64. */
  g_assert_cmpint (g_mkdir_with_parents (jre_libawt_dir, 0755), ==, 0);
  g_file_set_contents (jre_libawt, "fake", -1, NULL);

  /* The real java 25 carries it in <home>/lib. */
  g_file_set_contents (real_libawt, "fake", -1, NULL);

  /* A "default" directory that is a symlink to the main install: the
   * scan must list the install once, not twice. */
   g_assert_cmpint (symlink (real_home, std_link), ==, 0);

  /* A candidate that is not executable: skipped. */
  g_autofree char *plain_java =
    write_fake_java (plain_bin, "java", report_openjdk_21);

  chmod (plain_java, 0644);

  roots[0] = root;
  roots[1] = NULL;

  call.operation = nuvashalauncher_java_detect_list_async (roots, list_finished, &call);
  run_one (&call.run);

  g_assert_no_error (call.error);
  g_assert_nonnull (call.javas);

  for (guint i = 0; i < call.javas->len; i++)
    {
      NuvashaLauncherJava *java = g_ptr_array_index (call.javas, i);

      if (g_str_has_suffix (java->executable, "jre-8-home/jre/bin/java"))
        {
          found_jre++;
          g_assert_false (java->headless);
        }
      else if (g_str_has_suffix (java->executable, "jdk-8-home/bin/java"))
        {
          found_jdk8++;
          g_assert_false (java->headless);
        }
      else if (g_strstr_len (java->executable, -1, "real-25/bin/java") != NULL ||
               g_strstr_len (java->executable, -1, "default/bin/java") != NULL)
        {
          found_real++;
          g_assert_false (java->headless);
        }
      else if (g_str_has_suffix (java->executable, "headless-25/bin/java"))
        {
          found_head++;
          g_assert_true (java->headless);
        }
      else
        g_error ("unexpected entry: %s", java->executable);
    }

  g_assert_cmpuint (found_jre, ==, 1);
  g_assert_cmpuint (found_jdk8, ==, 1);
  g_assert_cmpuint (found_real, ==, 1);
  g_assert_cmpuint (found_head, ==, 1);

  g_ptr_array_free (call.javas, TRUE);
}

static void
test_detect_headless_roots (void)
{
  g_autofree char *base = g_dir_make_tmp ("nuvashalauncher-java-root-XXXXXX", NULL);
  g_autofree char *root = g_build_filename (base, "jvm", NULL);
  g_autofree char *full = g_build_filename (root, "jdk-full", NULL);
  g_autofree char *bare = g_build_filename (root, "jdk-bare", NULL);
  char *roots[2];
  JavaCall call = { 0 };

  g_autofree char *full_bin = g_build_filename (full, "bin", NULL);
  g_autofree char *full_lib = g_build_filename (full, "lib", NULL);
  g_autofree char *bare_bin = g_build_filename (bare, "bin", NULL);
  g_autofree char *full_libawt =
    g_build_filename (full, "lib", "libawt_xawt.so", NULL);

  g_assert_cmpint (g_mkdir_with_parents (full_bin, 0755), ==, 0);
  g_assert_cmpint (g_mkdir_with_parents (full_lib, 0755), ==, 0);
  g_assert_cmpint (g_mkdir_with_parents (bare_bin, 0755), ==, 0);

  g_autofree char *full_java = write_fake_java (full_bin, "java",
                                                report_openjdk_25);
  g_autofree char *bare_java = write_fake_java (bare_bin, "java",
                                                report_openjdk_25);
  g_file_set_contents (full_libawt, "fake", -1, NULL);

  roots[0] = root;
  roots[1] = NULL;
  call.operation = nuvashalauncher_java_detect_list_async (roots, list_finished, &call);
  run_one (&call.run);

  g_assert_no_error (call.error);
  g_assert_nonnull (call.javas);
  g_assert_cmpuint (call.javas->len, ==, 2);

  for (guint i = 0; i < call.javas->len; i++)
    {
      NuvashaLauncherJava *java = g_ptr_array_index (call.javas, i);

      if (g_strstr_len (java->executable, -1, "jdk-full") != NULL)
        g_assert_false (java->headless);
      else if (g_strstr_len (java->executable, -1, "jdk-bare") != NULL)
        g_assert_true (java->headless);
      else
        g_error ("unexpected entry: %s", java->executable);
    }

  g_ptr_array_free (call.javas, TRUE);
}

static void
test_cancelled_probe (void)
{
  g_autofree char *dir = fake_java_dir ();
  g_autofree char *script = write_fake_java (dir, "java-cancel", report_with_settings);
  JavaCall call = { 0 };

  call.operation = nuvashalauncher_java_probe_async (script, single_finished, &call);
  nuvashalauncher_task_scope_cancel (call.operation);
  run_one (&call.run);

  g_assert_error (call.error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
  g_assert_null (call.single);
  g_clear_error (&call.error);
}

static void
test_probing_parses_the_report (void)
{
  g_autofree char *dir = fake_java_dir ();
  g_autofree char *script = write_fake_java (dir, "java-show-settings",
                                             report_with_settings);
  JavaCall call = { 0 };

  call.operation = nuvashalauncher_java_probe_async (script, single_finished, &call);
  run_one (&call.run);

  g_assert_no_error (call.error);
  g_assert_nonnull (call.single);
  g_assert_cmpint (call.single->major_version, ==, 21);
  g_assert_cmpstr (call.single->arch, ==, "amd64");
  g_assert_cmpstr (call.single->vendor, ==, "OpenJDK");
  g_assert_cmpstr (call.single->executable, ==, script);

  nuvashalauncher_java_free (call.single);
}

static char *
counting_java_script (const char *counter_path, const char *report)
{
  return g_strdup_printf (
    "#!/bin/sh\n"
    "echo x >> \"%s\"\n"
    "cat <<'NUVASHALAUNCHER_REPORT'\n"
    "%s"
    "NUVASHALAUNCHER_REPORT\n",
    counter_path, report);
}

static void
assert_java_17_probe (const char *script_path)
{
  JavaCall call = { 0 };
  call.operation = nuvashalauncher_java_probe_async (script_path, single_finished, &call);
  run_one (&call.run);
  g_assert_no_error (call.error);
  g_assert_nonnull (call.single);
  g_assert_cmpint (call.single->major_version, ==, 17);
  nuvashalauncher_java_free (call.single);
}

static const char java17_report[] =
    "openjdk version \"17.0.10\" 2024-01-16\n"
    "OpenJDK Runtime Environment (build 17.0.10+7)\n"
    "OpenJDK 64-Bit Server VM (build 17.0.10+7, mixed mode)\n";

static void
test_probing_caches_and_invalidates (void)
{
  g_autofree char *dir = fake_java_dir ();
  g_autofree char *counter_path = g_build_filename (dir, "count", NULL);
  g_autofree char *script_path = g_build_filename (dir, "java-cached", NULL);
  g_autofree char *script_v21 = counting_java_script (counter_path, report_with_settings);
  g_autofree char *script_v17 = counting_java_script (counter_path, java17_report);
  g_autofree char *counts = NULL;
  gsize len = 0;

  g_assert_true (g_file_set_contents (script_path, script_v21, -1, NULL));
  g_assert_cmpint (g_chmod (script_path, 0755), ==, 0);

  for (int i = 0; i < 2; i++)
    {
      JavaCall call = { 0 };
      call.operation = nuvashalauncher_java_probe_async (script_path, single_finished, &call);
      run_one (&call.run);
      g_assert_no_error (call.error);
      g_assert_nonnull (call.single);
      g_assert_cmpint (call.single->major_version, ==, 21);
      nuvashalauncher_java_free (call.single);
    }

  g_assert_true (g_file_get_contents (counter_path, &counts, &len, NULL));
  g_assert_cmpuint (len, ==, 2); /* one "x\n" */
  g_clear_pointer (&counts, g_free);

  /* Replacing the binary invalidates the cache entry. */
  g_assert_true (g_file_set_contents (script_path, script_v17, -1, NULL));
  g_assert_cmpint (g_chmod (script_path, 0755), ==, 0);

  assert_java_17_probe (script_path);

  g_assert_true (g_file_get_contents (counter_path, &counts, &len, NULL));
  g_assert_cmpuint (len, ==, 4); /* two "x\n" */
}

static void
test_probe_cache_persists_to_disk (void)
{
  g_autofree char *dir = fake_java_dir ();
  g_autofree char *counter_path = g_build_filename (dir, "count", NULL);
  g_autofree char *script_path = g_build_filename (dir, "java-disk-cached", NULL);
  g_autofree char *cache_path = g_build_filename (g_get_user_cache_dir (),
                                                  "nuvashalauncher", "java-cache.json", NULL);
  g_autofree char *script_v21 = counting_java_script (counter_path, report_with_settings);
  g_autofree char *script_v17 = counting_java_script (counter_path, java17_report);
  g_autofree char *counts = NULL;
  gsize len = 0;

  nuvashalauncher_java_cache_reset_for_tests ();
  g_assert_true (g_file_set_contents (script_path, script_v21, -1, NULL));
  g_assert_cmpint (g_chmod (script_path, 0755), ==, 0);

  {
    JavaCall call = { 0 };
    call.operation = nuvashalauncher_java_probe_async (script_path, single_finished, &call);
    run_one (&call.run);
    g_assert_no_error (call.error);
    g_assert_nonnull (call.single);
    g_assert_cmpint (call.single->major_version, ==, 21);
    nuvashalauncher_java_free (call.single);
  }

  g_assert_true (g_file_test (cache_path, G_FILE_TEST_IS_REGULAR));

  /* Drop the in-memory table and re-probe: must hit java-cache.json without spawning. */
  nuvashalauncher_java_cache_reset_for_tests ();
  {
    JavaCall call = { 0 };
    call.operation = nuvashalauncher_java_probe_async (script_path, single_finished, &call);
    run_one (&call.run);
    g_assert_no_error (call.error);
    g_assert_nonnull (call.single);
    g_assert_cmpint (call.single->major_version, ==, 21);
    g_autofree char *resolved = realpath (script_path, NULL);
    g_assert_cmpstr (call.single->real_executable, ==, resolved);
    g_assert_cmpstr (call.single->version, ==, "21.0.3");
    nuvashalauncher_java_free (call.single);
  }

  g_assert_true (g_file_get_contents (counter_path, &counts, &len, NULL));
  g_assert_cmpuint (len, ==, 2); /* still one "x\n" */
  g_clear_pointer (&counts, g_free);

  /* Overwriting the script invalidates the persisted entry. */
  g_assert_true (g_file_set_contents (script_path, script_v17, -1, NULL));
  g_assert_cmpint (g_chmod (script_path, 0755), ==, 0);
  nuvashalauncher_java_cache_reset_for_tests ();
  assert_java_17_probe (script_path);

  g_assert_true (g_file_get_contents (counter_path, &counts, &len, NULL));
  g_assert_cmpuint (len, ==, 4); /* two "x\n" */
}

static void
test_java_dir (void)
{
  g_autofree char *java_dir = nuvashalauncher_java_default_dir_path ();
  g_autofree char *expected_parent = g_build_filename (g_get_user_data_dir (), "nuvashalauncher", "java", NULL);

  g_assert_nonnull (java_dir);
  g_assert_cmpstr (java_dir, ==, expected_parent);
}

static void
test_probe_missing_implementor (void)
{
  g_autofree char *dir = fake_java_dir ();
  g_autofree char *bin = g_build_filename (dir, "bin", NULL);
  g_autofree char *release = g_build_filename (dir, "release", NULL);
  g_assert_cmpint (g_mkdir_with_parents (bin, 0755), ==, 0);
  g_assert_true (g_file_set_contents (release, "JAVA_VERSION=\"25.0.5.1\"\n", -1, NULL));
  g_autofree char *exe = write_fake_java (bin, "java",
    "    java.vendor = Microsoft\n    java.version = 25.0.5.1\n    os.arch = amd64\n");
  JavaCall call = { 0 };
  call.operation = nuvashalauncher_java_probe_async (exe, single_finished, &call);
  run_one (&call.run);
  g_assert_no_error (call.error);
  g_assert_nonnull (call.single);
  g_assert_cmpstr (call.single->vendor, ==, "Microsoft");
  g_assert_cmpstr (call.single->version, ==, "25.0.5.1");
  g_assert_cmpstr (call.single->arch, ==, "amd64");
  nuvashalauncher_java_free (call.single);
}

static void
test_probe_release_file_fast_path (void)
{
  g_autofree char *dir = fake_java_dir ();
  g_autofree char *home = g_build_filename (dir, "jdk21", NULL);
  g_autofree char *bin_dir = g_build_filename (home, "bin", NULL);
  g_autofree char *java_exec = g_build_filename (bin_dir, "java", NULL);
  g_autofree char *release_path = g_build_filename (home, "release", NULL);
  JavaCall call = { 0 };

  nuvashalauncher_java_cache_reset_for_tests ();
  g_assert_cmpint (g_mkdir_with_parents (bin_dir, 0755), ==, 0);
  g_assert_true (g_file_set_contents (java_exec, "#!/bin/sh\nexit 1\n", -1, NULL));
  g_assert_cmpint (g_chmod (java_exec, 0755), ==, 0);
#if defined(__aarch64__) || defined(_M_ARM64)
  const char *host_arch = "aarch64";
#else
  const char *host_arch = "amd64";
#endif
  g_autofree char *release_contents = g_strdup_printf (
    "JAVA_VERSION=\"21.0.5\"\n"
    "JAVA_VERSION=\"17.0.1\"\n"
    "OS_ARCH=\"%s\"\n"
    "IMPLEMENTOR=\"Eclipse Adoptium\"\n"
    "IMPLEMENTOR_VERSION=\"Temurin-21.0.5+11\"\n",
    host_arch);
  g_assert_true (g_file_set_contents (release_path, release_contents, -1, NULL));

  call.operation = nuvashalauncher_java_probe_async (java_exec, single_finished, &call);
  run_one (&call.run);

  g_assert_no_error (call.error);
  g_assert_nonnull (call.single);
  g_assert_cmpint (call.single->major_version, ==, 21);
  g_assert_cmpstr (call.single->arch, ==, host_arch);
  g_assert_cmpstr (call.single->vendor, ==, "Temurin");
  nuvashalauncher_java_free (call.single);
}

int
main (void)
{
  g_print ("# Java detection tests\n");

  test_java_dir ();
  g_print ("ok - launcher java dir is created under user data directory\n");

  test_parse_banner_modern ();
  g_print ("ok - modern banners parse like 25, 21 and 17\n");

  test_parse_banner_legacy_1_8 ();
  g_print ("ok - the 1.8 banner is treated as major 8\n");

  test_parse_show_settings_picks_os_arch ();
  g_print ("ok - os.arch wins over the 64-Bit line when both are there\n");

  test_parse_odd_reports_still_parse ();
  g_print ("ok - odd vendors parse and garbage does not\n");

  test_compatibility_rule ();
  g_print ("ok - compatible means major >= the required one\n");

  test_best_compatible_prefers_closest ();
  g_print ("ok - the closest compatible Java is preferred\n");

  test_best_compatible_prefers_windowed ();

  test_select_instance_then_closest ();
  g_print ("ok - the instance's Java, else the closest compatible one\n");

  test_probing_fake_scripts_and_dedup ();
  g_print ("ok - siblings and symlinks probe once, dead paths are skipped\n");

  test_cancelled_probe ();
  test_probing_parses_the_report ();
  g_print ("ok - probing a script parses its known report\n");

  test_probing_caches_and_invalidates ();
  g_print ("ok - probing caches unchanged executables and invalidates on change\n");

  test_probe_cache_persists_to_disk ();
  g_print ("ok - Java probe cache persists to disk across resets and invalidates on change\n");

  test_detect_list_jre_layout_and_dedup ();
  g_print ("ok - jre layout is found, symlink dirs dedup and non-executables are skipped\n");

  test_detect_headless_roots ();
  g_print ("ok - libawt_xawt.so presence decides the headless flag\n");

  test_probe_missing_implementor ();
  test_probe_release_file_fast_path ();
  g_print ("ok - <home>/release fast path probes Java without spawning subprocess\n");

  return 0;
}
