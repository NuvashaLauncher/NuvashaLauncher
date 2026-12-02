/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "cli-private.h"
#include "auth-microsoft.h"
#include "download.h"
#include "errors.h"
#include "instance-manager.h"
#include "java-download.h"
#include "launcher.h"
#include "modpack.h"
#include "settings.h"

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

  g_autoptr (NuvashaLauncherAccounts) accounts = nuvashalauncher_accounts_new ();
  g_autoptr (GError) load_error = NULL;
  if (!nuvashalauncher_accounts_load_sync (accounts, &load_error))
    g_printerr ("warning: %s\n", nuvashalauncher_error_message (load_error));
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
  CliSignalWatch sigint_watch = { &data.scope, 0 };
  CliSignalWatch sigterm_watch = { &data.scope, 0 };
  sigint_watch.source_id = g_unix_signal_add (SIGINT, cli_on_scope_signal, &sigint_watch);
  sigterm_watch.source_id = g_unix_signal_add (SIGTERM, cli_on_scope_signal, &sigterm_watch);

  data.scope = nuvashalauncher_auth_device_code_async (on_cli_device_code_ready, &data);
  g_main_loop_run (loop);

  g_clear_handle_id (&sigint_watch.source_id, g_source_remove);
  g_clear_handle_id (&sigterm_watch.source_id, g_source_remove);
  g_clear_pointer (&data.scope, nuvashalauncher_task_scope_unref);
  g_clear_pointer (&data.code, nuvashalauncher_device_code_free);
  g_main_loop_unref (loop);
  return data.exit_code;
}

typedef struct {
  GMainLoop *loop;
  NuvashaLauncherTaskScope *scope;
  NuvashaLauncherInstanceManager *manager;
  NuvashaLauncherModpack *modpack;
  int exit_code;
} ImportHeadlessData;

static void
on_cli_import_progress (guint files_done,
                        guint files_total,
                        const char *path,
                        gpointer user_data G_GNUC_UNUSED)
{
  if (files_total > 0)
    {
      g_print ("[%u/%u] %s\n", files_done, files_total, path != NULL ? path : "");
      fflush (stdout);
    }
}

static void
on_cli_import_install_ready (GObject *source G_GNUC_UNUSED,
                             GAsyncResult *result,
                             gpointer user_data)
{
  ImportHeadlessData *data = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherInstance) instance =
    nuvashalauncher_modpack_install_finish (result, &error);

  if (instance == NULL)
    {
      g_printerr ("%s\n", nuvashalauncher_error_message (error));
      data->exit_code = 1;
      g_main_loop_quit (data->loop);
      return;
    }

  g_autofree char *name = NULL;
  g_object_get (instance, "name", &name, NULL);
  g_print ("%s  %s\n",
           nuvashalauncher_instance_get_id (instance),
           name != NULL ? name : "");
  data->exit_code = 0;
  g_main_loop_quit (data->loop);
}

static void
on_cli_import_zip_ready (GObject *source G_GNUC_UNUSED,
                         GAsyncResult *result,
                         gpointer user_data)
{
  ImportHeadlessData *data = user_data;
  g_autoptr (GError) error = NULL;
  NuvashaLauncherModpack *modpack =
    nuvashalauncher_modpack_new_from_zip_finish (result, &error);

  if (modpack == NULL)
    {
      g_printerr ("%s\n", nuvashalauncher_error_message (error));
      data->exit_code = 1;
      g_main_loop_quit (data->loop);
      return;
    }

  if (!nuvashalauncher_modpack_resolve (modpack, &error))
    {
      g_printerr ("%s\n", nuvashalauncher_error_message (error));
      nuvashalauncher_modpack_free (modpack);
      data->exit_code = 1;
      g_main_loop_quit (data->loop);
      return;
    }

  g_clear_pointer (&data->scope, nuvashalauncher_task_scope_unref);
  data->modpack = modpack;
  data->scope = nuvashalauncher_modpack_install_async (
    modpack, data->manager,
    modpack->name != NULL && *modpack->name != '\0' ? modpack->name : "Imported Modpack",
    NULL, NULL, on_cli_import_progress, on_cli_import_install_ready, data);
}

int
cli_import_modpack_headless (const char *zip_path)
{
  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (NULL);
  g_autoptr (GError) error = NULL;

  if (!nuvashalauncher_instance_manager_load (manager, &error))
    {
      g_printerr ("%s\n", nuvashalauncher_error_message (error));
      return 1;
    }

  GMainLoop *loop = g_main_loop_new (NULL, FALSE);
  ImportHeadlessData data = { loop, NULL, manager, NULL, 1 };
  CliSignalWatch sigint_watch = { &data.scope, 0 };
  CliSignalWatch sigterm_watch = { &data.scope, 0 };
  sigint_watch.source_id = g_unix_signal_add (SIGINT, cli_on_scope_signal, &sigint_watch);
  sigterm_watch.source_id = g_unix_signal_add (SIGTERM, cli_on_scope_signal, &sigterm_watch);

  data.scope = nuvashalauncher_modpack_new_from_zip_async (
    zip_path, on_cli_import_zip_ready, &data);
  g_main_loop_run (loop);

  g_clear_handle_id (&sigint_watch.source_id, g_source_remove);
  g_clear_handle_id (&sigterm_watch.source_id, g_source_remove);
  g_clear_pointer (&data.scope, nuvashalauncher_task_scope_unref);
  g_clear_pointer (&data.modpack, nuvashalauncher_modpack_free);
  g_main_loop_unref (loop);
  return data.exit_code;
}

typedef struct {
  GMainLoop *loop;
  NuvashaLauncherDownloadService *service;
  NuvashaLauncherTaskScope *scope;
  NuvashaLauncherJavaRelease *release;
  int major;
  int exit_code;
} DownloadJavaData;

static void
on_cli_java_download_install_ready (GObject *source G_GNUC_UNUSED,
                                    GAsyncResult *result,
                                    gpointer user_data)
{
  DownloadJavaData *data = user_data;
  g_autoptr (GError) error = NULL;
  g_autofree char *java_path =
    nuvashalauncher_java_download_install_finish (result, &error);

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

  g_print ("Downloading Eclipse Temurin %s...\n",
           data->release->version_display != NULL
             ? data->release->version_display
             : data->release->release_name);
  fflush (stdout);

  g_clear_pointer (&data->scope, nuvashalauncher_task_scope_unref);
  data->scope = nuvashalauncher_java_download_install_async (
    data->service, data->release, NULL, NULL, NULL, NULL,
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
  DownloadJavaData data = { loop, service, NULL, NULL, (int) parsed, 1 };
  CliSignalWatch sigint_watch = { &data.scope, 0 };
  CliSignalWatch sigterm_watch = { &data.scope, 0 };
  sigint_watch.source_id = g_unix_signal_add (SIGINT, cli_on_scope_signal, &sigint_watch);
  sigterm_watch.source_id = g_unix_signal_add (SIGTERM, cli_on_scope_signal, &sigterm_watch);

  data.scope = nuvashalauncher_java_download_list_async (
    service, NULL, on_cli_java_download_list_ready, &data);
  g_main_loop_run (loop);

  g_clear_handle_id (&sigint_watch.source_id, g_source_remove);
  g_clear_handle_id (&sigterm_watch.source_id, g_source_remove);
  g_clear_pointer (&data.scope, nuvashalauncher_task_scope_unref);
  g_clear_pointer (&data.release, nuvashalauncher_java_release_free);
  g_main_loop_unref (loop);
  nuvashalauncher_download_service_free (service);
  return data.exit_code;
}

typedef struct {
  GMainLoop *loop;
  NuvashaLauncher *launcher;
  int exit_code;
} HeadlessLaunchData;

typedef struct {
  NuvashaLauncher *launcher;
  guint source_id;
} LaunchSignalWatch;

static gboolean
on_launch_signal (gpointer user_data)
{
  LaunchSignalWatch *watch = user_data;

  if (watch != NULL)
    {
      watch->source_id = 0;
      if (watch->launcher != NULL)
        nuvashalauncher_launcher_stop (watch->launcher);
    }

  return G_SOURCE_REMOVE;
}

static void
on_launch_output (NuvashaLauncher *launcher G_GNUC_UNUSED,
                  const char *line,
                  gboolean is_stderr,
                  gpointer user_data G_GNUC_UNUSED)
{
  if (is_stderr)
    g_printerr ("%s\n", line);
  else
    g_print ("%s\n", line);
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
    case NUVASHALAUNCHER_LAUNCH_STOPPED:
      data->exit_code = 0;
      g_main_loop_quit (data->loop);
      break;
    case NUVASHALAUNCHER_LAUNCH_CRASHED:
    case NUVASHALAUNCHER_LAUNCH_FAILED:
    case NUVASHALAUNCHER_LAUNCH_NEEDS_SIGN_IN:
      if (detail != NULL && *detail != '\0')
        g_printerr ("%s\n", detail);
      else
        g_printerr ("%s\n", nuvashalauncher_launch_state_to_string (state));
      data->exit_code = 1;
      g_main_loop_quit (data->loop);
      break;
    default:
      (void) launcher;
      break;
    }
}

int
cli_launch_headless (const char *key,
                 const char *account_key,
                 const char *world_name,
                 const char *server_address)
{
  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (NULL);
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

  g_autoptr (NuvashaLauncherSettings) settings = nuvashalauncher_settings_new ();
  g_autoptr (NuvashaLauncherAccounts) accounts = nuvashalauncher_accounts_new ();
  g_autoptr (GError) accounts_error = NULL;
  if (!nuvashalauncher_accounts_load_sync (accounts, &accounts_error))
    {
      g_printerr ("warning: %s\n", nuvashalauncher_error_message (accounts_error));
      g_clear_error (&accounts_error);
    }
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
  HeadlessLaunchData data = { loop, launcher, 1 };
  LaunchSignalWatch sigint_watch = { launcher, 0 };
  LaunchSignalWatch sigterm_watch = { launcher, 0 };
  sigint_watch.source_id = g_unix_signal_add (SIGINT, on_launch_signal, &sigint_watch);
  sigterm_watch.source_id = g_unix_signal_add (SIGTERM, on_launch_signal, &sigterm_watch);
  g_signal_connect (launcher, "output", G_CALLBACK (on_launch_output), NULL);
  g_signal_connect (launcher, "state", G_CALLBACK (on_launch_state), &data);

  nuvashalauncher_launcher_start (launcher);
  g_main_loop_run (loop);
  if (!nuvashalauncher_accounts_flush_sync (accounts, &accounts_error))
    g_printerr ("warning: %s\n", nuvashalauncher_error_message (accounts_error));
  g_clear_handle_id (&sigint_watch.source_id, g_source_remove);
  g_clear_handle_id (&sigterm_watch.source_id, g_source_remove);
  g_main_loop_unref (loop);
  return data.exit_code;
}
