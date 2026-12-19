/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Tests for the launch itself: the states a child process goes through, the
 * lines it prints, the way it is stopped, the environment it inherits
 * and the log that keeps them.
 *
 * Nothing here touches the network and nothing needs a display. The
 * process is usually a shell script. The JVM smoke test runs Java itself.
 * Both go through nuvashalauncher_launcher_spawn(), the last step of a game launch. */

#include "launcher/launcher-private.h"
#include "java/java.h"

#include <glib.h>
#include <glib/gstdio.h>
#include <stdlib.h>
#include <string.h>
#include <utime.h>

/* ---------------------------------------------------------- *
 * The same async wait the other tests use
 * ---------------------------------------------------------- */

typedef struct
{
  GMainLoop *loop;
  guint watchdog;
  gboolean timed_out;

  NuvashaLauncher *launcher;
  NuvashaLauncherLaunchState wanted;
  NuvashaLauncherLaunchState state;
  const char *line;
  char *detail;
  guint changes;
} Watch;

static gboolean
watchdog_fired (gpointer user_data)
{
  Watch *watch = user_data;

  watch->timed_out = TRUE;
  g_main_loop_quit (watch->loop);

  return G_SOURCE_REMOVE;
}

static void
on_state (NuvashaLauncher *launcher G_GNUC_UNUSED, NuvashaLauncherLaunchState state,
          const char *detail, gpointer user_data)
{
  Watch *watch = user_data;

  watch->state = state;
  watch->changes++;
  g_free (watch->detail);
  watch->detail = g_strdup (detail);

  /* The run ends when the state it waits for arrives, and also when the
     launch is over in any other way: a test that is waiting for
     something else must not hang on a launch that failed. */
  if (state == watch->wanted || !nuvashalauncher_launch_state_is_busy (state))
    g_main_loop_quit (watch->loop);
}

/* Runs the main loop until @wanted comes, or until the launch is over.
   @wanted NUVASHALAUNCHER_LAUNCH_STOPPED stands for "the launch is over". */
static void
watch_until (Watch *watch, NuvashaLauncher *launcher, NuvashaLauncherLaunchState wanted)
{
  watch->launcher = launcher;
  watch->wanted = wanted;
  watch->state = nuvashalauncher_launcher_get_state (launcher);

  /* Everything a launch does before the process is spawned happens
     synchronously, so the state a test waits for is sometimes already
     there before the loop is entered. */
  if (watch->state == wanted || !nuvashalauncher_launch_state_is_busy (watch->state))
    return;

  watch->loop = g_main_loop_new (NULL, FALSE);
  watch->watchdog = g_timeout_add_seconds (60, watchdog_fired, watch);

  g_signal_connect (launcher, "state", G_CALLBACK (on_state), watch);

  g_main_loop_run (watch->loop);

  /* A final launch state can be emitted from an async completion whose
   * cleanup schedules one last idle unref. Drain that completion before the
   * test releases the launcher and its main loop, otherwise sanitizer runs
   * can finish with the cleanup scope still pending. */
  while (g_main_context_pending (NULL))
    g_main_context_iteration (NULL, FALSE);

  if (!watch->timed_out)
    g_source_remove (watch->watchdog);

  g_assert_false (watch->timed_out);

  g_signal_handlers_disconnect_by_data (launcher, watch);
  g_main_loop_unref (watch->loop);
  watch->loop = NULL;
}

static void
watch_clear (Watch *watch)
{
  g_clear_pointer (&watch->detail, g_free);
}

static void
on_output (NuvashaLauncher *launcher G_GNUC_UNUSED, const char *line,
           gboolean stderr G_GNUC_UNUSED, gpointer user_data)
{
  Watch *watch = user_data;

  if (watch->line != NULL && strstr (line, watch->line) != NULL)
    g_main_loop_quit (watch->loop);
}

/* Runs the main loop until a line of the game holds @text. A stop is only
   worth testing once the game has said something: a signal that arrives
   before the script even started would prove nothing about it. */
static void
watch_for_line (Watch *watch, NuvashaLauncher *launcher, const char *text)
{
  watch->launcher = launcher;
  watch->line = text;
  watch->loop = g_main_loop_new (NULL, FALSE);
  watch->watchdog = g_timeout_add_seconds (60, watchdog_fired, watch);

  g_signal_connect (launcher, "output", G_CALLBACK (on_output), watch);
  g_main_loop_run (watch->loop);

  if (!watch->timed_out)
    g_source_remove (watch->watchdog);

  g_assert_false (watch->timed_out);

  g_signal_handlers_disconnect_by_data (launcher, watch);
  g_main_loop_unref (watch->loop);
  watch->loop = NULL;
}

static void
assert_log_has (NuvashaLauncher *launcher, const char *text)
{
  g_autofree char *log = nuvashalauncher_launcher_get_log_text (launcher);

  if (g_strstr_len (log, -1, text) == NULL)
    g_error ("the log does not hold \"%s\":\n%s", text, log);
}

/* ---------------------------------------------------------- *
 * A temporary instance and the fake javas
 * ---------------------------------------------------------- */

static char *root;

/* The temporary directory and everything a test wrote in it. */
static void
remove_test_dir (const char *path)
{
  g_autoptr (GPtrArray) children = g_ptr_array_new_with_free_func (g_free);
  GDir *dir = g_dir_open (path, 0, NULL);
  const char *name = NULL;

  if (dir == NULL)
    return;

  while ((name = g_dir_read_name (dir)) != NULL)
    g_ptr_array_add (children, g_build_filename (path, name, NULL));

  g_dir_close (dir);

  for (guint i = 0; i < children->len; i++)
    {
      const char *child = g_ptr_array_index (children, i);

      if (g_file_test (child, G_FILE_TEST_IS_DIR) &&
          !g_file_test (child, G_FILE_TEST_IS_SYMLINK))
        remove_test_dir (child);
      else
        g_remove (child);
    }

  g_rmdir (path);
}

static NuvashaLauncherInstance *
new_instance (const char *name)
{
  g_autofree char *directory = g_build_filename (root, name, NULL);
  g_autoptr (GError) error = NULL;
  NuvashaLauncherInstance *instance = NULL;

  if (g_mkdir_with_parents (directory, 0755) != 0)
    g_error ("the instance directory \"%s\" cannot be made", directory);

  instance = nuvashalauncher_instance_new (NULL, name, directory, "1.20.1",
                               NUVASHALAUNCHER_LOADER_VANILLA, &error);

  if (instance == NULL)
    g_error ("the test instance cannot be made: %s", error->message);

  return instance;
}

static char *
write_script (const char *name, const char *body)
{
  g_autofree char *path = g_build_filename (root, name, NULL);
  g_autofree char *script = g_strdup_printf ("#!/bin/sh\n%s\n", body);

  if (!g_file_set_contents (path, script, -1, NULL) || g_chmod (path, 0755) != 0)
    g_error ("the fake java at \"%s\" cannot be written", path);

  return g_steal_pointer (&path);
}

/* The command line of a launch that stops at the process: the program
   and nothing else. Takes the path of the program over. */
static GPtrArray *
argv_of (char *program)
{
  GPtrArray *argv = g_ptr_array_new_with_free_func (g_free);

  g_ptr_array_add (argv, program);

  return argv;
}

static void
make_an_hour_old (const char *path)
{
  struct utimbuf times;
  g_autoptr (GDateTime) now = g_date_time_new_now_utc ();
  time_t when = (time_t) (g_date_time_to_unix (now) - 3600);

  times.actime = when;
  times.modtime = when;

  if (g_utime (path, &times) != 0)
    g_error ("the time of \"%s\" cannot be set", path);
}

/* ---------------------------------------------------------- *
 * A game that prints and ends by itself
 * ---------------------------------------------------------- */

static void
test_output_and_clean_exit (void)
{
  g_autoptr (NuvashaLauncherInstance) instance = new_instance ("clean");
  g_autoptr (NuvashaLauncher) launcher = nuvashalauncher_launcher_new (instance, NULL, NULL);
  g_autoptr (GPtrArray) argv = NULL;
  g_autoptr (GError) error = NULL;
  Watch watch = { 0 };

  launcher->log_player = g_strdup ("Alex123");
  log_line (launcher, TAG_STATE, "Home: %s/example", g_get_home_dir ());
  log_line (launcher, TAG_STATE, "Data: %s/java", g_get_user_data_dir ());
  argv = argv_of (write_script (
    "clean.sh",
    "echo '  <log4j:Event level=\"WARN\">'\n"
    "echo '  <log4j:Message><![CDATA[old mod]]></log4j:Message>'\n"
    "echo '</log4j:Event>'\n"
    "echo '<log4j:Event thread=\"Render thread\" timestamp=\"1700000000123\" level=\"INFO\">'\n"
    "echo '<log4j:Message><![CDATA[[CHAT] §b§lAlex123§r joined Alex123Mod]]></log4j:Message>'\n"
    "echo '</log4j:Event>'\n"
    "echo \"first line\"\n"
    "echo \"second line\" >&2\n"
    "exit 0"));

  g_assert_true (nuvashalauncher_launcher_spawn (launcher, argv, &error));
  g_assert_no_error (error);
  g_assert_cmpint (nuvashalauncher_launcher_get_state (launcher), ==, NUVASHALAUNCHER_LAUNCH_RUNNING);

  watch_until (&watch, launcher, NUVASHALAUNCHER_LAUNCH_STOPPED);

  g_assert_cmpint (watch.state, ==, NUVASHALAUNCHER_LAUNCH_STOPPED);
  g_assert_cmpint (nuvashalauncher_launcher_get_state (launcher), ==, NUVASHALAUNCHER_LAUNCH_STOPPED);

  /* What the game printed is in the log, tagged and timestamped. */
  assert_log_has (launcher, "[unnamed/WARN] old mod");
  g_autofree char *raw = nuvashalauncher_launcher_get_log_text (launcher);
  const char *pid = strstr (raw, "Minecraft process ID: ");
  g_assert_nonnull (pid);
  const char *separator = strchr (pid, '\n');
  g_assert_nonnull (separator);
  g_assert_true (g_str_has_prefix (separator + 10, "[state] \n"));
  g_autoptr (GDateTime) event = g_date_time_new_from_unix_local (1700000000);
  g_autofree char *expected = g_date_time_format (
    event, "[%H:%M:%S] [Render thread/INFO] [CHAT] <player> joined Alex123Mod");
  assert_log_has (launcher, expected);
  assert_log_has (launcher, "Home: ~/example");
  assert_log_has (launcher, "Data: <data>/java");
  assert_log_has (launcher, "[stdout] first line");
  assert_log_has (launcher, "[stderr] second line");
  assert_log_has (launcher, "/clean.sh");

  /* Every line starts with the time it happened at. */
  {
    g_autofree char *log = nuvashalauncher_launcher_get_log_text (launcher);
    g_autoptr (GRegex) stamp =
      g_regex_new ("^[0-9]{2}:[0-9]{2}:[0-9]{2} \\[", 0, 0, NULL);

    g_assert_nonnull (stamp);
    g_assert_true (g_regex_match (stamp, log, 0, NULL));
  }

  watch_clear (&watch);
}

static void
on_real_java_probed (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                     gpointer user_data)
{
  GAsyncResult **completion = user_data;
  *completion = g_object_ref (result);
}

static void
test_real_java_launch (void)
{
  g_autofree char *java = g_find_program_in_path ("java");
  gboolean required = g_strcmp0 (g_getenv ("NUVASHALAUNCHER_REQUIRE_INTEGRATION_TOOLS"), "1") == 0;
  if (java == NULL)
    {
      if (required)
        g_error ("The Java integration test requires java on PATH");
      g_print ("# SKIP real Java launch: java is unavailable\n");
      return;
    }

  g_autoptr (GAsyncResult) result = NULL;
  g_autoptr (NuvashaLauncherTaskScope) probe =
    nuvashalauncher_java_probe_async (java, on_real_java_probed, &result);
  while (result == NULL)
    g_main_context_iteration (NULL, TRUE);

  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherJava) runtime = nuvashalauncher_java_probe_finish (result, &error);
  g_assert_no_error (error);
  g_assert_nonnull (runtime);
  if (runtime->major_version < 11)
    {
      if (required)
        g_error ("The Java integration test requires Java 11 or newer");
      g_print ("# SKIP real Java launch: Java 11 or newer is unavailable\n");
      return;
    }

  g_autoptr (NuvashaLauncherInstance) instance = new_instance ("real-java");
  g_autoptr (NuvashaLauncher) launcher = nuvashalauncher_launcher_new (instance, NULL, NULL);
  g_autofree char *source_path = g_build_filename (root, "LaunchSmoke.java", NULL);
  g_autofree char *expected = g_strdup_printf ("[stdout] Java feature %d",
                                              runtime->major_version);
  g_autoptr (GPtrArray) argv = argv_of (g_strdup (java));
  Watch watch = { 0 };

  g_assert_true (g_file_set_contents (source_path,
    "class LaunchSmoke { public static void main(String[] args) {\n"
    "System.out.println(\"Java feature \" + Runtime.version().feature());\n"
    "System.err.println(\"JVM smoke test\");\n"
    "} }\n", -1, &error));
  g_assert_no_error (error);
  g_ptr_array_add (argv, g_steal_pointer (&source_path));
  g_assert_true (nuvashalauncher_launcher_spawn (launcher, argv, &error));
  g_assert_no_error (error);
  watch_until (&watch, launcher, NUVASHALAUNCHER_LAUNCH_STOPPED);
  g_assert_cmpint (watch.state, ==, NUVASHALAUNCHER_LAUNCH_STOPPED);
  assert_log_has (launcher, expected);
  assert_log_has (launcher, "[stderr] JVM smoke test");
  watch_clear (&watch);
  g_print ("ok - detected and launched a real Java runtime\n");
}

static void
test_exit_code_makes_a_crash (void)
{
  g_autoptr (NuvashaLauncherInstance) instance = new_instance ("crash");
  g_autoptr (NuvashaLauncher) launcher = nuvashalauncher_launcher_new (instance, NULL, NULL);
  g_autoptr (GPtrArray) argv = NULL;
  g_autoptr (GError) error = NULL;
  Watch watch = { 0 };

  argv = argv_of (write_script ("crash.sh",
                                "echo \"about to die\"\n"
                                "exit 3"));

  g_assert_true (nuvashalauncher_launcher_spawn (launcher, argv, &error));
  watch_until (&watch, launcher, NUVASHALAUNCHER_LAUNCH_CRASHED);

  g_assert_cmpint (watch.state, ==, NUVASHALAUNCHER_LAUNCH_CRASHED);
  g_assert_cmpstr (watch.detail, ==, "the game exited with code 3");
  assert_log_has (launcher, "[FATAL] Minecraft crashed");

  watch_clear (&watch);
}

static void
test_crash_report_makes_a_crash (void)
{
  g_autofree char *directory = g_build_filename (root, "reported", NULL);
  g_autofree char *reports = g_build_filename (directory, "crash-reports",
                                               NULL);
  g_autofree char *report = g_build_filename (reports,
                                              "crash-2026-10-05_21.00.00-"
                                              "client.txt", NULL);
  g_autoptr (NuvashaLauncherInstance) instance = NULL;
  g_autoptr (NuvashaLauncher) launcher = NULL;
  g_autoptr (GPtrArray) argv = NULL;
  g_autoptr (GError) error = NULL;
  Watch watch = { 0 };

  g_assert_cmpint (g_mkdir_with_parents (reports, 0755), ==, 0);

  instance = new_instance ("reported");
  launcher = nuvashalauncher_launcher_new (instance, NULL, NULL);

  /* A game that ends with zero still crashed when it wrote a report
     while it was running, which is what the report is for.
     The fake game writes it as it dies, not the test before the launch:
     the launcher compares the modification time against the second the
     process started in, so a report written here would count only when
     this happened to be the same second. */
  {
    g_autofree char *body =
      g_strdup_printf ("printf 'a crash\\n' > '%s'\nexit 0", report);

    argv = argv_of (write_script ("reported.sh", body));
  }

  g_assert_true (nuvashalauncher_launcher_spawn (launcher, argv, &error));
  watch_until (&watch, launcher, NUVASHALAUNCHER_LAUNCH_CRASHED);

  g_assert_cmpint (watch.state, ==, NUVASHALAUNCHER_LAUNCH_CRASHED);
  g_assert_cmpstr (watch.detail, ==, "A new crash report was created. Open the logs for details.");

  watch_clear (&watch);
}

static void
test_old_crash_report_does_not_count (void)
{
  g_autofree char *directory = g_build_filename (root, "oldreport", NULL);
  g_autofree char *reports = g_build_filename (directory, "crash-reports",
                                               NULL);
  g_autofree char *report = g_build_filename (reports, "crash-old.txt", NULL);
  g_autoptr (NuvashaLauncherInstance) instance = NULL;
  g_autoptr (NuvashaLauncher) launcher = NULL;
  g_autoptr (GPtrArray) argv = NULL;
  g_autoptr (GError) error = NULL;
  Watch watch = { 0 };

  g_assert_cmpint (g_mkdir_with_parents (reports, 0755), ==, 0);
  g_assert_true (g_file_set_contents (report, "an old crash\n", -1, NULL));

  make_an_hour_old (report);

  instance = new_instance ("oldreport");
  launcher = nuvashalauncher_launcher_new (instance, NULL, NULL);

  argv = argv_of (write_script ("oldreport.sh", "exit 0"));

  g_assert_true (nuvashalauncher_launcher_spawn (launcher, argv, &error));
  watch_until (&watch, launcher, NUVASHALAUNCHER_LAUNCH_STOPPED);

  g_assert_cmpint (watch.state, ==, NUVASHALAUNCHER_LAUNCH_STOPPED);

  watch_clear (&watch);
}

/* ---------------------------------------------------------- *
 * The environment and the working directory
 * ---------------------------------------------------------- */

static void
test_child_environment (void)
{
  const char *display = g_getenv ("DISPLAY");
  g_autoptr (NuvashaLauncherInstance) instance = new_instance ("environment");
  g_autoptr (NuvashaLauncher) launcher = nuvashalauncher_launcher_new (instance, NULL, NULL);
  g_autoptr (GPtrArray) argv = NULL;
  g_autoptr (GError) error = NULL;
  g_autofree char *expected_display =
    g_strdup_printf ("DISPLAY=%s", display != NULL ? display : "unset");
  Watch watch = { 0 };

  /* The launcher process has a backend selection in its environment. The
     game is not Nuvasha Launcher and must not inherit it. */
  g_setenv ("GDK_BACKEND", "test-backend", TRUE);

  argv = argv_of (write_script (
    "environment.sh",
    "echo \"GDK_BACKEND=${GDK_BACKEND-unset}\"\n"
    "echo \"DISPLAY=${DISPLAY-unset}\"\n"
    "test \"$(pwd)\" = \"$1\" && echo cwd-ok"));
  g_ptr_array_add (argv, g_strdup (nuvashalauncher_launcher_get_game_directory (launcher)));

  g_assert_true (nuvashalauncher_launcher_spawn (launcher, argv, &error));
  watch_until (&watch, launcher, NUVASHALAUNCHER_LAUNCH_STOPPED);

  assert_log_has (launcher, "[stdout] GDK_BACKEND=unset");

  assert_log_has (launcher, expected_display);

  /* Check the actual working directory without relying on unmasked paths. */
  assert_log_has (launcher, "[stdout] cwd-ok");

  g_unsetenv ("GDK_BACKEND");

  watch_clear (&watch);
}

static void
test_child_inherits_the_rest_of_the_environment (void)
{
  g_autoptr (NuvashaLauncherInstance) instance = new_instance ("inherited");
  g_autoptr (NuvashaLauncher) launcher = nuvashalauncher_launcher_new (instance, NULL, NULL);
  g_autoptr (GPtrArray) argv = NULL;
  g_autoptr (GError) error = NULL;
  Watch watch = { 0 };

  g_setenv ("NUVASHALAUNCHER_TEST_ENVIRONMENT_MARK", "inherited-value", TRUE);

  argv = argv_of (write_script (
    "inherited.sh", "echo \"$NUVASHALAUNCHER_TEST_ENVIRONMENT_MARK\""));

  g_assert_true (nuvashalauncher_launcher_spawn (launcher, argv, &error));
  watch_until (&watch, launcher, NUVASHALAUNCHER_LAUNCH_STOPPED);

  assert_log_has (launcher, "[stdout] inherited-value");

  g_unsetenv ("NUVASHALAUNCHER_TEST_ENVIRONMENT_MARK");

  watch_clear (&watch);
}

/* ---------------------------------------------------------- *
 * One launch per instance
 * ---------------------------------------------------------- */

static void
test_duplicate_launch_prevention (void)
{
  g_autoptr (NuvashaLauncherInstance) instance = new_instance ("single");
  g_autoptr (NuvashaLauncher) launcher = nuvashalauncher_launcher_new (instance, NULL, NULL);
  g_autoptr (GPtrArray) argv = NULL;
  g_autoptr (GError) error = NULL;
  Watch watch = { 0 };

  argv = argv_of (write_script (
    "single.sh",
    "trap 'echo \"stopping\"; exit 0' TERM\n"
    "echo \"running\"\n"
    "while true; do sleep 0.05; done"));

  g_assert_true (nuvashalauncher_launcher_spawn (launcher, argv, &error));
  g_assert_no_error (error);
  g_assert_cmpint (nuvashalauncher_launcher_get_state (launcher), ==, NUVASHALAUNCHER_LAUNCH_RUNNING);

  /* While the process of this instance is up, a second one is refused:
     that is what keeps a game from being started twice. */
  g_assert_false (nuvashalauncher_launcher_spawn (launcher, argv, &error));
  g_assert_error (error, NUVASHALAUNCHER_LAUNCH_ERROR, NUVASHALAUNCHER_LAUNCH_ERROR_ALREADY_RUNNING);
  g_assert_cmpint (nuvashalauncher_launcher_get_state (launcher), ==, NUVASHALAUNCHER_LAUNCH_RUNNING);

  /* A start of a busy instance does nothing at all: it does not go out
     to the network and it does not change the state. */
  {
    guint before = nuvashalauncher_launcher_get_line_count (launcher);

    nuvashalauncher_launcher_start (launcher);
    g_assert_cmpuint (nuvashalauncher_launcher_get_line_count (launcher), ==, before + 1);
    assert_log_has (launcher, "already Running.");
    g_assert_cmpint (nuvashalauncher_launcher_get_state (launcher), ==, NUVASHALAUNCHER_LAUNCH_RUNNING);
  }

  /* The game is stopped so the test leaves nothing behind. */
  nuvashalauncher_launcher_stop (launcher);
  watch_until (&watch, launcher, NUVASHALAUNCHER_LAUNCH_STOPPED);

  g_assert_cmpint (watch.state, ==, NUVASHALAUNCHER_LAUNCH_STOPPED);

  /* Now that the launch is over the instance is not busy any more, so a
     second launch is allowed and a stop has nothing left to stop. */
  g_assert_false (nuvashalauncher_launch_state_is_busy (nuvashalauncher_launcher_get_state (launcher)));

  {
    guint before = nuvashalauncher_launcher_get_line_count (launcher);

    nuvashalauncher_launcher_stop (launcher);
    g_assert_cmpuint (nuvashalauncher_launcher_get_line_count (launcher), ==, before);
    g_assert_cmpint (nuvashalauncher_launcher_get_state (launcher), ==, NUVASHALAUNCHER_LAUNCH_STOPPED);
  }

  /* Only a running process is refused: a launch that is preparing is
     exactly how the pipeline ends, and a launch that is over is a launch
     that may start again. */
  g_clear_error (&error);
  g_assert_true (nuvashalauncher_launcher_spawn (launcher, argv, &error));
  g_assert_no_error (error);
  nuvashalauncher_launcher_stop (launcher);
  watch_until (&watch, launcher, NUVASHALAUNCHER_LAUNCH_STOPPED);
  g_assert_cmpint (watch.state, ==, NUVASHALAUNCHER_LAUNCH_STOPPED);

  watch_clear (&watch);
}

/* ---------------------------------------------------------- *
 * Stopping
 * ---------------------------------------------------------- */

static void
test_stop_ends_the_game (void)
{
  g_autoptr (NuvashaLauncherInstance) instance = new_instance ("stop");
  g_autoptr (NuvashaLauncher) launcher = nuvashalauncher_launcher_new (instance, NULL, NULL);
  g_autoptr (GPtrArray) argv = NULL;
  g_autoptr (GError) error = NULL;
  Watch running = { 0 };
  Watch stopped = { 0 };

  argv = argv_of (write_script (
    "stop.sh",
    "trap 'echo \"the game was asked to stop\"; exit 0' TERM\n"
    "echo \"the game is running\"\n"
    "while true; do sleep 0.05; done"));

  g_assert_true (nuvashalauncher_launcher_spawn (launcher, argv, &error));

  /* Wait for the game to say it is up before asking it to stop. */
  watch_for_line (&running, launcher, "the game is running");
  g_assert_cmpint (nuvashalauncher_launcher_get_state (launcher), ==, NUVASHALAUNCHER_LAUNCH_RUNNING);
  watch_clear (&running);

  nuvashalauncher_launcher_stop (launcher);
  g_assert_cmpint (nuvashalauncher_launcher_get_state (launcher), ==, NUVASHALAUNCHER_LAUNCH_STOPPING);

  watch_until (&stopped, launcher, NUVASHALAUNCHER_LAUNCH_STOPPED);

  /* SIGTERM first: the game ends by itself and says so. */
  g_assert_cmpint (stopped.state, ==, NUVASHALAUNCHER_LAUNCH_STOPPED);
  assert_log_has (launcher, "Stopping Minecraft...");
  assert_log_has (launcher, "the game was asked to stop");
  assert_log_has (launcher, "Minecraft stopped.");

  watch_clear (&stopped);
}

static void
test_stop_forces_a_game_that_ignores_sigterm (void)
{
  g_autoptr (NuvashaLauncherInstance) instance = new_instance ("forced");
  g_autoptr (NuvashaLauncher) launcher = nuvashalauncher_launcher_new (instance, NULL, NULL);
  g_autoptr (GPtrArray) argv = NULL;
  g_autoptr (GError) error = NULL;
  Watch running = { 0 };
  Watch stopped = { 0 };

  /* A game that ignores SIGTERM still has to end: after the timeout it
     is stopped for good, and that is said in the log. */
  argv = argv_of (write_script (
    "forced.sh",
    "trap '' TERM\n"
    "echo \"the game ignores SIGTERM\"\n"
    "while true; do sleep 0.2; done"));

  g_assert_true (nuvashalauncher_launcher_spawn (launcher, argv, &error));

  watch_for_line (&running, launcher, "the game ignores SIGTERM");
  watch_clear (&running);

  nuvashalauncher_launcher_stop (launcher);
  watch_until (&stopped, launcher, NUVASHALAUNCHER_LAUNCH_STOPPED);

  /* A game that was asked to stop and did not crashed: it stopped. */
  g_assert_cmpint (stopped.state, ==, NUVASHALAUNCHER_LAUNCH_STOPPED);
  assert_log_has (launcher, "did not stop within");
  assert_log_has (launcher, "Minecraft stopped.");

  watch_clear (&stopped);
}

/* ---------------------------------------------------------- *
 * The log
 * ---------------------------------------------------------- */

static void
test_line_limit_and_clear (void)
{
  g_autoptr (NuvashaLauncherInstance) instance = new_instance ("limit");
  g_autoptr (NuvashaLauncher) launcher = nuvashalauncher_launcher_new (instance, NULL, NULL);
  g_autoptr (GPtrArray) argv = NULL;
  g_autoptr (GError) error = NULL;
  Watch watch = { 0 };

  /* The default keeps the newest 5000 lines and drops the oldest. */
  g_assert_cmpuint (nuvashalauncher_launcher_get_line_limit (launcher), ==, 5000);

  argv = argv_of (write_script (
    "limit.sh",
    "i=1\n"
    "while [ $i -le 5010 ]; do echo \"line $i\"; i=$((i + 1)); done\n"
    "exit 0"));

  g_assert_true (nuvashalauncher_launcher_spawn (launcher, argv, &error));
  watch_until (&watch, launcher, NUVASHALAUNCHER_LAUNCH_STOPPED);

  g_assert_cmpuint (nuvashalauncher_launcher_get_line_count (launcher), ==, 5000);

  /* The oldest lines of the game are gone, the newest are there. */
  assert_log_has (launcher, "[stdout] line 5010");
  assert_log_has (launcher, "[stdout] line 11");

  {
    g_autofree char *log = nuvashalauncher_launcher_get_log_text (launcher);

    g_assert_null (strstr (log, "[stdout] line 10\n"));
  }

  /* Clearing drops everything the launch said so far. */
  nuvashalauncher_launcher_clear_log (launcher);
  g_assert_cmpuint (nuvashalauncher_launcher_get_line_count (launcher), ==, 0);

  {
    g_autofree char *log = nuvashalauncher_launcher_get_log_text (launcher);

    g_assert_cmpstr (log, ==, "");
  }

  watch_clear (&watch);
}

static void
test_authenticated_game_arguments (void)
{
  g_autoptr (NuvashaLauncherInstance) instance = new_instance ("game-arguments");
  g_autoptr (NuvashaLauncher) launcher = nuvashalauncher_launcher_new (instance, NULL, NULL);
  g_autoptr (GError) error = NULL;
  Watch watch = { 0 };
  g_autoptr (GPtrArray) argv = argv_of (write_script (
    "game-arguments.sh",
    "set -eu\n"
    "test \"$#\" -eq 2\n"
    "test \"$1\" = -Xmx1G\n"
    "case \"$2\" in @/proc/self/fd/*) ;; *) exit 1 ;; esac\n"
    "argfile=${2#@}\n"
    "grep -Fxq '\"example.Main\"' \"$argfile\"\n"
    "grep -Fxq '\"test-token\"' \"$argfile\"\n"
    "printf '%s\\n' 'arguments received'"));

  launcher->preparation.java_major_version = 9;
  launcher->log_access_token = g_strdup ("test-token");
  g_ptr_array_add (argv, g_strdup ("-Xmx1G"));
  g_ptr_array_add (argv, g_strdup ("example.Main"));
  g_ptr_array_add (argv, g_strdup ("--accessToken"));
  g_ptr_array_add (argv, g_strdup ("test-token"));
  g_assert_true (nuvashalauncher_launcher_spawn_game (launcher, argv, 2, &error));
  g_assert_no_error (error);

  watch_until (&watch, launcher, NUVASHALAUNCHER_LAUNCH_STOPPED);
  assert_log_has (launcher, "[stdout] arguments received");
  assert_log_has (launcher, "[state] JVM arguments:");
  assert_log_has (launcher, "[state]   -Xmx1G");
  assert_log_has (launcher, "[state] Main class:");
  assert_log_has (launcher, "[state]   example.Main");
  assert_log_has (launcher, "[state] Minecraft arguments:");
  assert_log_has (launcher, "[state]   --accessToken");
  assert_log_has (launcher, "Process exited with code 0.");
  g_autofree char *log = nuvashalauncher_launcher_get_log_text (launcher);
  g_assert_null (strstr (log, "test-token"));
  watch_clear (&watch);
}

static void
test_spawn_failure_is_a_failure (void)
{
  g_autofree char *missing = g_build_filename (root, "not-a-java", NULL);
  g_autoptr (NuvashaLauncherInstance) instance = new_instance ("missing");
  g_autoptr (NuvashaLauncher) launcher = nuvashalauncher_launcher_new (instance, NULL, NULL);
  g_autoptr (GPtrArray) argv = argv_of (g_steal_pointer (&missing));
  g_autoptr (GError) error = NULL;

  g_assert_false (nuvashalauncher_launcher_spawn (launcher, argv, &error));
  g_assert_nonnull (error);

  /* Nothing was started: the launch failed and said why. */
  g_assert_cmpint (nuvashalauncher_launcher_get_state (launcher), ==, NUVASHALAUNCHER_LAUNCH_FAILED);
  g_assert_false (nuvashalauncher_launch_state_is_busy (nuvashalauncher_launcher_get_state (launcher)));
  assert_log_has (launcher, "not-a-java");
}

static void
test_format_log_line (void)
{
  gboolean is_error = FALSE;
  g_autofree char *out = NULL;

  static const struct {
    const char *raw;
    NuvashaLauncherLogLevel expected;
  } cases[] = {
    { "18:06:59 [state] ", NUVASHA_LOG_LAUNCHER },
    { "18:06:59 [stdout] [TRACE] event", NUVASHA_LOG_TRACE },
    { "18:06:59 [stdout] [12:00:00] [main/DEBUG]: ready", NUVASHA_LOG_DEBUG },
    { "18:06:59 [stderr] [main/INFO] skipping [ERROR] entry", NUVASHA_LOG_INFO },
    { "18:06:59 [stderr] OpenJDK VM warning: test", NUVASHA_LOG_WARNING },
    { "18:06:59 [stdout] [main/WARN] old mod", NUVASHA_LOG_WARNING },
    { "18:06:59 [stdout] [main/ERROR] failed", NUVASHA_LOG_ERROR },
    { "18:06:59 [stdout] [CRITICAL] failed", NUVASHA_LOG_ERROR },
    { "18:06:59 [stdout] <log4j:Message><![CDATA[[FATAL] crash]]></log4j:Message>", NUVASHA_LOG_FATAL },
    { "18:06:59 [state] [FATAL] Minecraft crashed", NUVASHA_LOG_FATAL },
    { "18:06:59 [stderr] plain text", NUVASHA_LOG_PLAIN },
  };
  for (guint i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      NuvashaLauncherLogLevel level;
      g_autofree char *message = nuvashalauncher_launcher_format_log_entry (cases[i].raw, &level);
      g_assert_nonnull (message);
      g_assert_cmpint (level, ==, cases[i].expected);
    }

  out = nuvashalauncher_launcher_format_log_line (
    "18:06:59 [stdout] [Render thread/INFO] [CHAT] Hello\\nWorld", &is_error);
  g_assert_cmpstr (out, ==, "[Render thread/INFO] [CHAT] Hello\n    World");
  g_clear_pointer (&out, g_free);
  out = nuvashalauncher_launcher_format_log_line (
    "18:06:59 [stdout] [INFO] C:\\natives\\netty", &is_error);
  g_assert_cmpstr (out, ==, "[INFO] C:\\natives\\netty");
  g_clear_pointer (&out, g_free);

  /* Pure Log4j wrapper lines are dropped. */
  g_assert_null (nuvashalauncher_launcher_format_log_line (
    "18:06:21 [stdout]   <log4j:Event logger=\"net.minecraft\" level=\"INFO\">", &is_error));
  g_assert_null (nuvashalauncher_launcher_format_log_line (
    "18:06:21 [stdout]   </log4j:Event>", &is_error));
  g_assert_null (nuvashalauncher_launcher_format_log_line (
    "18:06:21 [stdout] ]]></log4j:Message>", &is_error));
  g_assert_null (nuvashalauncher_launcher_format_log_line (
    "18:06:59 [stdout] ]]></log4j:Throwable>", &is_error));

  /* Single-line Log4j message strips XML tags. */
  is_error = FALSE;
  out = nuvashalauncher_launcher_format_log_line (
    "18:06:21 [stdout]     <log4j:Message><![CDATA[Loading Minecraft 26.3]]></log4j:Message>",
    &is_error);
  g_assert_cmpstr (out, ==, "Loading Minecraft 26.3");
  g_assert_false (is_error);
  g_clear_pointer (&out, g_free);

  /* Multiline Log4j message opening line strips prefix without needing closing tag. */
  is_error = FALSE;
  out = nuvashalauncher_launcher_format_log_line (
    "18:06:21 [stdout]     <log4j:Message><![CDATA[Loading 204 mods:", &is_error);
  g_assert_cmpstr (out, ==, "Loading 204 mods:");
  g_assert_false (is_error);
  g_clear_pointer (&out, g_free);

  /* Multiline Log4j throwable opening line strips prefix and flags error. */
  is_error = FALSE;
  out = nuvashalauncher_launcher_format_log_line (
    "18:06:59 [stdout]     <log4j:Throwable><![CDATA[com.google.gson.JsonParseException: bad",
    &is_error);
  g_assert_cmpstr (out, ==, "com.google.gson.JsonParseException: bad");
  g_assert_true (is_error);
  g_clear_pointer (&out, g_free);

  /* Stack trace continuation preserves leading indentation. */
  is_error = FALSE;
  out = nuvashalauncher_launcher_format_log_line (
    "18:06:59 [stdout] \tat knot//net.minecraft.client.Main.main(Main.java:1)",
    &is_error);
  g_assert_cmpstr (out, ==, "\tat knot//net.minecraft.client.Main.main(Main.java:1)");
  g_clear_pointer (&out, g_free);

  is_error = TRUE;
  out = nuvashalauncher_launcher_format_log_line (
    "18:06:59 [stderr] OpenJDK 64-Bit Server VM warning: test", &is_error);
  g_assert_false (is_error);
  g_clear_pointer (&out, g_free);

  out = nuvashalauncher_launcher_format_log_line (
    "18:06:59 [stderr] [main/INFO] Ready", &is_error);
  g_assert_false (is_error);
  g_clear_pointer (&out, g_free);

  /* Explicit failures on stderr keep the error prefix. */
  is_error = FALSE;
  out = nuvashalauncher_launcher_format_log_line (
    "18:06:59 [stderr] Failed to load plugin", &is_error);
  g_assert_cmpstr (out, ==, "[18:06:59] [ERROR] Failed to load plugin");
  g_assert_true (is_error);
}

static void
test_classpath_summary_in_log (void)
{
  g_autoptr (NuvashaLauncherInstance) instance = new_instance ("cp-summary");
  g_autoptr (NuvashaLauncher) launcher = nuvashalauncher_launcher_new (instance, NULL, NULL);
  g_autoptr (GPtrArray) argv = argv_of (write_script ("cp-summary.sh", "exit 0"));
  g_autoptr (GError) error = NULL;
  Watch watch = { 0 };

  g_ptr_array_add (argv, g_strdup ("-cp"));
  g_ptr_array_add (argv, g_strdup ("/a.jar:/b.jar:/c.jar:/d.jar:/e.jar"));
  g_ptr_array_add (argv, g_strdup ("Main"));

  g_assert_true (nuvashalauncher_launcher_spawn (launcher, argv, &error));
  g_assert_no_error (error);
  watch_until (&watch, launcher, NUVASHALAUNCHER_LAUNCH_STOPPED);

  assert_log_has (launcher, "-cp '<5 entries>'");
  {
    g_autofree char *log = nuvashalauncher_launcher_get_log_text (launcher);
    g_assert_null (strstr (log, "/a.jar:/b.jar"));
  }
  watch_clear (&watch);
}

int
main (void)
{
  g_print ("# Launch process tests\n");

  root = g_dir_make_tmp ("nuvashalauncher-test-launch-XXXXXX", NULL);

  test_output_and_clean_exit ();
  g_print ("ok - stdout and stderr arrive tagged and timestamped\n");

  test_real_java_launch ();

  test_exit_code_makes_a_crash ();
  g_print ("ok - a non-zero exit is a crash\n");

  test_crash_report_makes_a_crash ();
  g_print ("ok - a crash report of this run is a crash\n");

  test_old_crash_report_does_not_count ();
  g_print ("ok - a crash report of an earlier run is not\n");

  test_child_environment ();
  g_print ("ok - the game does not inherit GDK_BACKEND\n");

  test_child_inherits_the_rest_of_the_environment ();
  g_print ("ok - the game inherits everything else\n");

  test_duplicate_launch_prevention ();
  g_print ("ok - an instance is only ever launched once\n");

  test_stop_ends_the_game ();
  g_print ("ok - a stop ends the game through SIGTERM\n");

  test_stop_forces_a_game_that_ignores_sigterm ();
  g_print ("ok - a game that ignores SIGTERM is stopped for good\n");

  test_line_limit_and_clear ();
  g_print ("ok - the log keeps the newest lines and can be cleared\n");

  test_authenticated_game_arguments ();
  g_print ("ok - authenticated game arguments use an inherited file on Java 9+\n");

  test_spawn_failure_is_a_failure ();
  g_print ("ok - a java that cannot be run fails the launch\n");

  test_format_log_line ();
  g_print ("ok - log formatter strips single-line and multiline Log4j XML\n");

  test_classpath_summary_in_log ();
  g_print ("ok - long classpaths are summarized in the launch log\n");

  remove_test_dir (root);
  g_clear_pointer (&root, g_free);

  return EXIT_SUCCESS;
}
