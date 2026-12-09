/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#define _GNU_SOURCE

#include "launcher-private.h"
#include "util/i18n.h"
#include "util/line-reader.h"

#include <errno.h>
#include <gio/gunixoutputstream.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

/* Internal subprocess, output, and crash-report workflow. */

#define GAME_ARGUMENTS_FD 3

/* ---------------------------------------------------------- *
 * Connect process output to the launcher log
 * ---------------------------------------------------------- */

static void
on_output_line (const char *line, gboolean stderr_line, gpointer user_data)
{
  NuvashaLauncher *self = NUVASHALAUNCHER_LAUNCHER (user_data);

  log_line_raw (self, stderr_line ? TAG_STDERR : TAG_STDOUT, line);
}

static void
child_setup (gpointer user_data G_GNUC_UNUSED)
{
  /* Keep Java and its descendants in a private group so stopping an instance
   * cannot leave helper processes running after the game exits. */
  setpgid (0, 0);
}

void
nuvashalauncher_launcher_signal_process_group (NuvashaLauncher *self,
                                               int signal_number)
{
  const char *identifier = NULL;
  char *end = NULL;
  gint64 pid = 0;

  g_return_if_fail (NUVASHALAUNCHER_IS_LAUNCHER (self));

  if (self->process.process != NULL)
    identifier = g_subprocess_get_identifier (self->process.process);

  if (identifier != NULL)
    pid = g_ascii_strtoll (identifier, &end, 10);

  if (pid > 1 && end != identifier && *end == '\0' && kill ((pid_t) -pid,
                                                               signal_number) == 0)
    return;

  if (self->process.process != NULL)
    g_subprocess_send_signal (self->process.process, signal_number);
}

static void
on_output_done (GError *error, gpointer user_data)
{
  NuvashaLauncher *self = NUVASHALAUNCHER_LAUNCHER (user_data);

  if (error != NULL)
    log_line (self, TAG_STDOUT, "the output of the game cannot be read: %s",
              error->message);

  if (--self->process.readers == 0 && self->process.exited)
    finish_launch (self);
}

/* Takes the stream it is given over. */
static void
watch_output (NuvashaLauncher *self, GInputStream *stream, gboolean stderr_line)
{
  NuvashaLauncherLineReader *reader = nuvashalauncher_line_reader_new (
    stream, stderr_line, on_output_line, on_output_done, g_object_ref (self),
    g_object_unref);

  self->process.readers++;
  nuvashalauncher_line_reader_start (reader);
}

/* ---------------------------------------------------------- *
 * The process
 * ---------------------------------------------------------- */

/* Force-stop a game that ignored SIGTERM. Report it as stopped, not crashed. */
gboolean
on_stop_timeout (gpointer user_data)
{
  NuvashaLauncher *self = NUVASHALAUNCHER_LAUNCHER (user_data);
  guint source_id = self->process.stop_timeout;

  self->process.stop_timeout = 0;
  nuvashalauncher_task_scope_forget_source (self->scope, source_id);

  log_line (self, TAG_STATE,
            "the game did not stop within %d seconds, ending it now",
            NUVASHALAUNCHER_LAUNCH_STOP_TIMEOUT);

  nuvashalauncher_launcher_signal_process_group (self, SIGKILL);

  return G_SOURCE_REMOVE;
}

static void
on_process_exited (GObject *source, GAsyncResult *result, gpointer user_data)
{
  NuvashaLauncher *self = NUVASHALAUNCHER_LAUNCHER (user_data);

  /* How it ended is read from the process itself: wait_finish() only
     says whether the exit was a clean one. */
  g_subprocess_wait_finish (G_SUBPROCESS (source), result, NULL);

  self->process.exited = TRUE;
  self->process.exited_normally = g_subprocess_get_if_exited (self->process.process);
  self->process.terminated_by_signal = g_subprocess_get_if_signaled (self->process.process);

  if (self->process.exited_normally)
    self->process.exit_status = g_subprocess_get_exit_status (self->process.process);

  if (self->process.terminated_by_signal)
    self->process.term_signal = g_subprocess_get_term_sig (self->process.process);

  /* The pipes can still hold the last lines of the game, so the launch
     is over once they have been read. Keep self->process.process until
     finish_launch() so process group signals can still be sent if
     readers hang. */
  if (self->process.readers == 0)
    finish_launch (self);

  g_object_unref (self);
}

/* Keep authenticated game arguments out of the Java 9+ process command line.
 * Java expands the arguments from an anonymous file inherited by the child.
 * JVM options stay on argv so user-provided @files keep their usual meaning. */
static gboolean
attach_game_arguments (GSubprocessLauncher *launcher, GPtrArray *argv,
                       guint first, GError **error)
{
  g_autoptr (GString) contents = g_string_new (NULL);

  for (guint i = first; i < argv->len; i++)
    {
      g_string_append_c (contents, '"');
      for (const char *p = g_ptr_array_index (argv, i); *p != '\0'; p++)
        switch (*p)
          {
          case '\\': g_string_append (contents, "\\\\"); break;
          case '"':  g_string_append (contents, "\\\""); break;
          case '\n': g_string_append (contents, "\\n"); break;
          case '\r': g_string_append (contents, "\\r"); break;
          case '\t': g_string_append (contents, "\\t"); break;
          case '\f': g_string_append (contents, "\\f"); break;
          default:   g_string_append_c (contents, *p); break;
          }
      g_string_append (contents, "\"\n");
    }

  int fd = memfd_create ("nuvasha-game-args", MFD_CLOEXEC);
  if (fd < 0 || fchmod (fd, 0600) != 0)
    {
      int saved_errno = errno;
      if (fd >= 0)
        close (fd);
      g_set_error (error, NUVASHALAUNCHER_LAUNCH_ERROR,
                   NUVASHALAUNCHER_LAUNCH_ERROR_ARGUMENTS,
                   "could not open the private Java argument file: %s",
                   g_strerror (saved_errno));
      return FALSE;
    }

  g_autoptr (GOutputStream) output = g_unix_output_stream_new (fd, FALSE);
  gboolean wrote = g_output_stream_write_all (output, contents->str, contents->len,
                                              NULL, NULL, error);
  if (contents->len > 0)
    explicit_bzero (contents->str, contents->len);
  if (!wrote)
    {
      close (fd);
      return FALSE;
    }

  if (lseek (fd, 0, SEEK_SET) != 0)
    {
      int saved_errno = errno;
      close (fd);
      g_set_error (error, NUVASHALAUNCHER_LAUNCH_ERROR,
                   NUVASHALAUNCHER_LAUNCH_ERROR_ARGUMENTS,
                   "could not rewind the private Java argument file: %s",
                   g_strerror (saved_errno));
      return FALSE;
    }

  g_subprocess_launcher_take_fd (launcher, fd, GAME_ARGUMENTS_FD);
  return TRUE;
}

gboolean
nuvashalauncher_launcher_spawn (NuvashaLauncher *self, GPtrArray *argv, GError **error)
{
  return nuvashalauncher_launcher_spawn_game (self, argv, 0, error);
}

gboolean
nuvashalauncher_launcher_spawn_game (NuvashaLauncher *self, GPtrArray *argv,
                                     guint main_class_index, GError **error)
{
  g_autoptr (GSubprocessLauncher) launcher = NULL;
  g_autoptr (GError) spawn_error = NULL;
  g_autofree char *shown = NULL;
  g_autoptr (GDateTime) now = NULL;
  g_autofree char **vector = NULL;
  const char *const *arguments = NULL;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_LAUNCHER (self), FALSE);
  g_return_val_if_fail (argv != NULL && main_class_index < argv->len, FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  /* The one rule that keeps a game from being started twice: the pipeline
     holds on to the process from the moment it spawns until the moment
     it is gone, and this is the only place a process is started. A
     launch that is still preparing has nothing to refuse yet, because
     this is how a launch ends. */
  if (self->process.process != NULL)
    {
      g_set_error (error, NUVASHALAUNCHER_LAUNCH_ERROR, NUVASHALAUNCHER_LAUNCH_ERROR_ALREADY_RUNNING,
                   "this instance is already %s",
                   nuvashalauncher_launch_state_to_string (self->state));
      return FALSE;
    }

  launcher = g_subprocess_launcher_new (G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                                         G_SUBPROCESS_FLAGS_STDERR_PIPE);
  gboolean use_argfile = main_class_index > 0 && self->preparation.java_major_version >= 9 &&
                         self->log_access_token != NULL;
  if (use_argfile && !attach_game_arguments (launcher, argv, main_class_index, &spawn_error))
    {
      launch_finished_with_error (self, g_error_copy (spawn_error));
      g_propagate_error (error, g_steal_pointer (&spawn_error));
      return FALSE;
    }

  guint prefix_length = use_argfile ? main_class_index : argv->len;
  vector = g_new0 (char *, prefix_length + (use_argfile ? 2 : 1));
  for (guint i = 0; i < prefix_length; i++)
    vector[i] = g_ptr_array_index (argv, i);
  if (use_argfile)
    vector[prefix_length] = "@/proc/self/fd/" G_STRINGIFY (GAME_ARGUMENTS_FD);
  arguments = (const char *const *) vector;

  g_subprocess_launcher_set_child_setup (launcher, child_setup, NULL, NULL);

  /* The game is not nuvashalauncher and must not inherit a GDK backend selection. Nothing
     else about the environment is changed, DISPLAY included. */
  g_subprocess_launcher_unsetenv (launcher, "GDK_BACKEND");

  if (self->preparation.use_dedicated_gpu)
    {
      g_subprocess_launcher_setenv (launcher, "DRI_PRIME", "1", TRUE);
      g_subprocess_launcher_setenv (launcher, "__NV_PRIME_RENDER_OFFLOAD", "1", TRUE);
      g_subprocess_launcher_setenv (launcher, "__GLX_VENDOR_LIBRARY_NAME", "nvidia", TRUE);
      g_subprocess_launcher_setenv (launcher, "__VK_LAYER_NV_optimus", "NVIDIA_only", TRUE);
    }

  /* The game writes its own files next to the instance: its worlds, its
     logs, its crash reports. */
  g_subprocess_launcher_set_cwd (launcher, self->game_directory);

  set_state (self, NUVASHALAUNCHER_LAUNCH_LAUNCHING, "starting the game");

  /* What is about to run, with the token of the session taken out: the
     command line is worth having in the log, the token is not. */
  shown = nuvashalauncher_launch_redact (argv);
  log_line (self, TAG_STATE, "%s", shown);

  /* Capture the start boundary before spawning: a very short-lived process
   * can create its crash report before spawnv() returns to this thread. */
  now = g_date_time_new_now_utc ();
  self->process.started_at = now != NULL ? g_date_time_to_unix_usec (now) : 0;

  self->process.process =
    g_subprocess_launcher_spawnv (launcher, arguments, &spawn_error);

  if (self->process.process == NULL)
    {
      launch_finished_with_error (self, g_error_copy (spawn_error));
      g_propagate_error (error, g_steal_pointer (&spawn_error));
      return FALSE;
    }

   self->process.stop_requested = FALSE;
   self->process.exited = FALSE;
  self->process.exited_normally = FALSE;
  self->process.terminated_by_signal = FALSE;
  self->process.exit_status = 0;
  self->process.term_signal = 0;
  self->process.readers = 0;

  log_line (self, TAG_STATE, "the game runs as process %s",
            g_subprocess_get_identifier (self->process.process));

  watch_output (self, g_subprocess_get_stdout_pipe (self->process.process), FALSE);
  watch_output (self, g_subprocess_get_stderr_pipe (self->process.process), TRUE);

  g_subprocess_wait_async (self->process.process, NULL, on_process_exited,
                           g_object_ref (self));

  /* The process is up: that is the event the Running state comes from. */
  set_state (self, NUVASHALAUNCHER_LAUNCH_RUNNING, NULL);

  return TRUE;
}
