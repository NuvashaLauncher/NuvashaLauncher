/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "cli-private.h"
#include "download/cache.h"
#include "util/context.h"
#include "util/errors.h"
#include "instance/instance-manager.h"
#include "modpack/modpack.h"

#include <glib-unix.h>
#include <signal.h>


int
cli_change_account (const char *key, gboolean remove)
{
  g_autoptr (NuvashaLauncherContext) ctx = nuvashalauncher_context_new ();
  NuvashaLauncherAccounts *accounts = nuvashalauncher_context_get_accounts (ctx);
  g_autoptr (GError) error = NULL;
  if (!nuvashalauncher_accounts_load_sync (accounts, &error))
    {
      g_printerr ("%s\n", nuvashalauncher_error_message (error));
      return 1;
    }
  NuvashaLauncherAccount *account = cli_find_account (accounts, key);

  if (account == NULL)
    {
      g_printerr ("no account matches \"%s\"\n", key);
      return 1;
    }

  if (remove ? !nuvashalauncher_accounts_remove (accounts, account->id, &error)
             : !nuvashalauncher_accounts_set_active (accounts, account->id, &error))
    {
      g_printerr ("%s\n", nuvashalauncher_error_message (error));
      return 1;
    }
  if (!nuvashalauncher_accounts_flush_sync (accounts, &error))
    {
      g_printerr ("%s\n", nuvashalauncher_error_message (error));
      return 1;
    }
  return 0;
}

int
cli_add_offline_account (const char *name)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherAccount) account =
    nuvashalauncher_account_new_offline (name, &error);
  if (account == NULL)
    {
      g_printerr ("%s\n", nuvashalauncher_error_message (error));
      return 1;
    }

  g_autoptr (NuvashaLauncherContext) ctx = nuvashalauncher_context_new ();
  NuvashaLauncherAccounts *accounts = nuvashalauncher_context_get_accounts (ctx);
  g_autoptr (GError) load_error = NULL;
  if (!nuvashalauncher_accounts_load_sync (accounts, &load_error))
    {
      g_printerr ("%s\n", nuvashalauncher_error_message (load_error));
      return 1;
    }
  if (!nuvashalauncher_accounts_has_microsoft (accounts))
    {
      g_printerr ("Add a Microsoft account first to create offline accounts.\n");
      return 1;
    }
  if (!nuvashalauncher_accounts_add (accounts, account, &error))
    {
      g_printerr ("%s\n", nuvashalauncher_error_message (error));
      return 1;
    }
  if (!nuvashalauncher_accounts_flush_sync (accounts, &error))
    {
      g_printerr ("%s\n", nuvashalauncher_error_message (error));
      return 1;
    }

  g_print ("%s  %s\n", account->uuid, account->name);
  return 0;
}

int
cli_create_instance (const char *name, const char *mc_version,
                 const char *loader_name, const char *loader_version,
                 gboolean json_output)
{
  NuvashaLauncherLoader loader = NUVASHALAUNCHER_LOADER_VANILLA;
  if (loader_name != NULL &&
      !nuvashalauncher_loader_from_string (loader_name, &loader))
    {
      g_printerr ("unknown loader \"%s\" (expected vanilla, fabric, forge, neoforge, or quilt)\n",
                  loader_name);
      return 2;
    }

  g_autoptr (NuvashaLauncherContext) ctx = nuvashalauncher_context_new ();
  NuvashaLauncherInstanceManager *manager = nuvashalauncher_context_get_instances (ctx);
  g_autoptr (GError) error = NULL;

  if (!nuvashalauncher_instance_manager_load (manager, &error))
    {
      g_printerr ("%s\n", nuvashalauncher_error_message (error));
      return 1;
    }

  g_autoptr (NuvashaLauncherInstance) instance =
    nuvashalauncher_instance_manager_create (manager, name, NULL, mc_version,
                                             loader, loader_version, &error);
  if (instance == NULL)
    {
      g_printerr ("%s\n", nuvashalauncher_error_message (error));
      return 1;
    }

  g_autofree char *created_name = NULL;
  g_object_get (instance, "name", &created_name, NULL);
  const char *id = nuvashalauncher_instance_get_id (instance);
  if (json_output)
    {
      g_autoptr (JsonBuilder) builder = json_builder_new ();
      json_builder_begin_object (builder);
      json_builder_set_member_name (builder, "id");
      json_builder_add_string_value (builder, id != NULL ? id : "");
      json_builder_set_member_name (builder, "name");
      json_builder_add_string_value (builder, created_name != NULL ? created_name : "");
      json_builder_end_object (builder);
      cli_print_json_builder (builder);
    }
  else
    {
      g_print ("%s  %s\n", id != NULL ? id : "", created_name != NULL ? created_name : "");
    }
  return 0;
}

typedef struct {
  GMainLoop *loop;
  gpointer object;
  gboolean success;
} AsyncOpData;

static void
finish_delete (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer user_data)
{
  AsyncOpData *data = user_data;
  g_autoptr (GError) error = NULL;
  data->success = nuvashalauncher_instance_manager_delete_finish (
    NUVASHALAUNCHER_INSTANCE_MANAGER (data->object), result, &error);
  if (error != NULL)
    g_printerr ("%s\n", nuvashalauncher_error_message (error));
  g_main_loop_quit (data->loop);
}

int
cli_remove_instance (const char *key, gboolean keep_files)
{
  g_autoptr (NuvashaLauncherContext) ctx = nuvashalauncher_context_new ();
  NuvashaLauncherInstanceManager *manager = nuvashalauncher_context_get_instances (ctx);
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

  GMainLoop *loop = g_main_loop_new (NULL, FALSE);
  AsyncOpData data = { loop, manager, FALSE };
  NuvashaLauncherTaskScope *scope =
    nuvashalauncher_instance_manager_delete_async (manager, instance, !keep_files,
                                                   finish_delete, &data);
  g_main_loop_run (loop);
  if (scope != NULL)
    nuvashalauncher_task_scope_unref (scope);
  g_main_loop_unref (loop);
  return data.success ? 0 : 1;
}

static void
on_export_progress (guint64 done, guint64 total,
                    const char *detail G_GNUC_UNUSED,
                    gpointer user_data)
{
  CliProgressBar *bar = user_data;
  double fraction = total > 0 ? (double) done / (double) total : -1.0;

  cli_progress_update (bar, "Exporting instance", fraction);
}

static void
finish_export (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer user_data)
{
  AsyncOpData *data = user_data;
  g_autoptr (GError) error = NULL;
  data->success = nuvashalauncher_modpack_export_finish (result, &error);
  if (error != NULL)
    g_printerr ("%s\n", nuvashalauncher_error_message (error));
  g_main_loop_quit (data->loop);
}

int
cli_export_instance (const char *key, const char *output_path)
{
  g_autoptr (NuvashaLauncherContext) ctx = nuvashalauncher_context_new ();
  NuvashaLauncherInstanceManager *manager = nuvashalauncher_context_get_instances (ctx);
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

  g_autofree char *resolved_path = NULL;
  g_autofree char *name = NULL;
  g_object_get (instance, "name", &name, NULL);
  const char *id = nuvashalauncher_instance_get_id (instance);
  g_autofree char *base = g_strdup (name != NULL && *name != '\0' ? name : id);
  g_strdelimit (base, "/\\", '_');
  g_autofree char *filename = g_strdup_printf ("%s.mrpack", base);

  if (output_path == NULL || *output_path == '\0')
    {
      resolved_path = g_canonicalize_filename (filename, NULL);
    }
  else
    {
      resolved_path = g_canonicalize_filename (output_path, NULL);
      if (g_file_test (resolved_path, G_FILE_TEST_IS_DIR))
        {
          g_autofree char *joined = g_build_filename (resolved_path, filename, NULL);
          g_free (resolved_path);
          resolved_path = g_steal_pointer (&joined);
        }
    }

  GMainLoop *loop = g_main_loop_new (NULL, FALSE);
  AsyncOpData data = { loop, NULL, FALSE };
  CliProgressBar progress;
  cli_progress_init (&progress);
  NuvashaLauncherTaskScope *scope =
    nuvashalauncher_modpack_export_async (instance, resolved_path, NULL, NULL, NULL,
                                          FALSE, on_export_progress, &progress,
                                          finish_export, &data);
  CliSignalWatch sigint_watch = { &scope, 0, SIGINT, 0 };
  CliSignalWatch sigterm_watch = { &scope, 0, SIGTERM, 0 };
  if (scope != NULL)
    {
      sigint_watch.source_id = g_unix_signal_add (SIGINT, cli_on_scope_signal, &sigint_watch);
      sigterm_watch.source_id = g_unix_signal_add (SIGTERM, cli_on_scope_signal, &sigterm_watch);
      g_main_loop_run (loop);
      g_clear_handle_id (&sigint_watch.source_id, g_source_remove);
      g_clear_handle_id (&sigterm_watch.source_id, g_source_remove);
      nuvashalauncher_task_scope_unref (scope);
    }
  cli_progress_finish (&progress);
  g_main_loop_unref (loop);
  int sig = sigint_watch.received_signal != 0
              ? sigint_watch.received_signal
              : sigterm_watch.received_signal;
  return sig != 0 ? 128 + sig : (data.success ? 0 : 1);
}

static void
finish_clear_cache (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer user_data)
{
  AsyncOpData *data = user_data;
  g_autoptr (GError) error = NULL;
  data->success = g_task_propagate_boolean (G_TASK (result), &error);
  if (error != NULL)
    g_printerr ("%s\n", nuvashalauncher_error_message (error));
  g_main_loop_quit (data->loop);
}

int
cli_clear_cache (void)
{
  GMainLoop *loop = g_main_loop_new (NULL, FALSE);
  AsyncOpData data = { loop, NULL, FALSE };
  NuvashaLauncherTaskScope *scope =
    nuvashalauncher_cache_clear_all_async (finish_clear_cache, &data);
  g_main_loop_run (loop);
  if (scope != NULL)
    nuvashalauncher_task_scope_unref (scope);
  g_main_loop_unref (loop);
  return data.success ? 0 : 1;
}
