/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "cli-private.h"
#include "cache.h"
#include "errors.h"
#include "instance-manager.h"
#include "modpack.h"

#include <stdio.h>

int
cli_change_account (const char *key, gboolean remove)
{
  g_autoptr (NuvashaLauncherAccounts) accounts = nuvashalauncher_accounts_new ();
  g_autoptr (GError) error = NULL;
  if (!nuvashalauncher_accounts_load_sync (accounts, &error))
    {
      g_printerr ("warning: %s\n", nuvashalauncher_error_message (error));
      g_clear_error (&error);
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

  g_autoptr (NuvashaLauncherAccounts) accounts = nuvashalauncher_accounts_new ();
  g_autoptr (GError) load_error = NULL;
  if (!nuvashalauncher_accounts_load_sync (accounts, &load_error))
    g_printerr ("warning: %s\n", nuvashalauncher_error_message (load_error));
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
                 const char *loader_name, const char *loader_version)
{
  NuvashaLauncherLoader loader = NUVASHALAUNCHER_LOADER_VANILLA;
  if (loader_name != NULL &&
      !nuvashalauncher_loader_from_string (loader_name, &loader))
    {
      g_printerr ("unknown loader \"%s\" (expected vanilla, fabric, forge, neoforge, or quilt)\n",
                  loader_name);
      return 2;
    }

  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (NULL);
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
  g_print ("%s  %s\n",
           nuvashalauncher_instance_get_id (instance),
           created_name != NULL ? created_name : "");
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

  GMainLoop *loop = g_main_loop_new (NULL, FALSE);
  AsyncOpData data = { loop, NULL, FALSE };
  NuvashaLauncherTaskScope *scope =
    nuvashalauncher_modpack_export_async (instance, output_path, NULL, NULL, NULL,
                                          FALSE, NULL, NULL, finish_export, &data);
  g_main_loop_run (loop);
  if (scope != NULL)
    nuvashalauncher_task_scope_unref (scope);
  g_main_loop_unref (loop);
  return data.success ? 0 : 1;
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
