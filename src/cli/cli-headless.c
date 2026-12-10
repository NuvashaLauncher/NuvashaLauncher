/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "cli-private.h"
#include "accounts/auth-microsoft.h"
#include "download/download.h"
#include "util/errors.h"
#include "instance/instance-manager.h"
#include "java/java-download.h"
#include "launcher/launcher.h"
#include "modpack/modpack.h"
#include "util/context.h"
#include "util/settings.h"

#include <glib-unix.h>
#include <signal.h>
#include <stdio.h>

typedef struct {
  GMainLoop *loop;
  NuvashaLauncherTaskScope *scope;
  NuvashaLauncherDeviceCode *code;
  int exit_code;
} SignInData;

static void
on_cli_sign_in_ready (GObject *source G_GNUC_UNUSED,
                      GAsyncResult *result,
                      gpointer user_data)
{
  SignInData *data = user_data;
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

  g_print ("Open %s and enter code: %s\n",
           code->verification_uri != NULL ? code->verification_uri : "https://www.microsoft.com/link",
           code->user_code != NULL ? code->user_code : "");
  g_print ("Waiting for sign-in...\n");
  fflush (stdout);

  data->scope = nuvashalauncher_auth_sign_in_async (code, on_cli_sign_in_ready, data);
}

int
cli_sign_in_microsoft (void)
{
  GMainLoop *loop = g_main_loop_new (NULL, FALSE);
  SignInData data = { loop, NULL, NULL, 1 };
  CliSignalWatch sigint_watch = { &data.scope, 0, SIGINT, 0 };
  CliSignalWatch sigterm_watch = { &data.scope, 0, SIGTERM, 0 };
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
  g_main_loop_unref (loop);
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
    label = "Extracting Java";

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
      g_printerr ("no Eclipse Temurin release found for Java %d (available: %s)\n",
                  data->major, avail->len > 0 ? avail->str : "none");
      data->exit_code = 1;
      g_main_loop_quit (data->loop);
      return;
    }

  g_printerr ("Downloading Eclipse Temurin %s...\n",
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
  GMainLoop *loop = g_main_loop_new (NULL, FALSE);
  DownloadJavaData data = { loop, service, NULL, NULL, { 0 }, (int) parsed, 1 };
  cli_progress_init (&data.progress);
  CliSignalWatch sigint_watch = { &data.scope, 0, SIGINT, 0 };
  CliSignalWatch sigterm_watch = { &data.scope, 0, SIGTERM, 0 };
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
  g_main_loop_unref (loop);
  nuvashalauncher_download_service_free (service);
  return sig != 0 ? 128 + sig : data.exit_code;
}

typedef struct {
  GMainLoop *loop;
  NuvashaLauncher *launcher;
  CliProgressBar progress;
  gboolean finished;
  int exit_code;
} HeadlessLaunchData;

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

static char *
format_cli_log_line (const char *line, gboolean *out_is_error)
{
  g_autofree char *formatted = NULL;
  const char *body = NULL;
  gboolean is_error = out_is_error != NULL ? *out_is_error : FALSE;
  gboolean has_timestamp = FALSE;

  if (line == NULL)
    return NULL;

  formatted = g_strdup (line);

  if (strlen (line) >= 10 && line[2] == ':' && line[5] == ':' &&
      line[8] == ' ' && line[9] == '[')
    {
      const char *tag_start = line + 9;
      const char *tag_end = strchr (tag_start, ']');

      if (tag_end != NULL && tag_end[1] == ' ')
        {
          body = tag_end + 2;

          if (g_str_has_prefix (tag_start, "[stdout]") ||
              g_str_has_prefix (tag_start, "[state]"))
            {
              g_free (g_steal_pointer (&formatted));
              formatted = g_strdup_printf ("%.8s %s", line, body);
            }
          else if (g_str_has_prefix (tag_start, "[stderr]"))
            {
              g_free (g_steal_pointer (&formatted));
              formatted = g_strdup_printf ("%.8s [error] %s", line, body);
              is_error = TRUE;
            }
        }
    }

  body = formatted;
  has_timestamp = strlen (formatted) >= 9 && formatted[2] == ':' &&
                  formatted[5] == ':' && formatted[8] == ' ';
  if (has_timestamp)
    body = formatted + 9;
  while (*body == ' ' || *body == '\t')
    body++;

  if (g_str_has_prefix (body, "<log4j:Event ") ||
      g_str_equal (body, "</log4j:Event>") ||
      g_str_equal (body, "</log4j:Message>"))
    return NULL;

  if (g_str_has_prefix (body, "<log4j:Message><![CDATA["))
    body += strlen ("<log4j:Message><![CDATA[");

  const char *suffix = strstr (body, "]]></log4j:Message>");
  if (suffix != NULL)
    {
      char *xml_line = has_timestamp
                         ? g_strdup_printf ("%.8s %.*s", formatted,
                                            (int) (suffix - body), body)
                         : g_strndup (body, (gsize) (suffix - body));
      if (!is_error &&
          (strstr (xml_line, "[error]") != NULL ||
           strstr (xml_line, "/ERROR]") != NULL ||
           strstr (xml_line, "[STDERR]") != NULL))
        is_error = TRUE;
      if (out_is_error != NULL)
        *out_is_error = is_error;
      return xml_line;
    }

  if (out_is_error != NULL)
    *out_is_error = is_error;
  return g_steal_pointer (&formatted);
}

static void
on_launch_output (NuvashaLauncher *launcher G_GNUC_UNUSED,
                  const char *line,
                  gboolean is_error,
                  gpointer user_data)
{
  HeadlessLaunchData *data = user_data;
  gboolean formatted_error = is_error;
  g_autofree char *clean = format_cli_log_line (line, &formatted_error);

  if (clean == NULL)
    return;

  if (data != NULL)
    cli_progress_finish (&data->progress);

  if (formatted_error)
    g_printerr ("%s\n", clean);
  else
    g_print ("%s\n", clean);
}

static void
on_launch_state (NuvashaLauncher *launcher,
                 NuvashaLauncherLaunchState state,
                 const char *detail,
                 gpointer user_data)
{
  HeadlessLaunchData *data = user_data;

  switch (state)
    {
    case NUVASHALAUNCHER_LAUNCH_RUNNING:
      cli_progress_finish (&data->progress);
      break;
    case NUVASHALAUNCHER_LAUNCH_STOPPED:
      cli_progress_finish (&data->progress);
      data->exit_code = 0;
      data->finished = TRUE;
      g_main_loop_quit (data->loop);
      break;
    case NUVASHALAUNCHER_LAUNCH_CRASHED:
    case NUVASHALAUNCHER_LAUNCH_FAILED:
    case NUVASHALAUNCHER_LAUNCH_NEEDS_SIGN_IN:
      cli_progress_finish (&data->progress);
      if (detail != NULL && *detail != '\0')
        g_printerr ("%s\n", detail);
      else
        g_printerr ("%s\n", nuvashalauncher_launch_state_to_string (state));
      data->exit_code = 1;
      data->finished = TRUE;
      g_main_loop_quit (data->loop);
      break;
    default:
      (void) launcher;
      cli_progress_update (&data->progress,
                           (detail != NULL && *detail != '\0')
                             ? detail
                             : nuvashalauncher_launch_state_to_string (state),
                           -1.0);
      break;
    }
}

int
cli_launch_headless (const char *key,
                 const char *account_key,
                 const char *world_name,
                 const char *server_address,
                 int ram_mib,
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
      g_printerr ("%s\n", nuvashalauncher_error_message (error));
      return 1;
    }

  NuvashaLauncherInstance *instance =
    nuvashalauncher_instance_manager_find (manager, key, &error);
  if (instance == NULL)
    {
      g_printerr ("%s\n", nuvashalauncher_error_message (error));
      return 1;
    }

  g_autoptr (GError) accounts_error = NULL;
  if (!nuvashalauncher_accounts_load_sync (accounts, &accounts_error))
    {
      g_printerr ("%s\n", nuvashalauncher_error_message (accounts_error));
      return 1;
    }
  if (ram_mib > 0)
    g_object_set (instance, "memory-mib", (guint) ram_mib, NULL);
  if (jvm_args != NULL)
    g_object_set (instance, "jvm-args", jvm_args, NULL);

  g_autoptr (NuvashaLauncher) launcher =
    nuvashalauncher_launcher_new (instance, settings, accounts);

  if (account_key != NULL &&
      !nuvashalauncher_launcher_set_account (launcher, account_key, &error))
    {
      g_printerr ("%s\n", nuvashalauncher_error_message (error));
      return 1;
    }

  if (world_name != NULL || server_address != NULL)
    nuvashalauncher_launcher_set_quick_play (launcher, world_name, server_address);

  GMainLoop *loop = g_main_loop_new (NULL, FALSE);
  HeadlessLaunchData data = { loop, launcher, { 0 }, FALSE, 1 };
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
  g_main_loop_unref (loop);
  return sig != 0 ? 128 + sig : data.exit_code;
}
