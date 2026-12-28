/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "cli-private.h"
#include "download/cache.h"
#include "app/context.h"
#include "app/desktop-shortcut.h"
#include "app/errors.h"
#include "instance/instance-manager.h"
#include "launcher/launcher.h"
#include "modpack/modpack.h"
#include "modpack/modpack-curseforge.h"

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

void
cli_print_instance (NuvashaLauncherInstance *instance, gboolean json_output)
{
  g_autofree char *name = NULL;
  g_object_get (instance, "name", &name, NULL);
  const char *id = nuvashalauncher_instance_get_id (instance);

  if (json_output)
    {
      g_autoptr (JsonBuilder) builder = json_builder_new ();
      json_builder_begin_object (builder);
      json_builder_set_member_name (builder, "id");
      json_builder_add_string_value (builder, id != NULL ? id : "");
      json_builder_set_member_name (builder, "name");
      json_builder_add_string_value (builder, name != NULL ? name : "");
      json_builder_end_object (builder);
      cli_print_json_builder (builder);
    }
  else
    {
      g_print ("%s  %s\n", id != NULL ? id : "", name != NULL ? name : "");
    }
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
      g_printerr ("unknown loader \"%s\" (expected vanilla, fabric, forge, neoforge, quilt, or custom)\n",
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

  cli_print_instance (instance, json_output);
  return 0;
}

typedef struct {
  GMainLoop *loop;
  gboolean success;
  NuvashaLauncherInstance *instance;
  gboolean (*export_finish) (GAsyncResult *, GError **);
} AsyncOpData;

static void
finish_duplicate (GObject *source, GAsyncResult *result, gpointer user_data)
{
  AsyncOpData *data = user_data;
  g_autoptr (GError) error = NULL;
  data->instance = nuvashalauncher_instance_manager_duplicate_finish (
    NUVASHALAUNCHER_INSTANCE_MANAGER (source), result, &error);
  data->success = (data->instance != NULL);
  if (error != NULL)
    g_printerr ("%s\n", nuvashalauncher_error_message (error));
  g_main_loop_quit (data->loop);
}

NuvashaLauncherInstance *
cli_load_instance (NuvashaLauncherContext *ctx, const char *key)
{
  NuvashaLauncherInstanceManager *manager = nuvashalauncher_context_get_instances (ctx);
  g_autoptr (GError) error = NULL;
  NuvashaLauncherInstance *instance = NULL;

  if (nuvashalauncher_instance_manager_load (manager, &error))
    instance = nuvashalauncher_instance_manager_find (manager, key, &error);
  if (instance == NULL)
    g_printerr ("%s\n", nuvashalauncher_error_message (error));
  return instance;
}

int
cli_duplicate_instance (const char *key, const char *new_name, gboolean json_output)
{
  g_autoptr (NuvashaLauncherContext) ctx = nuvashalauncher_context_new ();
  NuvashaLauncherInstance *instance = cli_load_instance (ctx, key);
  if (instance == NULL)
    return 1;

  g_autoptr (GMainLoop) loop = g_main_loop_new (NULL, FALSE);
  AsyncOpData data = { .loop = loop };
  NuvashaLauncherTaskScope *scope =
    nuvashalauncher_instance_manager_duplicate_with_options_async (
      nuvashalauncher_context_get_instances (ctx), instance, new_name, NUVASHALAUNCHER_DUPLICATE_ALL,
      finish_duplicate, &data);
  int sig = cli_run_scope_loop (loop, &scope);

  if (sig != 0 || data.instance == NULL)
    {
      g_clear_object (&data.instance);
      return sig != 0 ? 128 + sig : 1;
    }

  cli_print_instance (data.instance, json_output);
  g_object_unref (data.instance);
  return 0;
}

int
cli_create_shortcut (const char *key,
                     const char *shortcut_name,
                     const char *world_name,
                     const char *server_address,
                     gboolean offline,
                     const char *offline_username,
                     gboolean json_output)
{
  g_autoptr (NuvashaLauncherContext) ctx = nuvashalauncher_context_new ();
  NuvashaLauncherInstance *instance = cli_load_instance (ctx, key);
  if (instance == NULL)
    return 1;

  g_autofree char *uname = NULL;
  if (offline || offline_username != NULL)
    {
      g_autofree char *trimmed = offline_username != NULL ? g_strdup (offline_username) : NULL;
      if (trimmed != NULL)
        g_strstrip (trimmed);
      uname = g_strdup ((trimmed != NULL && trimmed[0] != '\0')
                          ? trimmed : NUVASHALAUNCHER_LAUNCH_OFFLINE_NAME);
    }

  g_autofree char *out_path = NULL;
  g_autoptr (GError) error = NULL;
  if (!nuvashalauncher_desktop_shortcut_create (instance, shortcut_name,
                                                world_name, server_address,
                                                uname, &out_path, &error))
    {
      g_printerr ("%s\n", nuvashalauncher_error_message (error));
      return 1;
    }

  if (json_output)
    {
      g_autoptr (JsonBuilder) builder = json_builder_new ();
      json_builder_begin_object (builder);
      json_builder_set_member_name (builder, "path");
      json_builder_add_string_value (builder, out_path != NULL ? out_path : "");
      json_builder_end_object (builder);
      cli_print_json_builder (builder);
    }
  else
    {
      g_print ("%s\n", out_path != NULL ? out_path : "");
    }
  return 0;
}

static void
finish_delete (GObject *source, GAsyncResult *result, gpointer user_data)
{
  AsyncOpData *data = user_data;
  g_autoptr (GError) error = NULL;
  data->success = nuvashalauncher_instance_manager_delete_finish (
    NUVASHALAUNCHER_INSTANCE_MANAGER (source), result, &error);
  if (error != NULL)
    g_printerr ("%s\n", nuvashalauncher_error_message (error));
  g_main_loop_quit (data->loop);
}

int
cli_remove_instance (const char *key, gboolean keep_files)
{
  g_autoptr (NuvashaLauncherContext) ctx = nuvashalauncher_context_new ();
  NuvashaLauncherInstance *instance = cli_load_instance (ctx, key);
  if (instance == NULL)
    return 1;

  g_autoptr (GMainLoop) loop = g_main_loop_new (NULL, FALSE);
  AsyncOpData data = { .loop = loop };
  NuvashaLauncherTaskScope *scope =
    nuvashalauncher_instance_manager_delete_async (
      nuvashalauncher_context_get_instances (ctx), instance, !keep_files, finish_delete, &data);
  int sig = cli_run_scope_loop (loop, &scope);
  return sig != 0 ? 128 + sig : (data.success ? 0 : 1);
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
  data->success = data->export_finish (result, &error);
  if (error != NULL)
    g_printerr ("%s\n", nuvashalauncher_error_message (error));
  g_main_loop_quit (data->loop);
}

int
cli_export_instance (const char *key, const char *output_path, const char *format)
{
  g_autoptr (NuvashaLauncherContext) ctx = nuvashalauncher_context_new ();
  NuvashaLauncherInstance *instance = cli_load_instance (ctx, key);
  if (instance == NULL)
    return 1;

  g_autofree char *resolved_path = NULL;
  g_autofree char *name = NULL;
  g_object_get (instance, "name", &name, NULL);
  const char *id = nuvashalauncher_instance_get_id (instance);
  g_autofree char *base = g_strdup (name != NULL && *name != '\0' ? name : id);
  g_strdelimit (base, "/\\", '_');
  gboolean as_zip = format != NULL && g_ascii_strcasecmp (format, "zip") == 0;
  g_autofree char *filename = g_strdup_printf (as_zip ? "%s.zip" : "%s.mrpack", base);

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

  g_autoptr (GMainLoop) loop = g_main_loop_new (NULL, FALSE);
  AsyncOpData data = {
    .loop = loop,
    .export_finish = as_zip ? nuvashalauncher_cf_modpack_export_finish
                            : nuvashalauncher_modpack_export_finish
  };
  CliProgressBar progress;
  cli_progress_init (&progress);
  cli_progress_update (&progress, "Exporting instance", -1.0);
  NuvashaLauncherTaskScope *scope = as_zip
    ? nuvashalauncher_cf_modpack_export_async (instance, resolved_path, NULL, NULL, NULL,
                                              NULL, NULL, finish_export, &data)
    : nuvashalauncher_modpack_export_async (instance, resolved_path, NULL, NULL, NULL,
                                           FALSE, on_export_progress, &progress,
                                           finish_export, &data);
  int sig = cli_run_scope_loop (loop, &scope);
  cli_progress_finish (&progress);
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
  g_autoptr (GMainLoop) loop = g_main_loop_new (NULL, FALSE);
  AsyncOpData data = { .loop = loop };
  NuvashaLauncherTaskScope *scope =
    nuvashalauncher_cache_clear_all_async (finish_clear_cache, &data);
  int sig = cli_run_scope_loop (loop, &scope);
  return sig != 0 ? 128 + sig : (data.success ? 0 : 1);
}
