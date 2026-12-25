/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "cli-private.h"
#include "content/content-index.h"
#include "curseforge/curseforge.h"
#include "download/download.h"
#include "instance/instance-manager.h"
#include "modpack/modpack.h"
#include "modpack/modpack-curseforge.h"
#include "modpack/modpack-prism.h"
#include "util/context.h"
#include "util/errors.h"
#include "util/fs.h"
#include "util/settings.h"

#include <glib-unix.h>
#include <glib/gstdio.h>
#include <signal.h>
#include <string.h>

static void
print_imported_instance (NuvashaLauncherInstance *instance, gboolean json_output)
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

/* ---------------------------------------------------------- *
 * PrismLauncher / MultiMC .zip import
 * ---------------------------------------------------------- */

typedef struct {
  NuvashaLauncherInstanceManager *manager;
  char *zip_path;
  char *instances_root;
  NuvashaLauncherInstance *instance;
  GError *error;
  GMainLoop *loop;
} PrismImportData;

static void
prism_import_thread (GTask        *task,
                     gpointer      source_object G_GNUC_UNUSED,
                     gpointer      task_data,
                     GCancellable *cancellable G_GNUC_UNUSED)
{
  PrismImportData *d = task_data;
  GError *error = NULL;
  NuvashaLauncherInstance *inst = nuvashalauncher_modpack_import_prism_zip (
    d->manager, d->zip_path, d->instances_root, &error);
  if (inst == NULL)
    g_task_return_error (task, error);
  else
    g_task_return_pointer (task, inst, g_object_unref);
}

static void
on_prism_import_done (GObject *source G_GNUC_UNUSED, GAsyncResult *res, gpointer user_data)
{
  PrismImportData *d = user_data;
  d->instance = g_task_propagate_pointer (G_TASK (res), &d->error);
  g_main_loop_quit (d->loop);
}

static int
import_prism_zip (NuvashaLauncherInstanceManager *manager,
                  const char                     *zip_path,
                  gboolean                        json_output)
{
  g_autofree char *instances_root = g_build_filename (
    g_get_user_data_dir (), "nuvashalauncher", "instances", NULL);
  GMainLoop *loop = g_main_loop_new (NULL, FALSE);
  PrismImportData data = {
    .manager = manager,
    .zip_path = g_strdup (zip_path),
    .instances_root = g_strdup (instances_root),
    .loop = loop,
  };
  CliProgressBar progress;
  cli_progress_init (&progress);
  cli_progress_update (&progress, "Importing modpack", -1.0);

  g_autoptr (GTask) task = g_task_new (NULL, NULL, on_prism_import_done, &data);
  g_task_set_task_data (task, &data, NULL);
  g_task_run_in_thread (task, prism_import_thread);
  g_main_loop_run (loop);

  cli_progress_finish (&progress);
  g_main_loop_unref (loop);
  g_free (data.zip_path);
  g_free (data.instances_root);

  if (data.instance == NULL)
    {
      g_printerr ("%s\n", nuvashalauncher_error_message (data.error));
      g_clear_error (&data.error);
      return 1;
    }

  print_imported_instance (data.instance, json_output);
  g_object_unref (data.instance);
  return 0;
}

/* ---------------------------------------------------------- *
 * Modrinth .mrpack import
 * ---------------------------------------------------------- */

typedef struct {
  GMainLoop *loop;
  NuvashaLauncherModpack *pack;
  NuvashaLauncherInstance *instance;
  GError *error;
  CliProgressBar progress;
} MrpackImportData;

static void
on_mrpack_read_done (GObject *source G_GNUC_UNUSED, GAsyncResult *res, gpointer user_data)
{
  MrpackImportData *d = user_data;
  d->pack = nuvashalauncher_modpack_new_from_zip_finish (res, &d->error);
  g_main_loop_quit (d->loop);
}

static void
on_mrpack_progress (guint files_done, guint files_total,
                    const char *path G_GNUC_UNUSED, gpointer user_data)
{
  MrpackImportData *d = user_data;
  double frac = files_total > 0 ? (double) files_done / (double) files_total : -1.0;
  cli_progress_update (&d->progress, "Importing modpack", frac);
}

static void
on_mrpack_install_done (GObject *source G_GNUC_UNUSED, GAsyncResult *res, gpointer user_data)
{
  MrpackImportData *d = user_data;
  d->instance = nuvashalauncher_modpack_install_finish (res, &d->error);
  g_main_loop_quit (d->loop);
}

static int
import_mrpack (NuvashaLauncherInstanceManager *manager,
               const char                     *zip_path,
               gboolean                        json_output)
{
  GMainLoop *loop = g_main_loop_new (NULL, FALSE);
  MrpackImportData data = { .loop = loop };
  cli_progress_init (&data.progress);
  cli_progress_update (&data.progress, "Reading modpack", -1.0);

  NuvashaLauncherTaskScope *scope =
    nuvashalauncher_modpack_new_from_zip_async (zip_path, on_mrpack_read_done, &data);
  int sig = scope != NULL ? cli_run_scope_loop (loop, &scope) : 0;
  g_clear_pointer (&scope, nuvashalauncher_task_scope_unref);

  if (sig != 0 || data.pack == NULL)
    {
      cli_progress_finish (&data.progress);
      if (sig == 0 && data.error != NULL)
        g_printerr ("%s\n", nuvashalauncher_error_message (data.error));
      g_clear_error (&data.error);
      g_main_loop_unref (loop);
      return sig != 0 ? 128 + sig : 1;
    }

  if (!nuvashalauncher_modpack_resolve (data.pack, &data.error))
    {
      cli_progress_finish (&data.progress);
      g_printerr ("%s\n", nuvashalauncher_error_message (data.error));
      g_clear_error (&data.error);
      nuvashalauncher_modpack_free (data.pack);
      g_main_loop_unref (loop);
      return 1;
    }

  const char *name = (data.pack->name != NULL && data.pack->name[0] != '\0')
    ? data.pack->name : "Modpack";
  scope = nuvashalauncher_modpack_install_async (
    data.pack, manager, name, NULL, NULL,
    on_mrpack_progress, on_mrpack_install_done, &data);
  sig = scope != NULL ? cli_run_scope_loop (loop, &scope) : 0;
  g_clear_pointer (&scope, nuvashalauncher_task_scope_unref);
  cli_progress_finish (&data.progress);
  nuvashalauncher_modpack_free (data.pack);
  g_main_loop_unref (loop);

  if (sig != 0 || data.instance == NULL)
    {
      if (sig == 0 && data.error != NULL)
        g_printerr ("%s\n", nuvashalauncher_error_message (data.error));
      g_clear_error (&data.error);
      return sig != 0 ? 128 + sig : 1;
    }

  print_imported_instance (data.instance, json_output);
  g_object_unref (data.instance);
  return 0;
}

/* ---------------------------------------------------------- *
 * CurseForge .zip import
 * ---------------------------------------------------------- */

typedef struct {
  GMainLoop *loop;
  GPtrArray *files;
  gboolean ok;
  GError *error;
} CfStepData;

static void
on_cf_batch_done (GObject *source G_GNUC_UNUSED, GAsyncResult *res, gpointer user_data)
{
  CfStepData *d = user_data;
  d->files = nuvashalauncher_curseforge_get_files_batch_finish (res, &d->error);
  g_main_loop_quit (d->loop);
}

static void
on_cf_file_dl_done (GObject *source G_GNUC_UNUSED, GAsyncResult *res, gpointer user_data)
{
  CfStepData *d = user_data;
  d->ok = nuvashalauncher_download_file_finish (res, &d->error);
  g_main_loop_quit (d->loop);
}

static int
import_curseforge_zip (NuvashaLauncherContext         *ctx,
                       NuvashaLauncherInstanceManager *manager,
                       const char                     *zip_path,
                       gboolean                        json_output)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherCfModpack) pack =
    nuvashalauncher_cf_modpack_read_zip (zip_path, &error);
  if (pack == NULL)
    {
      g_printerr ("%s\n", nuvashalauncher_error_message (error));
      return 1;
    }

  NuvashaLauncherSettings *settings = nuvashalauncher_context_get_settings (ctx);
  if (settings != NULL)
    nuvashalauncher_curseforge_set_api_key (
      nuvashalauncher_settings_get_curseforge_api_key (settings));

  if (pack->files != NULL && pack->files->len > 0 && !nuvashalauncher_curseforge_has_api_key ())
    {
      g_printerr ("Importing CurseForge modpacks with remote mods requires a CurseForge API key (set it in Preferences).\n");
      return 1;
    }

  const char *pack_name = (pack->name != NULL && pack->name[0] != '\0')
    ? pack->name : "CurseForge Modpack";
  g_autofree char *target_dir =
    nuvashalauncher_instance_manager_default_directory (manager, pack_name);
  g_autofree char *parent_dir = g_path_get_dirname (target_dir);
  if (!nuvashalauncher_fs_make_directory (parent_dir, 0755, &error))
    {
      g_printerr ("%s\n", nuvashalauncher_error_message (error));
      return 1;
    }

  g_autofree char *stage_tmpl = g_build_filename (parent_dir, ".nuvasha-cf-import-XXXXXX", NULL);
  g_autofree char *stage_dir = g_mkdtemp (g_strdup (stage_tmpl));
  if (stage_dir == NULL)
    {
      g_printerr ("Could not create staging directory for modpack import.\n");
      return 1;
    }

  CliProgressBar progress;
  cli_progress_init (&progress);
  cli_progress_update (&progress, "Extracting overrides", -1.0);

  if (!nuvashalauncher_cf_modpack_extract_overrides (zip_path, pack->overrides_dir,
                                                     stage_dir, &error))
    {
      cli_progress_finish (&progress);
      g_printerr ("%s\n", nuvashalauncher_error_message (error));
      nuvashalauncher_fs_remove_tree (stage_dir);
      return 1;
    }

  GMainLoop *loop = g_main_loop_new (NULL, FALSE);
  int sig = 0;
  guint blocked_count = 0;

  if (pack->files != NULL && pack->files->len > 0)
    {
      g_autofree char *mods_dir = g_build_filename (stage_dir, "mods", NULL);
      if (!nuvashalauncher_fs_make_directory (mods_dir, 0755, &error))
        {
          cli_progress_finish (&progress);
          g_printerr ("%s\n", nuvashalauncher_error_message (error));
          nuvashalauncher_fs_remove_tree (stage_dir);
          g_main_loop_unref (loop);
          return 1;
        }

      g_autoptr (GPtrArray) resolved_files = g_ptr_array_new_with_free_func (
        (GDestroyNotify) nuvashalauncher_curseforge_file_free);

      cli_progress_update (&progress, "Resolving CurseForge mods", -1.0);
      for (guint offset = 0; offset < pack->files->len && sig == 0; offset += 100)
        {
          guint chunk = MIN (100u, pack->files->len - offset);
          g_autofree guint *ids = g_new (guint, chunk);
          for (guint j = 0; j < chunk; j++)
            {
              NuvashaLauncherCfModpackFile *mf = g_ptr_array_index (pack->files, offset + j);
              ids[j] = mf->file_id;
            }
          CfStepData step = { .loop = loop };
          NuvashaLauncherTaskScope *scope =
            nuvashalauncher_curseforge_get_files_batch_async (ids, chunk, on_cf_batch_done, &step);
          sig = scope != NULL ? cli_run_scope_loop (loop, &scope) : 0;
          g_clear_pointer (&scope, nuvashalauncher_task_scope_unref);
          if (sig != 0 || step.files == NULL)
            {
              cli_progress_finish (&progress);
              if (sig == 0 && step.error != NULL)
                g_printerr ("%s\n", nuvashalauncher_error_message (step.error));
              g_clear_error (&step.error);
              nuvashalauncher_fs_remove_tree (stage_dir);
              g_main_loop_unref (loop);
              return sig != 0 ? 128 + sig : 1;
            }
          for (guint j = 0; j < step.files->len; j++)
            g_ptr_array_add (resolved_files, g_steal_pointer (&g_ptr_array_index (step.files, j)));
          g_ptr_array_unref (step.files);
        }

      NuvashaLauncherDownloadService *dl = nuvashalauncher_download_service_new ();
      g_autoptr (GPtrArray) index_entries = g_ptr_array_new_with_free_func (
        (GDestroyNotify) nuvashalauncher_content_index_entry_free);

      for (guint i = 0; i < resolved_files->len && sig == 0; i++)
        {
          NuvashaLauncherCurseforgeFile *cf = g_ptr_array_index (resolved_files, i);
          cli_progress_update (&progress, "Downloading mods",
                               (double) i / (double) resolved_files->len);
          if (cf->download_url == NULL || cf->download_url[0] == '\0')
            {
              blocked_count++;
              continue;
            }
          if (cf->file_name == NULL || cf->file_name[0] == '\0')
            continue;

          g_autofree char *dest = g_build_filename (mods_dir, cf->file_name, NULL);
          CfStepData step = { .loop = loop };
          NuvashaLauncherTaskScope *scope = nuvashalauncher_download_file_async (
            dl, cf->download_url, dest,
            (cf->sha1 != NULL && cf->sha1[0] != '\0') ? cf->sha1 : NULL,
            G_CHECKSUM_SHA1, NULL, on_cf_file_dl_done, &step);
          sig = scope != NULL ? cli_run_scope_loop (loop, &scope) : 0;
          g_clear_pointer (&scope, nuvashalauncher_task_scope_unref);
          if (sig != 0 || !step.ok)
            {
              cli_progress_finish (&progress);
              if (sig == 0 && step.error != NULL)
                g_printerr ("%s\n", nuvashalauncher_error_message (step.error));
              g_clear_error (&step.error);
              nuvashalauncher_download_service_free (dl);
              nuvashalauncher_fs_remove_tree (stage_dir);
              g_main_loop_unref (loop);
              return sig != 0 ? 128 + sig : 1;
            }

          NuvashaLauncherContentIndexEntry *ie = g_new0 (NuvashaLauncherContentIndexEntry, 1);
          ie->filename = g_strdup (cf->file_name);
          ie->provider = g_strdup ("CurseForge");
          ie->project_id = g_strdup_printf ("%u", cf->mod_id);
          ie->version_id = g_strdup_printf ("%u", cf->file_id);
          ie->version_name = g_strdup (cf->display_name);
          ie->download_url = g_strdup (cf->download_url);
          ie->hash = g_strdup (cf->sha1);
          g_ptr_array_add (index_entries, ie);
        }

      nuvashalauncher_download_service_free (dl);
      if (index_entries->len > 0)
        nuvashalauncher_content_index_update_batch_sync (
          stage_dir, NUVASHALAUNCHER_CONTENT_MOD, index_entries, NULL);
    }

  cli_progress_finish (&progress);
  g_main_loop_unref (loop);

  if (g_rename (stage_dir, target_dir) != 0)
    {
      g_printerr ("Could not finalize imported modpack directory.\n");
      nuvashalauncher_fs_remove_tree (stage_dir);
      return 1;
    }

  g_autoptr (NuvashaLauncherInstance) instance =
    nuvashalauncher_instance_manager_create (manager, pack_name, target_dir,
                                             pack->minecraft_version,
                                             pack->loader, pack->loader_version, &error);
  if (instance == NULL)
    {
      g_printerr ("%s\n", nuvashalauncher_error_message (error));
      nuvashalauncher_fs_remove_tree (target_dir);
      return 1;
    }

  if (pack->recommended_ram > 0)
    nuvashalauncher_instance_manager_set_memory_mib (manager, instance, pack->recommended_ram, NULL);

  if (blocked_count > 0)
    g_printerr ("Warning: %u mod(s) disabled third-party downloads on CurseForge and must be downloaded manually.\n",
                blocked_count);

  print_imported_instance (instance, json_output);
  return 0;
}

int
cli_import_modpack (const char *archive_path, gboolean json_output)
{
  g_autofree char *resolved = g_canonicalize_filename (archive_path, NULL);
  if (resolved == NULL || !g_file_test (resolved, G_FILE_TEST_IS_REGULAR))
    {
      g_printerr ("modpack file not found: \"%s\"\n", archive_path);
      return 1;
    }

  g_autoptr (NuvashaLauncherContext) ctx = nuvashalauncher_context_new ();
  NuvashaLauncherInstanceManager *manager = nuvashalauncher_context_get_instances (ctx);
  g_autoptr (GError) error = NULL;

  if (!nuvashalauncher_instance_manager_load (manager, &error))
    {
      g_printerr ("%s\n", nuvashalauncher_error_message (error));
      return 1;
    }

  if (nuvashalauncher_modpack_is_prism_zip (resolved))
    return import_prism_zip (manager, resolved, json_output);

  if (nuvashalauncher_modpack_is_curseforge_zip (resolved))
    return import_curseforge_zip (ctx, manager, resolved, json_output);

  return import_mrpack (manager, resolved, json_output);
}
