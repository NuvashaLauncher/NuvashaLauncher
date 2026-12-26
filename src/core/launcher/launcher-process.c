/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#define _GNU_SOURCE

#include "launcher-private.h"
#include "app/desktop-shortcut.h"
#include "app/errors.h"
#include "util/i18n.h"
#include "util/line-reader.h"

#include <errno.h>
#include <fcntl.h>
#include <gio/gunixoutputstream.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

/* Internal subprocess, output, and crash-report workflow. */

#define GAME_ARGUMENTS_FD 3
#define GAME_INSTANCE_LOCK_FD 4

/* ---------------------------------------------------------- *
 * Connect process output to the launcher log
 * ---------------------------------------------------------- */

static char *
event_attribute (const char *event, const char *key)
{
  const char *start = strstr (event, key);
  if (!start)
    return NULL;
  start += strlen (key);
  const char *end = strchr (start, '"');
  return end && end > start && end - start <= 256 ? g_strndup (start, end - start) : NULL;
}

static char *
event_prefix (const char *event)
{
  g_autofree char *thread = event_attribute (event, " thread=\"");
  g_autofree char *level = event_attribute (event, " level=\"");
  g_autofree char *timestamp = event_attribute (event, " timestamp=\"");
  g_autoptr (GDateTime) time = NULL;
  guint64 millis;
  if (timestamp && g_ascii_string_to_unsigned (timestamp, 10, 0, 253402300799999,
                                                &millis, NULL))
    time = g_date_time_new_from_unix_local ((gint64) (millis / 1000));
  if (!time)
    time = g_date_time_new_now_local ();
  g_autofree char *clock = g_date_time_format (time, "%H:%M:%S");
  if (thread)
    g_strdelimit (thread, "[]", '_');
  if (level)
    g_strdelimit (level, "[]/", '_');
  /* Java permits unnamed threads. Never attribute their output to main. */
  return g_strdup_printf ("[%s] [%s/%s]", clock,
                          thread && *g_strstrip (thread) ? thread : "unnamed",
                          level ? level : "MESSAGE");
}

static void
on_output_line (const char *line, gboolean stderr_line, gpointer user_data)
{
  NuvashaLauncher *self = NUVASHALAUNCHER_LAUNCHER (user_data);
  const char *tag = stderr_line ? TAG_STDERR : TAG_STDOUT;
  char **prefix = &self->process.xml_prefix[stderr_line ? 1 : 0];
  const char *body = line + strspn (line, " \t");
  const char *opening = "<log4j:Message><![CDATA[";

  if (g_str_has_prefix (body, "<log4j:Event "))
    {
      g_free (*prefix);
      *prefix = event_prefix (body);
    }
  else if (g_str_has_prefix (body, "</log4j:Event>"))
    g_clear_pointer (prefix, g_free);
  else if (*prefix && g_str_has_prefix (body, opening))
    {
      g_autofree char *header = g_steal_pointer (prefix);
      log_line (self, tag, "%s%s %s", opening, header, body + strlen (opening));
      return;
    }
  log_line_raw (self, tag, line);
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
  pid_t pid = 0;

  g_return_if_fail (NUVASHALAUNCHER_IS_LAUNCHER (self));

  if (self->process.pgid > 1)
    pid = self->process.pgid;
  else if (self->process.process != NULL)
    {
      const char *identifier = g_subprocess_get_identifier (self->process.process);
      if (identifier != NULL)
        {
          char *end = NULL;
          gint64 parsed = g_ascii_strtoll (identifier, &end, 10);
          if (parsed > 1 && end != identifier && *end == '\0')
            pid = (pid_t) parsed;
        }
    }

  if (pid > 1 && kill (-pid, signal_number) == 0)
    return;

  if (self->process.process != NULL)
    g_subprocess_send_signal (self->process.process, signal_number);
}

static void
on_output_done (GError *error, gpointer user_data)
{
  NuvashaLauncher *self = NUVASHALAUNCHER_LAUNCHER (user_data);

  if (error != NULL && !nuvashalauncher_error_is_cancelled (error))
    log_line (self, TAG_STDOUT, "[ERROR] Could not read Minecraft output: %s",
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

  if (self->process.reader_cancellable != NULL)
    nuvashalauncher_line_reader_set_cancellable (reader, self->process.reader_cancellable);
  self->process.readers++;
  nuvashalauncher_line_reader_start (reader);
}

static gboolean
on_reader_drain_timeout (gpointer user_data)
{
  NuvashaLauncher *self = NUVASHALAUNCHER_LAUNCHER (user_data);
  guint source_id = self->process.reader_drain_timeout;

  self->process.reader_drain_timeout = 0;
  nuvashalauncher_task_scope_forget_source (self->scope, source_id);

  if (self->process.reader_cancellable != NULL)
    g_cancellable_cancel (self->process.reader_cancellable);

  return G_SOURCE_REMOVE;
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
            "[WARN] Minecraft did not stop within %d seconds. Forcing exit.",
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

  if (self->process.stop_timeout != 0)
    {
      nuvashalauncher_task_scope_remove_source (self->scope, self->process.stop_timeout);
      self->process.stop_timeout = 0;
    }

  /* The pipes can still hold the last lines of the game, so the launch
     is over once they have been read. If a descendant process (e.g. a
     browser launched via xdg-open) inherited stdout/stderr, cancel the
     readers after a short drain timeout so the instance does not stay
     stuck in RUNNING forever. */
  if (self->process.readers == 0)
    finish_launch (self);
  else if (self->process.reader_drain_timeout == 0)
    {
      guint drain_ms = nuvashalauncher_task_use_fast_timers () ? 200 : 2000;
      self->process.reader_drain_timeout =
        g_timeout_add (drain_ms, on_reader_drain_timeout, self);
      g_source_set_name_by_id (self->process.reader_drain_timeout,
                               "nuvashalauncher-launch-reader-drain");
      nuvashalauncher_task_scope_track_source (self->scope,
                                               self->process.reader_drain_timeout);
    }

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

static gboolean
has_nvidia_gpu (void)
{
  static gsize cached = 0;

  if (g_once_init_enter (&cached))
    {
      gboolean found = g_file_test ("/dev/nvidiactl", G_FILE_TEST_EXISTS);

      if (!found)
        {
          static const char *const vendor_dirs[] = {
            "/usr/share/glvnd/egl_vendor.d",
            "/etc/glvnd/egl_vendor.d",
          };
          for (gsize i = 0; i < G_N_ELEMENTS (vendor_dirs) && !found; i++)
            {
              GDir *dir = g_dir_open (vendor_dirs[i], 0, NULL);
              if (dir == NULL)
                continue;
              const char *name;
              while ((name = g_dir_read_name (dir)) != NULL)
                {
                  if (strstr (name, "nvidia") != NULL && g_str_has_suffix (name, ".json"))
                    {
                      found = TRUE;
                      break;
                    }
                }
              g_dir_close (dir);
            }
        }

      g_once_init_leave (&cached, found ? 2 : 1);
    }

  return cached == 2;
}

static void
on_gamemode_bus_ready (GObject      *source G_GNUC_UNUSED,
                       GAsyncResult *result,
                       gpointer      user_data)
{
  pid_t pid = GPOINTER_TO_INT (user_data);
  g_autoptr (GDBusConnection) bus = g_bus_get_finish (result, NULL);

  if (bus == NULL)
    return;

  g_dbus_connection_call (bus,
                          NUVASHALAUNCHER_PORTAL_BUS_NAME,
                          NUVASHALAUNCHER_PORTAL_OBJECT_PATH,
                          "org.freedesktop.portal.GameMode",
                          "RegisterGame",
                          g_variant_new ("(i)", (gint32) pid),
                          G_VARIANT_TYPE ("(i)"),
                          G_DBUS_CALL_FLAGS_NONE,
                          2000,
                          NULL, NULL, NULL);
}

static void
register_gamemode_portal_for_pid (pid_t pid)
{
  if (pid <= 1)
    return;

  g_bus_get (G_BUS_TYPE_SESSION, NULL, on_gamemode_bus_ready,
             GINT_TO_POINTER (pid));
}

static void
log_arguments (NuvashaLauncher *self, GPtrArray *argv, guint first, guint end, const char *label)
{
  g_autoptr (GPtrArray) args = g_ptr_array_new_with_free_func (g_free);

  const char *natives = self->preparation.resolved ? self->preparation.resolved->natives_directory : NULL;
  gsize len = natives ? strlen (natives) : 0;
  while (len && G_IS_DIR_SEPARATOR (natives[len - 1]))
    len--;

  for (guint i = first; i < end; i++)
    {
      const char *arg = g_ptr_array_index (argv, i);
      const char *equals = strchr (arg, '=');
      const char *value = equals ? equals + 1 : NULL;
      if (len && g_str_has_prefix (arg, "-D") && value &&
          strncmp (value, natives, len) == 0 &&
          (!value[len] || G_IS_DIR_SEPARATOR (value[len])))
        g_ptr_array_add (args, g_strdup_printf ("%.*s<natives>%s",
                                                (int) (value - arg), arg, value + len));
      else
        g_ptr_array_add (args, g_strdup (arg));
      if ((g_str_equal (arg, "-cp") || g_str_equal (arg, "-classpath") ||
           g_str_equal (arg, "--class-path")) && i + 1 < end)
        {
          const char *cp = g_ptr_array_index (argv, ++i);
          guint entries = 1;
          for (const char *p = cp; *p; p++)
            if (*p == G_SEARCHPATH_SEPARATOR)
              entries++;
          g_ptr_array_add (args, g_strdup_printf ("<%u entries>", entries));
        }
    }
  if (!label)
    {
      g_autofree char *command = nuvashalauncher_launch_redact (args);
      log_line_raw (self, TAG_STATE, command);
      return;
    }

  log_section (self, label);
  g_autofree char *shown = launch_redact_lines (args);
  g_auto (GStrv) lines = g_strsplit (*shown ? shown : "(none)", "\n", -1);
  for (guint i = 0; lines[i]; i++)
    log_line (self, TAG_STATE, "  %s", lines[i]);
}

gboolean
nuvashalauncher_launcher_spawn_game (NuvashaLauncher *self, GPtrArray *argv,
                                     guint main_class_index, GError **error)
{
  g_autoptr (GSubprocessLauncher) launcher = NULL;
  g_autoptr (GError) spawn_error = NULL;
  g_autoptr (GDateTime) now = NULL;
  g_autofree char **vector = NULL;
  const char *const *arguments = NULL;
  gboolean disable_atfiles = FALSE;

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

  for (guint i = 0; i < main_class_index && i < argv->len; i++)
    {
      if (g_strcmp0 (g_ptr_array_index (argv, i), "--disable-@files") == 0)
        {
          disable_atfiles = TRUE;
          break;
        }
    }

  launcher = g_subprocess_launcher_new (G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                                         G_SUBPROCESS_FLAGS_STDERR_PIPE);
  /* The game retains the lock if the launcher terminates before it does. */
  if (self->instance_lock_fd >= 0)
    {
      int fd = fcntl (self->instance_lock_fd, F_DUPFD_CLOEXEC, 5);
      if (fd < 0)
        {
          int code = errno;
          spawn_error = g_error_new (G_IO_ERROR, g_io_error_from_errno (code),
                                    "cannot pass the instance lock to Minecraft: %s", g_strerror (code));
          launch_finished_with_error (self, g_error_copy (spawn_error));
          g_propagate_error (error, g_steal_pointer (&spawn_error));
          return FALSE;
        }
      g_subprocess_launcher_take_fd (launcher, fd, GAME_INSTANCE_LOCK_FD);
    }
  gboolean use_argfile = !disable_atfiles &&
                         main_class_index > 0 &&
                         self->preparation.java_major_version >= 9 &&
                         self->log_access_token != NULL &&
                         *self->log_access_token != '\0';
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
      /* Only report overrides set here, never the inherited environment. */
      log_section (self, "GPU environment");
      static const struct {
        const char *key;
        const char *value;
      } overrides[] = {
        { "DRI_PRIME", "1" },
        { "__NV_PRIME_RENDER_OFFLOAD", "1" },
        { "__GLX_VENDOR_LIBRARY_NAME", "nvidia" },
        { "__VK_LAYER_NV_optimus", "NVIDIA_only" }
      };
      guint count = has_nvidia_gpu () ? G_N_ELEMENTS (overrides) : 1;
      for (guint i = 0; i < count; i++)
        {
          g_subprocess_launcher_setenv (launcher, overrides[i].key, overrides[i].value, TRUE);
          log_line (self, TAG_STATE, "  %s=%s", overrides[i].key, overrides[i].value);
        }
    }

  /* The game writes its own files next to the instance: its worlds, its
     logs, its crash reports. */
  g_subprocess_launcher_set_cwd (launcher, self->game_directory);

  self->process.stop_requested = FALSE;
  guint64 gen = self->launch_generation;
  set_state (self, NUVASHALAUNCHER_LAUNCH_LAUNCHING, "starting the game");
  if (self->process.stop_requested || self->launch_generation != gen)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_CANCELLED,
                           "launch was cancelled");
      return FALSE;
    }

  if (main_class_index == 0)
    log_arguments (self, argv, 0, argv->len, NULL);
  else
    {
      guint first = 1;
      while (first < main_class_index && self->preparation.java_executable &&
             g_strcmp0 (g_ptr_array_index (argv, first - 1), self->preparation.java_executable) != 0)
        first++;
      if (first > 1)
        log_arguments (self, argv, 0, first - 1, "Wrappers");
      log_arguments (self, argv, first, main_class_index, "JVM arguments");
      log_section (self, "Main class");
      log_line (self, TAG_STATE, "  %s", (char *) g_ptr_array_index (argv, main_class_index));
      log_arguments (self, argv, main_class_index + 1, argv->len, "Minecraft arguments");
    }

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
  g_clear_object (&self->process.reader_cancellable);
  self->process.reader_cancellable = g_cancellable_new ();
  self->process.pgid = 0;
  {
    const char *ident = g_subprocess_get_identifier (self->process.process);
    if (ident != NULL)
      {
        char *end = NULL;
        gint64 parsed = g_ascii_strtoll (ident, &end, 10);
        if (parsed > 1 && end != ident && *end == '\0')
          self->process.pgid = (pid_t) parsed;
      }
  }

  if (self->preparation.use_gamemode && self->process.pgid > 1)
    register_gamemode_portal_for_pid (self->process.pgid);

  log_line_raw (self, TAG_STATE, "");
  log_line (self, TAG_STATE, "Minecraft process ID: %s",
            g_subprocess_get_identifier (self->process.process));
  log_line_raw (self, TAG_STATE, "");

  g_clear_pointer (&self->process.xml_prefix[0], g_free);
  g_clear_pointer (&self->process.xml_prefix[1], g_free);
  watch_output (self, g_subprocess_get_stdout_pipe (self->process.process), FALSE);
  watch_output (self, g_subprocess_get_stderr_pipe (self->process.process), TRUE);

  g_subprocess_wait_async (self->process.process, NULL, on_process_exited,
                           g_object_ref (self));

  /* The process is up: that is the event the Running state comes from. */
  set_state (self, NUVASHALAUNCHER_LAUNCH_RUNNING, NULL);

  return TRUE;
}
