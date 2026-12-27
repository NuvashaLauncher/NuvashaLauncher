/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "launcher/launcher-private.h"
#include "launcher/launcher.h"
#include "util/task.h"
#include "java/java.h"
#include "instance/instance.h"
#include "minecraft/minecraft-resolve.h"
#include "minecraft/minecraft-versions.h"
#include "minecraft/server-address.h"

#include <glib.h>
#include <glib/gstdio.h>
#include <stdlib.h>

static char *root;

static NuvashaLauncherInstance *
create_test_instance (const char *name)
{
  g_autofree char *dir = g_build_filename (root, name, NULL);
  g_autoptr (GError) error = NULL;
  NuvashaLauncherInstance *instance = NULL;

  g_assert_cmpint (g_mkdir_with_parents (dir, 0755), ==, 0);
  instance = nuvashalauncher_instance_new (NULL, name, dir, "1.20.1",
                                           NUVASHALAUNCHER_LOADER_VANILLA, &error);
  g_assert_no_error (error);
  g_assert_nonnull (instance);
  return instance;
}

static void
test_choose_java_compatible_and_headless (void)
{
  g_autoptr (NuvashaLauncherInstance) instance = create_test_instance ("java-inst");
  g_autoptr (NuvashaLauncher) launcher = nuvashalauncher_launcher_new (instance, NULL, NULL);
  g_autoptr (GPtrArray) javas = g_ptr_array_new_with_free_func ((GDestroyNotify) nuvashalauncher_java_free);
  g_autofree char *inst_java = NULL;
  const NuvashaLauncherJava *chosen = NULL;

  /* No Javas available */
  chosen = choose_java (launcher, javas, 17, &inst_java);
  g_assert_null (chosen);
  g_assert_cmpint (nuvashalauncher_launcher_get_state (launcher), ==, NUVASHALAUNCHER_LAUNCH_FAILED);

  /* Add headless Java runtime */
  NuvashaLauncherJava *headless = g_new0 (NuvashaLauncherJava, 1);
  headless->executable = g_strdup ("/usr/bin/fake-headless-java");
  headless->major_version = 17;
  headless->headless = TRUE;
  g_ptr_array_add (javas, headless);

  chosen = choose_java (launcher, javas, 17, &inst_java);
  g_assert_null (chosen);
  g_assert_cmpint (nuvashalauncher_launcher_get_state (launcher), ==, NUVASHALAUNCHER_LAUNCH_FAILED);

  /* Add compatible desktop Java */
  NuvashaLauncherJava *desktop = g_new0 (NuvashaLauncherJava, 1);
  desktop->executable = g_strdup ("/usr/bin/fake-desktop-java");
  desktop->major_version = 17;
  desktop->version = g_strdup ("17.0.10");
  desktop->vendor = g_strdup ("Temurin");
  desktop->arch = g_strdup ("amd64");
  desktop->headless = FALSE;
  g_ptr_array_add (javas, desktop);

  chosen = choose_java (launcher, javas, 17, &inst_java);
  g_assert_nonnull (chosen);
  g_assert_cmpstr (chosen->executable, ==, "/usr/bin/fake-desktop-java");

  /* Test remember_java */
  remember_java (launcher, chosen);
  g_assert_cmpstr (launcher->preparation.java_executable, ==, "/usr/bin/fake-desktop-java");
  g_assert_cmpint (launcher->preparation.java_major_version, ==, 17);
  g_assert_cmpstr (launcher->preparation.java_description, ==, "17.0.10 · amd64 · Temurin");
}

static void
test_resolve_progress_tracking (void)
{
  g_autoptr (NuvashaLauncherInstance) instance = create_test_instance ("progress-inst");
  g_autoptr (NuvashaLauncher) launcher = nuvashalauncher_launcher_new (instance, NULL, NULL);
  NuvashaLauncherResolveProgress prog = { 0 };

  launcher->state = NUVASHALAUNCHER_LAUNCH_PREPARING;
  prog.stage = "assets";
  prog.done = 50;
  prog.total = 100;

  on_resolve_progress (&prog, launcher);
  g_assert_cmpint (nuvashalauncher_launcher_get_state (launcher), ==, NUVASHALAUNCHER_LAUNCH_DOWNLOADING);
  g_assert_cmpuint (launcher->process.last_percent, ==, 50);

  const char *stage = NULL;
  g_assert_cmpfloat (nuvashalauncher_launcher_get_download_progress (launcher, &stage), ==, 0.5);
  g_assert_cmpstr (stage, ==, "assets");

  /* Identical percentage should be debounced and ignored */
  prog.done = 50;
  on_resolve_progress (&prog, launcher);
  g_assert_cmpuint (launcher->process.last_percent, ==, 50);

  /* Completion transitions out of downloading to preparing */
  prog.done = 100;
  prog.total = 100;
  on_resolve_progress (&prog, launcher);
  g_assert_cmpint (nuvashalauncher_launcher_get_state (launcher), ==, NUVASHALAUNCHER_LAUNCH_PREPARING);

  g_assert_cmpfloat (nuvashalauncher_launcher_get_download_progress (launcher, &stage), ==, -1.0);
  g_assert_null (stage);

  /* Stop requested stops processing */
  launcher->process.stop_requested = TRUE;
  prog.done = 10;
  prog.total = 100;
  on_resolve_progress (&prog, launcher);
  g_assert_cmpint (nuvashalauncher_launcher_get_state (launcher), ==, NUVASHALAUNCHER_LAUNCH_PREPARING);
}

static void
test_on_resolved_lifecycle (void)
{
  g_autoptr (NuvashaLauncherInstance) instance = create_test_instance ("resolved-inst");
  g_autoptr (NuvashaLauncher) launcher = nuvashalauncher_launcher_new (instance, NULL, NULL);

  /* Create a task scope tagged "nuvashalauncher-task-scope" */
  NuvashaLauncherTaskScope *scope = nuvashalauncher_task_scope_new_tagged (
    NULL, NULL, NULL, NULL, "nuvashalauncher-task-scope");
  nuvashalauncher_task_scope_return_error (
    scope, g_error_new_literal (G_IO_ERROR, G_IO_ERROR_FAILED, "failed resolve"));

  on_resolved (NULL, G_ASYNC_RESULT (nuvashalauncher_task_scope_task (scope)),
               launcher_gen_call_new (launcher));
  nuvashalauncher_task_scope_unref (scope);

  g_assert_cmpint (nuvashalauncher_launcher_get_state (launcher), ==, NUVASHALAUNCHER_LAUNCH_FAILED);
}

static void
test_on_resolved_success_triggers_java_search (void)
{
  g_autoptr (NuvashaLauncherInstance) instance = create_test_instance ("resolved-succ-inst");
  g_autoptr (NuvashaLauncher) launcher = nuvashalauncher_launcher_new (instance, NULL, NULL);

  NuvashaLauncherResolvedVersion *res = g_new0 (NuvashaLauncherResolvedVersion, 1);
  res->version_id = g_strdup ("1.20.1");
  res->java_major_version = 17;

  NuvashaLauncherTaskScope *scope = nuvashalauncher_task_scope_new_tagged (
    NULL, NULL, NULL, NULL, "nuvashalauncher-task-scope");
  nuvashalauncher_task_scope_return_pointer (scope, res, (GDestroyNotify) nuvashalauncher_resolved_version_free);

  on_resolved (NULL, G_ASYNC_RESULT (nuvashalauncher_task_scope_task (scope)),
               launcher_gen_call_new (launcher));
  nuvashalauncher_task_scope_unref (scope);

  /* Should set state to launching and detail to choosing Java */
  g_assert_cmpint (nuvashalauncher_launcher_get_state (launcher), ==, NUVASHALAUNCHER_LAUNCH_LAUNCHING);
}

static void
test_on_resolved_with_preset_java_runs_game (void)
{
  g_autoptr (NuvashaLauncherInstance) instance = create_test_instance ("resolved-preset-inst");
  g_autoptr (NuvashaLauncher) launcher = nuvashalauncher_launcher_new (instance, NULL, NULL);

  g_autofree char *mods = g_build_filename (launcher->game_directory, "mods", NULL);
  g_autofree char *enabled = g_build_filename (mods, "example.jar", NULL);
  g_autofree char *disabled = g_build_filename (mods, "other.jar.disabled", NULL);
  g_assert_cmpint (g_mkdir (mods, 0700), ==, 0);
  g_assert_true (g_file_set_contents (enabled, "", 0, NULL));
  g_assert_true (g_file_set_contents (disabled, "", 0, NULL));

  g_object_set (instance, "jvm-args",
                "-Djna.tmpdir=/path/to/natives/jna -Dother=/path/to/natives-extra", NULL);

  /* Set up a preset java executable so on_resolved proceeds straight to run_the_game */
  launcher->preparation.java_executable = g_strdup ("/usr/bin/fake-java-exec");
  launcher->preparation.java_major_version = 17;

  NuvashaLauncherResolvedVersion *res = g_new0 (NuvashaLauncherResolvedVersion, 1);
  res->version_id = g_strdup ("1.20.1");
  res->main_class = g_strdup ("net.minecraft.client.main.Main");
  res->classpath = g_strdup ("/path/to/client.jar");
  res->natives_directory = g_strdup ("/path/to/natives");
  res->java_major_version = 17;

  NuvashaLauncherTaskScope *scope = nuvashalauncher_task_scope_new_tagged (
    NULL, NULL, NULL, NULL, "nuvashalauncher-task-scope");
  nuvashalauncher_task_scope_return_pointer (scope, res, (GDestroyNotify) nuvashalauncher_resolved_version_free);

  on_resolved (NULL, G_ASYNC_RESULT (nuvashalauncher_task_scope_task (scope)),
               launcher_gen_call_new (launcher));
  nuvashalauncher_task_scope_unref (scope);

  /* The background scan finishes before the fake executable fails to spawn. */
  gint64 deadline = g_get_monotonic_time () + 5 * G_USEC_PER_SEC;
  while (launcher->state != NUVASHALAUNCHER_LAUNCH_FAILED && g_get_monotonic_time () < deadline)
    {
      g_main_context_iteration (NULL, FALSE);
      g_usleep (1000);
    }
  g_autofree char *log = nuvashalauncher_launcher_get_log_text (launcher);
  g_assert_nonnull (strstr (log, "Mods (2):"));
  g_assert_nonnull (strstr (log, "[✔] example.jar"));
  g_assert_nonnull (strstr (log, "[✘] other.jar (disabled)"));
  g_assert_nonnull (strstr (log, "Natives path: /path/to/natives"));
  g_assert_nonnull (strstr (log, "-Djava.library.path=<natives>"));
  g_assert_nonnull (strstr (log, "-Djna.tmpdir=<natives>/jna"));
  g_assert_nonnull (strstr (log, "-Dother=/path/to/natives-extra"));
  g_assert_cmpint (nuvashalauncher_launcher_get_state (launcher), ==, NUVASHALAUNCHER_LAUNCH_FAILED);
}

static void
test_server_address (void)
{
  static const struct {
    const char *address;
    const char *host;
    guint16 port;
    gboolean explicit_port;
  } cases[] = {
    { " example.org ", "example.org", 25565, FALSE },
    { "example.org:25565", "example.org", 25565, TRUE },
    { "127.0.0.1:1", "127.0.0.1", 1, TRUE },
    { "2001:db8::1", "2001:db8::1", 25565, FALSE },
    { "[::1]", "::1", 25565, FALSE },
    { "[::1]:65535", "::1", 65535, TRUE }
  };
  static const char *invalid[] = {
    NULL, " ", ":123", "[]", "[::1", "[::1]x", "host:", "[::1]:",
    "host:0", "[::1]:0", "host:65536", "[::1]:65536", "host:12x", "[::1]:abc"
  };

  for (guint i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      g_autofree char *host = NULL;
      guint16 port;
      gboolean explicit_port;
      g_assert_true (nuvashalauncher_server_parse_address (
        cases[i].address, &host, &port, &explicit_port));
      g_assert_cmpstr (host, ==, cases[i].host);
      g_assert_cmpuint (port, ==, cases[i].port);
      g_assert_cmpint (explicit_port, ==, cases[i].explicit_port);
    }

  for (guint i = 0; i < G_N_ELEMENTS (invalid); i++)
    {
      g_autofree char *host = NULL;
      guint16 port = 0;
      gboolean explicit_port = TRUE;
      g_assert_false (nuvashalauncher_server_parse_address (
        invalid[i], &host, &port, &explicit_port));
      g_assert_null (host);
      g_assert_cmpuint (port, ==, SLP_DEFAULT_PORT);
      g_assert_false (explicit_port);
    }
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  root = g_dir_make_tmp ("nuvashalauncher-prepare-test-XXXXXX", NULL);

  g_test_add_func ("/launcher/prepare/server-address", test_server_address);
  g_test_add_func ("/launcher/prepare/choose-java", test_choose_java_compatible_and_headless);
  g_test_add_func ("/launcher/prepare/progress", test_resolve_progress_tracking);
  g_test_add_func ("/launcher/prepare/resolved-lifecycle", test_on_resolved_lifecycle);
  g_test_add_func ("/launcher/prepare/resolved-success", test_on_resolved_success_triggers_java_search);
  g_test_add_func ("/launcher/prepare/resolved-preset-java", test_on_resolved_with_preset_java_runs_game);

  int ret = g_test_run ();

  g_rmdir (root);
  g_free (root);
  return ret;
}
