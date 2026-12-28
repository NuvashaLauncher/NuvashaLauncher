/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "cli-private.h"
#include "accounts/auth-microsoft.h"
#include "download/download.h"
#include "app/errors.h"
#include "instance/instance-manager.h"
#include "java/java-download.h"
#include "launcher/launcher.h"
#include "modpack/modpack.h"
#include "app/context.h"
#include "util/settings.h"

#include <glib-unix.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

typedef struct {
  GMainLoop *loop;
  NuvashaLauncherTaskScope *scope;
  NuvashaLauncherDeviceCode *code;
  int exit_code;
  CliSignalWatch *sigint_watch;
  CliSignalWatch *sigterm_watch;
} SignInData;

static gboolean
sign_in_interrupted (SignInData *data)
{
  if ((data->sigint_watch != NULL && data->sigint_watch->received_signal != 0) ||
      (data->sigterm_watch != NULL && data->sigterm_watch->received_signal != 0))
    {
      g_main_loop_quit (data->loop);
      return TRUE;
    }
  return FALSE;
}

static void
on_cli_sign_in_ready (GObject *source G_GNUC_UNUSED,
                      GAsyncResult *result,
                      gpointer user_data)
{
  SignInData *data = user_data;
  if (sign_in_interrupted (data))
    return;
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherAccount) account =
    nuvashalauncher_auth_sign_in_finish (result, &error);

  if (account == NULL)
    {
      g_printerr ("%s\n", nuvashalauncher_error_message (error));
      data->exit_code = 1;
      g_main_loop_quit (data->loop);
      return;
    }

  g_autoptr (NuvashaLauncherContext) ctx = nuvashalauncher_context_new ();
  NuvashaLauncherAccounts *accounts = nuvashalauncher_context_get_accounts (ctx);
  g_autoptr (GError) load_error = NULL;
  if (!nuvashalauncher_accounts_load_sync (accounts, &load_error))
    {
      g_printerr ("%s\n", nuvashalauncher_error_message (load_error));
      data->exit_code = 1;
      g_main_loop_quit (data->loop);
      return;
    }
  if (!nuvashalauncher_accounts_add (accounts, account, &error))
    {
      g_printerr ("%s\n", nuvashalauncher_error_message (error));
      data->exit_code = 1;
      g_main_loop_quit (data->loop);
      return;
    }
  if (!nuvashalauncher_accounts_flush_sync (accounts, &error))
    {
      g_printerr ("%s\n", nuvashalauncher_error_message (error));
      data->exit_code = 1;
      g_main_loop_quit (data->loop);
      return;
    }

  g_print ("%s  %s\n",
           account->uuid != NULL ? account->uuid : "",
           account->name != NULL ? account->name : "");
  data->exit_code = 0;
  g_main_loop_quit (data->loop);
}

static void
on_cli_device_code_ready (GObject *source G_GNUC_UNUSED,
                          GAsyncResult *result,
                          gpointer user_data)
{
  SignInData *data = user_data;
  if (sign_in_interrupted (data))
    return;
  g_autoptr (GError) error = NULL;
  NuvashaLauncherDeviceCode *code =
    nuvashalauncher_auth_device_code_finish (result, &error);

  if (code == NULL)
    {
      g_printerr ("%s\n", nuvashalauncher_error_message (error));
      data->exit_code = 1;
      g_main_loop_quit (data->loop);
      return;
    }

  g_clear_pointer (&data->scope, nuvashalauncher_task_scope_unref);
  data->code = code;

  g_printerr ("Open %s and enter code: %s\n",
              code->verification_uri != NULL ? code->verification_uri : "https://www.microsoft.com/link",
              code->user_code != NULL ? code->user_code : "");
  g_printerr ("Waiting for sign-in...\n");
  fflush (stderr);

  data->scope = nuvashalauncher_auth_sign_in_async (code, on_cli_sign_in_ready, data);
}

int
cli_sign_in_microsoft (void)
{
  g_autoptr (GMainLoop) loop = g_main_loop_new (NULL, FALSE);
  SignInData data = { loop, NULL, NULL, 1, NULL, NULL };
  CliSignalWatch sigint_watch = { &data.scope, 0, SIGINT, 0 };
  CliSignalWatch sigterm_watch = { &data.scope, 0, SIGTERM, 0 };
  data.sigint_watch = &sigint_watch;
  data.sigterm_watch = &sigterm_watch;
  sigint_watch.source_id = g_unix_signal_add (SIGINT, cli_on_scope_signal, &sigint_watch);
  sigterm_watch.source_id = g_unix_signal_add (SIGTERM, cli_on_scope_signal, &sigterm_watch);

  data.scope = nuvashalauncher_auth_device_code_async (on_cli_device_code_ready, &data);
  g_main_loop_run (loop);

  int sig = sigint_watch.received_signal != 0
              ? sigint_watch.received_signal
              : sigterm_watch.received_signal;
  g_clear_handle_id (&sigint_watch.source_id, g_source_remove);
  g_clear_handle_id (&sigterm_watch.source_id, g_source_remove);
  g_clear_pointer (&data.scope, nuvashalauncher_task_scope_unref);
  g_clear_pointer (&data.code, nuvashalauncher_device_code_free);
  return sig != 0 ? 128 + sig : data.exit_code;
}

typedef struct {
  GMainLoop *loop;
  NuvashaLauncherDownloadService *service;
  NuvashaLauncherTaskScope *scope;
  NuvashaLauncherJavaRelease *release;
  CliProgressBar progress;
  int major;
  int exit_code;
  CliSignalWatch *sigint_watch;
  CliSignalWatch *sigterm_watch;
} DownloadJavaData;

static void
on_cli_java_download_progress (NuvashaLauncherJavaDownloadStage stage,
                               goffset bytes_done,
                               goffset bytes_total,
                               gpointer user_data)
{
  DownloadJavaData *data = user_data;
  const char *label = "Downloading Java";
  double fraction = -1.0;

  if (stage == NUVASHALAUNCHER_JAVA_DOWNLOAD_STAGE_EXTRACTING)
    label = "Installing Java";

  if (bytes_total > 0)
    fraction = (double) bytes_done / (double) bytes_total;

  cli_progress_update (&data->progress, label, fraction);
}

static void
on_cli_java_download_install_ready (GObject *source G_GNUC_UNUSED,
                                    GAsyncResult *result,
                                    gpointer user_data)
{
  DownloadJavaData *data = user_data;
  g_autoptr (GError) error = NULL;
  g_autofree char *java_path =
    nuvashalauncher_java_download_install_finish (result, &error);

  cli_progress_finish (&data->progress);

  if (java_path == NULL)
    {
      g_printerr ("%s\n", nuvashalauncher_error_message (error));
      data->exit_code = 1;
    }
  else
    {
      g_print ("%s\n", java_path);
      data->exit_code = 0;
    }

  g_main_loop_quit (data->loop);
}

static void
on_cli_java_download_list_ready (GObject *source G_GNUC_UNUSED,
                                 GAsyncResult *result,
                                 gpointer user_data)
{
  DownloadJavaData *data = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) releases =
    nuvashalauncher_java_download_list_finish (result, &error);

  if ((data->sigint_watch != NULL && data->sigint_watch->received_signal != 0) ||
      (data->sigterm_watch != NULL && data->sigterm_watch->received_signal != 0))
    {
      g_main_loop_quit (data->loop);
      return;
    }

  if (releases == NULL)
    {
      g_printerr ("%s\n", nuvashalauncher_error_message (error));
      data->exit_code = 1;
      g_main_loop_quit (data->loop);
      return;
    }

  for (guint i = 0; i < releases->len; i++)
    {
      NuvashaLauncherJavaRelease *r = g_ptr_array_index (releases, i);
      if (r->major_version == data->major)
        {
          data->release = nuvashalauncher_java_release_copy (r);
          break;
        }
    }

  if (data->release == NULL)
    {
      g_autoptr (GString) avail = g_string_new ("");
      for (guint i = 0; i < releases->len; i++)
        {
          NuvashaLauncherJavaRelease *r = g_ptr_array_index (releases, i);
          if (i > 0)
            g_string_append (avail, ", ");
          g_string_append_printf (avail, "%d", r->major_version);
        }
      g_printerr ("no matching release found for Java %d (available: %s)\n",
                  data->major, avail->len > 0 ? avail->str : "none");
      data->exit_code = 1;
      g_main_loop_quit (data->loop);
      return;
    }

  g_printerr ("Downloading %s %s...\n",
              nuvashalauncher_java_release_provider (data->release),
              data->release->version_display != NULL
                ? data->release->version_display
                : data->release->release_name);

  g_clear_pointer (&data->scope, nuvashalauncher_task_scope_unref);
  data->scope = nuvashalauncher_java_download_install_async (
    data->service, data->release, NULL,
    on_cli_java_download_progress, data, NULL,
    on_cli_java_download_install_ready, data);
}

int
cli_download_java_headless (const char *major_str)
{
  char *endptr = NULL;
  long parsed = (major_str != NULL) ? strtol (major_str, &endptr, 10) : 0;

  if (major_str == NULL || *major_str == '\0' || endptr == NULL || *endptr != '\0' ||
      parsed <= 0 || parsed > 1000)
    {
      g_printerr ("invalid Java major version \"%s\" (expected a positive integer like 21, 17, or 8)\n",
                  major_str != NULL ? major_str : "");
      return 2;
    }

  NuvashaLauncherDownloadService *service =
    nuvashalauncher_download_service_new ();
  g_autoptr (GMainLoop) loop = g_main_loop_new (NULL, FALSE);
  DownloadJavaData data = { loop, service, NULL, NULL, { 0 }, (int) parsed, 1, NULL, NULL };
  cli_progress_init (&data.progress);
  CliSignalWatch sigint_watch = { &data.scope, 0, SIGINT, 0 };
  CliSignalWatch sigterm_watch = { &data.scope, 0, SIGTERM, 0 };
  data.sigint_watch = &sigint_watch;
  data.sigterm_watch = &sigterm_watch;
  sigint_watch.source_id = g_unix_signal_add (SIGINT, cli_on_scope_signal, &sigint_watch);
  sigterm_watch.source_id = g_unix_signal_add (SIGTERM, cli_on_scope_signal, &sigterm_watch);

  data.scope = nuvashalauncher_java_download_list_async (
    service, NULL, on_cli_java_download_list_ready, &data);
  g_main_loop_run (loop);

  int sig = sigint_watch.received_signal != 0
              ? sigint_watch.received_signal
              : sigterm_watch.received_signal;
  g_clear_handle_id (&sigint_watch.source_id, g_source_remove);
  g_clear_handle_id (&sigterm_watch.source_id, g_source_remove);
  g_clear_pointer (&data.scope, nuvashalauncher_task_scope_unref);
  g_clear_pointer (&data.release, nuvashalauncher_java_release_free);
  nuvashalauncher_download_service_free (service);
  return sig != 0 ? 128 + sig : data.exit_code;
}

typedef struct {
  GMainLoop *loop;
  NuvashaLauncherInstanceManager *manager;
  NuvashaLauncherInstance *instance;
  gboolean overrides_applied;
  guint orig_ram_mib;
  guint orig_min_ram_mib;
  char *orig_jvm_args;
  gboolean launched;
  gint64 play_start_us;
  CliProgressBar progress;
  gboolean color_out;
  gboolean color_err;
  gboolean quiet;
  gboolean finished;
  int exit_code;
} HeadlessLaunchData;

static void
restore_instance_overrides (HeadlessLaunchData *data)
{
  if (!data->overrides_applied || data->instance == NULL)
    return;
  data->overrides_applied = FALSE;
  g_object_set (data->instance,
                "memory-mib", data->orig_ram_mib,
                "min-memory-mib", data->orig_min_ram_mib,
                "jvm-args", data->orig_jvm_args != NULL ? data->orig_jvm_args : "",
                NULL);
}

typedef struct {
  NuvashaLauncher *launcher;
  guint source_id;
  int signal_num;
  int received_signal;
} LaunchSignalWatch;

static gboolean
on_launch_signal (gpointer user_data)
{
  LaunchSignalWatch *watch = user_data;

  if (watch != NULL)
    {
      watch->received_signal = watch->signal_num;
      if (watch->launcher != NULL)
        nuvashalauncher_launcher_stop (watch->launcher);
    }

  return G_SOURCE_CONTINUE;
}

static gboolean
use_color (int fd)
{
  return isatty (fd) && !g_getenv ("NO_COLOR") && g_strcmp0 (g_getenv ("TERM"), "dumb") != 0;
}

static char *
style_message (const char *text, NuvashaLauncherLogLevel level)
{
  const char *style = NULL;
  switch (level)
    {
    case NUVASHA_LOG_LAUNCHER:
      if (g_str_has_prefix (text, "  [✔] "))
        return g_strconcat ("  [\033[1;32m✔\033[0m]", text + strlen ("  [✔]"), NULL);
      if (g_str_has_prefix (text, "  [✘] "))
        return g_strconcat ("  [\033[1m✘\033[0m]", text + strlen ("  [✘]"), NULL);
      if (*text && !g_str_has_prefix (text, "  "))
        style = g_str_has_suffix (text, ":") ? "1;94" : "94";
      break;
    case NUVASHA_LOG_DEBUG:   style = "90"; break;
    case NUVASHA_LOG_WARNING: style = "38;5;214"; break;
    case NUVASHA_LOG_ERROR:   style = "91"; break;
    case NUVASHA_LOG_FATAL:   style = "1;91"; break;
    default: break;
    }
  return style ? g_strdup_printf ("\033[%sm%s\033[0m", style, text) : g_strdup (text);
}

/* Mods sometimes add their own ANSI colors before the level prefix.
 * Keep classification and redirected output independent of those codes. */
static char *
strip_terminal_codes (const char *line)
{
  if (!strchr (line, '\033'))
    return NULL;

  GString *plain = g_string_sized_new (strlen (line));
  while (*line)
    {
      if (*line != '\033')
        {
          g_string_append_c (plain, *line++);
          continue;
        }
      line++;
      if (*line == '[')
        {
          line++;
          while (*line >= ' ' && *line <= '?')
            line++;
          if (*line >= '@' && *line <= '~')
            line++;
        }
    }
  return g_string_free (plain, FALSE);
}

char *
cli_format_launch_line (const char *line, gboolean color_out, gboolean color_err,
                        gboolean *to_stderr)
{
  NuvashaLauncherLogLevel level;
  g_autofree char *plain = strip_terminal_codes (line);
  g_autofree char *text = nuvashalauncher_launcher_format_log_entry (plain ? plain : line, &level);
  if (!text)
    return NULL;

  *to_stderr = level == NUVASHA_LOG_WARNING || level == NUVASHA_LOG_ERROR ||
               level == NUVASHA_LOG_FATAL;
  if (*to_stderr ? color_err : color_out)
    return style_message (text, level);
  return g_steal_pointer (&text);
}

static void
print_launch_error (const char *message)
{
  g_autofree char *styled = use_color (STDERR_FILENO)
    ? style_message (message, NUVASHA_LOG_ERROR) : NULL;
  g_printerr ("%s\n", styled ? styled : message);
}

static void
on_launch_output (NuvashaLauncher *launcher G_GNUC_UNUSED,
                  const char *line,
                  gboolean is_error G_GNUC_UNUSED,
                  gpointer user_data)
{
  HeadlessLaunchData *data = user_data;
  gboolean to_stderr;
  g_autofree char *text = cli_format_launch_line (line, data->color_out, data->color_err, &to_stderr);
  if (!text)
    return;

  cli_progress_finish (&data->progress);
  if (to_stderr)
    g_printerr ("%s\n", text);
  else
    g_print ("%s\n", text);
}

static void
finish_headless_session (HeadlessLaunchData *data, NuvashaLauncher *launcher,
                         NuvashaLauncherLaunchState state)
{
  cli_progress_finish (&data->progress);
  restore_instance_overrides (data);
  if ((data->launched || state == NUVASHALAUNCHER_LAUNCH_CRASHED) &&
      data->manager != NULL && data->instance != NULL)
    {
      guint64 elapsed = data->launched
        ? (guint64) ((g_get_monotonic_time () - data->play_start_us) / G_USEC_PER_SEC)
        : 0;
      nuvashalauncher_instance_manager_finish_session (
        data->manager, data->instance, elapsed,
        state == NUVASHALAUNCHER_LAUNCH_CRASHED, NULL);
    }
  /* Terminal failures are logged before the state signal. Quiet launches
   * skip the output subscription, so replay just that sanitized line. */
  gboolean failed = state != NUVASHALAUNCHER_LAUNCH_STOPPED;
  if (failed && data->quiet)
    {
      const char *line = nuvashalauncher_launcher_get_last_log_line (launcher);
      if (line)
        on_launch_output (launcher, line, TRUE, data);
      else
        print_launch_error (nuvashalauncher_launch_state_to_string (state));
    }
  data->exit_code = failed ? 1 : 0;
  data->finished = TRUE;
  g_main_loop_quit (data->loop);
}

static void
on_launch_state (NuvashaLauncher *launcher,
                 NuvashaLauncherLaunchState state,
                 const char *detail G_GNUC_UNUSED,
                 gpointer user_data)
{
  HeadlessLaunchData *data = user_data;

  switch (state)
    {
    case NUVASHALAUNCHER_LAUNCH_RUNNING:
      cli_progress_finish (&data->progress);
      if (!data->launched)
        {
          data->launched = TRUE;
          data->play_start_us = g_get_monotonic_time ();
          restore_instance_overrides (data);
          if (data->manager != NULL && data->instance != NULL)
            nuvashalauncher_instance_manager_record_launch (
              data->manager, data->instance, NULL);
        }
      break;
    case NUVASHALAUNCHER_LAUNCH_STOPPED:
    case NUVASHALAUNCHER_LAUNCH_CRASHED:
    case NUVASHALAUNCHER_LAUNCH_FAILED:
    case NUVASHALAUNCHER_LAUNCH_NEEDS_SIGN_IN:
      finish_headless_session (data, launcher, state);
      break;
    case NUVASHALAUNCHER_LAUNCH_DOWNLOADING:
      if (!data->quiet)
        {
          const char *stage = NULL;
          double fraction = nuvashalauncher_launcher_get_download_progress (launcher, &stage);
          const char *label = g_strcmp0 (stage, "assets") == 0 ? "Downloading assets" :
                              g_strcmp0 (stage, "dependencies") == 0 ? "Downloading dependencies" :
                              g_strcmp0 (stage, "installing the loader") == 0 ? "Installing loader" :
                              "Downloading";
          cli_progress_update (&data->progress, label, fraction);
        }
      break;
    default:
      if (!data->quiet)
        cli_progress_update (&data->progress,
                             nuvashalauncher_launch_state_to_string (state),
                             -1.0);
      break;
    }
}

static gboolean
configure_headless_launch (NuvashaLauncher *launcher, const char *account_key,
                           gboolean offline, const char *offline_username,
                           const char *world_name, const char *server_address, GError **error)
{
  if (offline || offline_username != NULL)
    {
      g_autofree char *trimmed = g_strdup (offline_username);
      if (trimmed != NULL)
        g_strstrip (trimmed);
      const char *uname = (trimmed != NULL && trimmed[0] != '\0')
        ? trimmed : NUVASHALAUNCHER_LAUNCH_OFFLINE_NAME;
      nuvashalauncher_launcher_set_offline_username (launcher, uname);
    }
  else if (account_key != NULL &&
           !nuvashalauncher_launcher_set_account (launcher, account_key, error))
    return FALSE;
  if (world_name != NULL || server_address != NULL)
    nuvashalauncher_launcher_set_quick_play (launcher, world_name, server_address);
  return TRUE;
}

int
cli_launch_headless (const char *key,
                 const char *account_key,
                 gboolean offline,
                 const char *offline_username,
                 const char *world_name,
                 const char *server_address,
                 int ram_mib,
                 int min_ram_mib,
                 const char *jvm_args,
                 gboolean quiet)
{
  g_autoptr (NuvashaLauncherContext) ctx = nuvashalauncher_context_new ();
  NuvashaLauncherInstanceManager *manager = nuvashalauncher_context_get_instances (ctx);
  NuvashaLauncherSettings *settings = nuvashalauncher_context_get_settings (ctx);
  NuvashaLauncherAccounts *accounts = nuvashalauncher_context_get_accounts (ctx);
  g_autoptr (GError) error = NULL;

  if (!nuvashalauncher_instance_manager_load (manager, &error))
    {
      print_launch_error (nuvashalauncher_error_message (error));
      return 1;
    }

  NuvashaLauncherInstance *instance =
    nuvashalauncher_instance_manager_find (manager, key, &error);
  if (instance == NULL)
    {
      print_launch_error (nuvashalauncher_error_message (error));
      return 1;
    }

  g_autoptr (GError) accounts_error = NULL;
  if (!nuvashalauncher_accounts_load_sync (accounts, &accounts_error))
    {
      print_launch_error (nuvashalauncher_error_message (accounts_error));
      return 1;
    }

  guint orig_ram_mib = 0;
  guint orig_min_ram_mib = 0;
  g_autofree char *orig_jvm_args = NULL;
  gboolean overrides_applied = (ram_mib > 0 || min_ram_mib > 0 || jvm_args != NULL);
  if (overrides_applied)
    {
      g_object_get (instance,
                    "memory-mib", &orig_ram_mib,
                    "min-memory-mib", &orig_min_ram_mib,
                    "jvm-args", &orig_jvm_args,
                    NULL);
      if (ram_mib > 0)
        g_object_set (instance, "memory-mib", (guint) ram_mib, NULL);
      if (min_ram_mib > 0)
        g_object_set (instance, "min-memory-mib", (guint) min_ram_mib, NULL);
      if (jvm_args != NULL)
        g_object_set (instance, "jvm-args", jvm_args, NULL);
    }

  g_autoptr (NuvashaLauncher) launcher =
    nuvashalauncher_launcher_new (instance, settings, accounts);
  if (min_ram_mib == 0)
    nuvashalauncher_launcher_disable_min_heap (launcher);

  if (!configure_headless_launch (launcher, account_key, offline, offline_username,
                                  world_name, server_address, &error))
    {
      print_launch_error (nuvashalauncher_error_message (error));
      return 1;
    }

  g_autoptr (GMainLoop) loop = g_main_loop_new (NULL, FALSE);
  HeadlessLaunchData data = {
    .loop = loop,
    .manager = manager,
    .instance = instance,
    .overrides_applied = overrides_applied,
    .orig_ram_mib = orig_ram_mib,
    .orig_min_ram_mib = orig_min_ram_mib,
    .orig_jvm_args = orig_jvm_args,
    .quiet = quiet,
    .exit_code = 1,
    .color_out = use_color (STDOUT_FILENO),
    .color_err = use_color (STDERR_FILENO)
  };
  cli_progress_init (&data.progress);
  LaunchSignalWatch sigint_watch = { launcher, 0, SIGINT, 0 };
  LaunchSignalWatch sigterm_watch = { launcher, 0, SIGTERM, 0 };
  sigint_watch.source_id = g_unix_signal_add (SIGINT, on_launch_signal, &sigint_watch);
  sigterm_watch.source_id = g_unix_signal_add (SIGTERM, on_launch_signal, &sigterm_watch);
  g_signal_connect (launcher, "state", G_CALLBACK (on_launch_state), &data);
  if (!quiet)
    g_signal_connect (launcher, "output", G_CALLBACK (on_launch_output), &data);

  nuvashalauncher_launcher_start (launcher);
  if (!data.finished)
    g_main_loop_run (loop);
  if (!nuvashalauncher_accounts_flush_sync (accounts, &accounts_error))
    g_printerr ("warning: %s\n", nuvashalauncher_error_message (accounts_error));
  int sig = sigint_watch.received_signal != 0
              ? sigint_watch.received_signal
              : sigterm_watch.received_signal;
  g_clear_handle_id (&sigint_watch.source_id, g_source_remove);
  g_clear_handle_id (&sigterm_watch.source_id, g_source_remove);
  return sig != 0 ? 128 + sig : data.exit_code;
}
