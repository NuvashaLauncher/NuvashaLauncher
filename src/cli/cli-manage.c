/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "cli-private.h"
#include "download/cache.h"
#include "util/context.h"
#include "util/desktop-shortcut.h"
#include "util/errors.h"
#include "instance/instance-manager.h"
#include "launcher/launcher.h"
#include "modpack/modpack.h"
#include "modpack/modpack-curseforge.h"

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
  NuvashaLauncherInstance *instance;
} AsyncOpData;

static void
finish_duplicate (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer user_data)
{
  AsyncOpData *data = user_data;
  g_autoptr (GError) error = NULL;
  data->instance = nuvashalauncher_instance_manager_duplicate_finish (
    NUVASHALAUNCHER_INSTANCE_MANAGER (data->object), result, &error);
  data->success = (data->instance != NULL);
  if (error != NULL)
    g_printerr ("%s\n", nuvashalauncher_error_message (error));
  g_main_loop_quit (data->loop);
}

int
cli_duplicate_instance (const char *key, const char *new_name, gboolean json_output)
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
  AsyncOpData data = { loop, manager, FALSE, NULL };
  NuvashaLauncherTaskScope *scope =
    nuvashalauncher_instance_manager_duplicate_with_options_async (
      manager, instance, new_name, NUVASHALAUNCHER_DUPLICATE_ALL,
      finish_duplicate, &data);
  int sig = scope != NULL ? cli_run_scope_loop (loop, &scope) : 0;
  g_clear_pointer (&scope, nuvashalauncher_task_scope_unref);
  g_main_loop_unref (loop);

  if (sig != 0 || data.instance == NULL)
    {
      g_clear_object (&data.instance);
      return sig != 0 ? 128 + sig : 1;
    }

  g_autofree char *created_name = NULL;
  g_object_get (data.instance, "name", &created_name, NULL);
  const char *id = nuvashalauncher_instance_get_id (data.instance);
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
                     gboolean desktop,
                     gboolean json_output)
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

  g_autofree char *uname = NULL;
  if (offline || offline_username != NULL)
    {
      g_autofree char *trimmed = offline_username != NULL ? g_strdup (offline_username) : NULL;
      if (trimmed != NULL)
        g_strstrip (trimmed);
      uname = g_strdup ((trimmed != NULL && trimmed[0] != '\0')
                          ? trimmed : NUVASHALAUNCHER_LAUNCH_OFFLINE_NAME);
    }

  NuvashaLauncherShortcutTarget targets = NUVASHALAUNCHER_SHORTCUT_APP_MENU;
  if (desktop)
    targets |= NUVASHALAUNCHER_SHORTCUT_DESKTOP;

  g_autofree char *out_path = NULL;
  if (!nuvashalauncher_desktop_shortcut_create (instance, shortcut_name,
                                                world_name, server_address,
                                                uname, targets, &out_path, &error))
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
  AsyncOpData data = { loop, manager, FALSE, NULL };
  NuvashaLauncherTaskScope *scope =
    nuvashalauncher_instance_manager_delete_async (manager, instance, !keep_files,
                                                   finish_delete, &data);
  int sig = scope != NULL ? cli_run_scope_loop (loop, &scope) : 0;
  g_clear_pointer (&scope, nuvashalauncher_task_scope_unref);
  g_main_loop_unref (loop);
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
  data->success = nuvashalauncher_modpack_export_finish (result, &error);
  if (error != NULL)
    g_printerr ("%s\n", nuvashalauncher_error_message (error));
  g_main_loop_quit (data->loop);
}

typedef struct {
  char *name;
  char *directory;
  char *mc_version;
  NuvashaLauncherLoader loader;
  char *loader_version;
  guint memory_mib;
  char *dest_path;
  GMainLoop *loop;
  gboolean success;
  GError *error;
} CfExportWork;

typedef struct {
  GCancellable *cancellable;
  guint source_id;
  int signal_num;
  int received_signal;
} CancellableSignalWatch;

static gboolean
on_cancellable_signal (gpointer user_data)
{
  CancellableSignalWatch *w = user_data;
  w->source_id = 0;
  w->received_signal = w->signal_num;
  if (w->cancellable != NULL)
    g_cancellable_cancel (w->cancellable);
  return G_SOURCE_REMOVE;
}

static void
cf_export_thread (GTask        *task,
                  gpointer      source_object G_GNUC_UNUSED,
                  gpointer      task_data,
                  GCancellable *cancellable)
{
  CfExportWork *w = task_data;
  NuvashaLauncherCfExportParams params = {
    .name = w->name,
    .directory = w->directory,
    .mc_version = w->mc_version,
    .loader = w->loader,
    .loader_version = w->loader_version,
    .memory_mib = w->memory_mib,
    .pack_version = NULL,
    .author = NULL,
  };
  GError *err = NULL;
  if (nuvashalauncher_cf_modpack_export_zip_params (&params, w->dest_path, cancellable, &err))
    g_task_return_boolean (task, TRUE);
  else
    g_task_return_error (task, err);
}

static void
on_cf_export_done (GObject *source G_GNUC_UNUSED, GAsyncResult *res, gpointer user_data)
{
  CfExportWork *w = user_data;
  w->success = g_task_propagate_boolean (G_TASK (res), &w->error);
  g_main_loop_quit (w->loop);
}

int
cli_export_instance (const char *key, const char *output_path, const char *format)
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

  if (as_zip)
    {
      GMainLoop *loop = g_main_loop_new (NULL, FALSE);
      g_autoptr (GCancellable) cancellable = g_cancellable_new ();
      CfExportWork work = { .loop = loop, .dest_path = g_strdup (resolved_path) };
      g_object_get (instance,
                    "name", &work.name,
                    "directory", &work.directory,
                    "minecraft-version", &work.mc_version,
                    "loader", &work.loader,
                    "loader-version", &work.loader_version,
                    "memory-mib", &work.memory_mib,
                    NULL);

      CliProgressBar progress;
      cli_progress_init (&progress);
      cli_progress_update (&progress, "Exporting instance", -1.0);

      CancellableSignalWatch sigint_w = { cancellable, 0, SIGINT, 0 };
      CancellableSignalWatch sigterm_w = { cancellable, 0, SIGTERM, 0 };
      sigint_w.source_id = g_unix_signal_add (SIGINT, on_cancellable_signal, &sigint_w);
      sigterm_w.source_id = g_unix_signal_add (SIGTERM, on_cancellable_signal, &sigterm_w);

      g_autoptr (GTask) task = g_task_new (NULL, cancellable, on_cf_export_done, &work);
      g_task_set_task_data (task, &work, NULL);
      g_task_run_in_thread (task, cf_export_thread);
      g_main_loop_run (loop);

      g_clear_handle_id (&sigint_w.source_id, g_source_remove);
      g_clear_handle_id (&sigterm_w.source_id, g_source_remove);
      cli_progress_finish (&progress);
      g_main_loop_unref (loop);

      int sig = sigint_w.received_signal != 0 ? sigint_w.received_signal : sigterm_w.received_signal;
      if (sig == 0 && !work.success && work.error != NULL)
        g_printerr ("%s\n", nuvashalauncher_error_message (work.error));

      g_clear_error (&work.error);
      g_free (work.name);
      g_free (work.directory);
      g_free (work.mc_version);
      g_free (work.loader_version);
      g_free (work.dest_path);
      return sig != 0 ? 128 + sig : (work.success ? 0 : 1);
    }

  GMainLoop *loop = g_main_loop_new (NULL, FALSE);
  AsyncOpData data = { loop, NULL, FALSE, NULL };
  CliProgressBar progress;
  cli_progress_init (&progress);
  NuvashaLauncherTaskScope *scope =
    nuvashalauncher_modpack_export_async (instance, resolved_path, NULL, NULL, NULL,
                                          FALSE, on_export_progress, &progress,
                                          finish_export, &data);
  int sig = scope != NULL ? cli_run_scope_loop (loop, &scope) : 0;
  g_clear_pointer (&scope, nuvashalauncher_task_scope_unref);
  cli_progress_finish (&progress);
  g_main_loop_unref (loop);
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
  AsyncOpData data = { loop, NULL, FALSE, NULL };
  NuvashaLauncherTaskScope *scope =
    nuvashalauncher_cache_clear_all_async (finish_clear_cache, &data);
  int sig = scope != NULL ? cli_run_scope_loop (loop, &scope) : 0;
  g_clear_pointer (&scope, nuvashalauncher_task_scope_unref);
  g_main_loop_unref (loop);
  return sig != 0 ? 128 + sig : (data.success ? 0 : 1);
}
