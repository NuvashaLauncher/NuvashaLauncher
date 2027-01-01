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
#include "app/context.h"
#include "app/errors.h"
#include "util/fs.h"

#include <glib-unix.h>
#include <glib/gstdio.h>
#include <signal.h>
#include <string.h>

/* ---------------------------------------------------------- *
 * PrismLauncher / MultiMC .zip import (runs on main thread so
 * GListStore mutations stay on the main context)
 * ---------------------------------------------------------- */

static int
import_prism_zip (NuvashaLauncherInstanceManager *manager,
                  const char                     *zip_path,
                  const char                     *custom_name,
                  gboolean                        json_output)
{
  g_autofree char *instances_root = nuvashalauncher_data_get_instances_directory ();
  g_autoptr (GError) error = NULL;
  CliProgressBar progress;
  cli_progress_init (&progress);
  cli_progress_update (&progress, "Importing modpack", -1.0);

  g_autoptr (NuvashaLauncherInstance) instance =
    nuvashalauncher_modpack_import_prism_zip (manager, zip_path, instances_root, &error);

  cli_progress_finish (&progress);

  if (instance == NULL)
    {
      g_printerr ("%s\n", nuvashalauncher_error_message (error));
      return 1;
    }

  if (custom_name != NULL && custom_name[0] != '\0')
    {
      if (!nuvashalauncher_instance_manager_rename (manager, instance, custom_name, &error))
        {
          g_printerr ("%s\n", nuvashalauncher_error_message (error));
          return 1;
        }
    }

  cli_print_instance (instance, json_output);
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
               const char                     *custom_name,
               gboolean                        json_output)
{
  g_autoptr (GMainLoop) loop = g_main_loop_new (NULL, FALSE);
  MrpackImportData data = { .loop = loop };
  cli_progress_init (&data.progress);
  cli_progress_update (&data.progress, "Reading modpack", -1.0);

  NuvashaLauncherTaskScope *scope =
    nuvashalauncher_modpack_new_from_zip_async (zip_path, on_mrpack_read_done, &data);
  int sig = cli_run_scope_loop (loop, &scope);

  if (sig != 0 || data.pack == NULL)
    {
      g_clear_pointer (&data.pack, nuvashalauncher_modpack_free);
      cli_progress_finish (&data.progress);
      if (sig == 0 && data.error != NULL)
        g_printerr ("%s\n", nuvashalauncher_error_message (data.error));
      g_clear_error (&data.error);
      return sig != 0 ? 128 + sig : 1;
    }

  if (!nuvashalauncher_modpack_resolve (data.pack, &data.error))
    {
      cli_progress_finish (&data.progress);
      g_printerr ("%s\n", nuvashalauncher_error_message (data.error));
      g_clear_error (&data.error);
      nuvashalauncher_modpack_free (data.pack);
      return 1;
    }

  const char *name = (custom_name != NULL && custom_name[0] != '\0')
    ? custom_name
    : ((data.pack->name != NULL && data.pack->name[0] != '\0') ? data.pack->name : "Modpack");
  scope = nuvashalauncher_modpack_install_async (
    data.pack, manager, name, NULL, NULL,
    on_mrpack_progress, on_mrpack_install_done, &data);
  sig = cli_run_scope_loop (loop, &scope);
  cli_progress_finish (&data.progress);
  nuvashalauncher_modpack_free (data.pack);

  if (sig != 0 || data.instance == NULL)
    {
      g_clear_object (&data.instance);
      if (sig == 0 && data.error != NULL)
        g_printerr ("%s\n", nuvashalauncher_error_message (data.error));
      g_clear_error (&data.error);
      return sig != 0 ? 128 + sig : 1;
    }

  cli_print_instance (data.instance, json_output);
  g_object_unref (data.instance);
  return 0;
}

/* ---------------------------------------------------------- *
 * CurseForge .zip import (parallel mod downloads)
 * ---------------------------------------------------------- */

typedef struct {
  GMainLoop *loop;
  GPtrArray *files;
  GError *error;
} CfBatchStep;

static void
on_cf_batch_done (GObject *source G_GNUC_UNUSED, GAsyncResult *res, gpointer user_data)
{
  CfBatchStep *d = user_data;
  d->files = nuvashalauncher_curseforge_get_files_batch_finish (res, &d->error);
  g_main_loop_quit (d->loop);
}

typedef struct {
  GMainLoop *loop;
  GPtrArray *projects;
  GError *error;
} CfModsBatchStep;

static void
on_cf_mods_batch_done (GObject *source G_GNUC_UNUSED, GAsyncResult *res, gpointer user_data)
{
  CfModsBatchStep *d = user_data;
  d->projects = nuvashalauncher_curseforge_mods_by_ids_finish (res, &d->error);
  g_main_loop_quit (d->loop);
}

static GHashTable *
resolve_mod_classes (GMainLoop *loop, GPtrArray *files, int *signal_received)
{
  g_autoptr (GArray) ids = nuvashalauncher_curseforge_mod_ids (files);
  CfModsBatchStep step = { .loop = loop };
  if (ids->len > 0)
    {
      NuvashaLauncherTaskScope *scope = nuvashalauncher_curseforge_mods_by_ids_async (
        (const guint *) ids->data, ids->len, on_cf_mods_batch_done, &step);
      *signal_received = cli_run_scope_loop (loop, &scope);
    }

  /* Class lookup is optional. Unknown projects use the mods directory. */
  g_clear_error (&step.error);
  g_autoptr (GPtrArray) projects = step.projects;
  return nuvashalauncher_curseforge_mod_classes (projects);
}

#define CF_CLI_MAX_CONCURRENT 16u

typedef struct {
  GMainLoop *loop;
  NuvashaLauncherDownloadService *dl;
  const char *stage_dir;
  GHashTable *mod_classes;   /* GUINT_TO_POINTER(mod_id) -> GUINT_TO_POINTER(class_id) */
  GPtrArray *queue;          /* borrowed NuvashaLauncherCurseforgeFile* */
  GPtrArray *downloaded;     /* borrowed files, in completion order */
  GPtrArray *active_scopes;  /* owned NuvashaLauncherTaskScope* */
  CliProgressBar *progress;
  goffset max_file_size;
  guint next_index;
  gboolean failed;
  int received_signal;
  GError *error;
} CfParallelDl;

typedef struct {
  CfParallelDl *ctx;
  NuvashaLauncherCurseforgeFile *cf;
  NuvashaLauncherTaskScope *scope;
} CfDlItem;

static void cf_parallel_pump (CfParallelDl *ctx);

static void
cf_parallel_cancel_all (CfParallelDl *ctx)
{
  for (guint i = 0; i < ctx->active_scopes->len; i++)
    nuvashalauncher_task_scope_cancel (g_ptr_array_index (ctx->active_scopes, i));
}

typedef struct { CfParallelDl *ctx; guint source_id; int sig; } CfSignalWatch;

static gboolean
on_cf_parallel_signal (gpointer user_data)
{
  CfSignalWatch *w = user_data;
  w->source_id = 0;
  if (w->ctx->received_signal == 0)
    w->ctx->received_signal = w->sig;
  cf_parallel_cancel_all (w->ctx);
  return G_SOURCE_REMOVE;
}

static void
on_cf_parallel_file_done (GObject *source G_GNUC_UNUSED, GAsyncResult *res, gpointer user_data)
{
  g_autofree CfDlItem *item = user_data;
  CfParallelDl *ctx = item->ctx;
  g_autoptr (GError) err = NULL;
  gboolean ok = nuvashalauncher_download_file_finish (res, &err);

  g_ptr_array_remove_fast (ctx->active_scopes, item->scope);

  if (!ok)
    {
      if (!ctx->failed && ctx->received_signal == 0)
        {
          ctx->failed = TRUE;
          ctx->error = g_steal_pointer (&err);
          cf_parallel_cancel_all (ctx);
        }
    }
  else
    {
      g_ptr_array_add (ctx->downloaded, item->cf);
      cli_progress_update (ctx->progress, "Downloading mods",
                           (double) ctx->downloaded->len / ctx->queue->len);
    }

  if (!ctx->failed && ctx->received_signal == 0)
    cf_parallel_pump (ctx);

  if (ctx->active_scopes->len == 0)
    g_main_loop_quit (ctx->loop);
}

static void
cf_parallel_pump (CfParallelDl *ctx)
{
  while (ctx->active_scopes->len < CF_CLI_MAX_CONCURRENT &&
         ctx->next_index < ctx->queue->len &&
         !ctx->failed && ctx->received_signal == 0)
    {
      NuvashaLauncherCurseforgeFile *cf = g_ptr_array_index (ctx->queue, ctx->next_index++);
      const char *folder = nuvashalauncher_cf_modpack_folder (ctx->mod_classes, cf->mod_id);
      g_autofree char *target_dir = g_build_filename (ctx->stage_dir, folder, NULL);
      nuvashalauncher_fs_make_directory (target_dir, 0755, NULL);
      g_autofree char *dest = g_build_filename (target_dir, cf->file_name, NULL);
      CfDlItem *item = g_new0 (CfDlItem, 1);
      item->ctx = ctx;
      item->cf = cf;
      item->scope = nuvashalauncher_download_file_limited_async (
        ctx->dl, cf->download_url, dest,
        (cf->sha1 != NULL && cf->sha1[0] != '\0') ? cf->sha1 : NULL,
        G_CHECKSUM_SHA1, ctx->max_file_size, NULL, on_cf_parallel_file_done, item);
      if (item->scope != NULL)
        g_ptr_array_add (ctx->active_scopes, item->scope);
      else
        g_free (item);
    }
}

static int
download_cf_files (GMainLoop *loop, GPtrArray *dl_queue, const char *stage_dir,
                   GPtrArray *tracked_files, CliProgressBar *progress, GError **error)
{
  int sig = 0;
  g_autoptr (GHashTable) mod_classes = resolve_mod_classes (loop, dl_queue, &sig);
  if (sig != 0)
    return 128 + sig;

  NuvashaLauncherDownloadService *dl = nuvashalauncher_download_service_new ();
  g_autoptr (GPtrArray) active_scopes = g_ptr_array_new_with_free_func (
    (GDestroyNotify) nuvashalauncher_task_scope_unref);

  g_autoptr (GPtrArray) downloaded = g_ptr_array_new ();
  CfParallelDl pdl = {
    .downloaded = downloaded,
    .loop = loop,
    .dl = dl,
    .max_file_size = nuvashalauncher_modpack_get_file_limit (),
    .stage_dir = stage_dir,
    .mod_classes = mod_classes,
    .queue = dl_queue,
    .active_scopes = active_scopes,
    .progress = progress,
  };
  CfSignalWatch sigint_w = { &pdl, 0, SIGINT };
  CfSignalWatch sigterm_w = { &pdl, 0, SIGTERM };
  sigint_w.source_id = g_unix_signal_add (SIGINT, on_cf_parallel_signal, &sigint_w);
  sigterm_w.source_id = g_unix_signal_add (SIGTERM, on_cf_parallel_signal, &sigterm_w);

  cli_progress_update (progress, "Downloading mods", 0.0);
  cf_parallel_pump (&pdl);
  if (pdl.active_scopes->len > 0)
    g_main_loop_run (loop);

  g_clear_handle_id (&sigint_w.source_id, g_source_remove);
  g_clear_handle_id (&sigterm_w.source_id, g_source_remove);
  nuvashalauncher_download_service_free (dl);

  if (pdl.received_signal != 0)
    {
      g_clear_error (&pdl.error);
      return 128 + pdl.received_signal;
    }
  if (pdl.failed)
    {
      *error = pdl.error;
      return 1;
    }

  nuvashalauncher_cf_modpack_index_downloads (stage_dir, downloaded, mod_classes, tracked_files);
  return 0;
}

static int
import_cf_files (NuvashaLauncherCfModpack *pack, const char *stage_dir,
                 GPtrArray *tracked_files, CliProgressBar *progress,
                 guint *blocked_count, GError **error)
{
  g_autofree char *mods_dir = g_build_filename (stage_dir,
    nuvashalauncher_content_type_folder (NUVASHALAUNCHER_CONTENT_MOD), NULL);
  if (!nuvashalauncher_fs_make_directory (mods_dir, 0755, error))
    return 1;

  g_autoptr (GMainLoop) loop = g_main_loop_new (NULL, FALSE);
  cli_progress_update (progress, "Resolving CurseForge mods", -1.0);
  g_autofree guint *ids = g_new (guint, pack->files->len);
  for (guint i = 0; i < pack->files->len; i++)
    {
      NuvashaLauncherCfModpackFile *file = g_ptr_array_index (pack->files, i);
      ids[i] = file->file_id;
    }

  CfBatchStep step = { .loop = loop };
  NuvashaLauncherTaskScope *scope = nuvashalauncher_curseforge_get_files_batch_async (
    ids, pack->files->len, on_cf_batch_done, &step);
  int sig = cli_run_scope_loop (loop, &scope);
  g_autoptr (GPtrArray) resolved_files = step.files;
  if (sig != 0)
    {
      g_clear_error (&step.error);
      return 128 + sig;
    }
  if (resolved_files == NULL)
    {
      *error = step.error;
      return 1;
    }

  g_autoptr (GPtrArray) dl_queue = g_ptr_array_new ();
  for (guint i = 0; i < resolved_files->len; i++)
    {
      NuvashaLauncherCurseforgeFile *cf = g_ptr_array_index (resolved_files, i);
      if (nuvashalauncher_cf_modpack_can_download (cf, blocked_count))
        g_ptr_array_add (dl_queue, cf);
    }

  if (dl_queue->len == 0)
    return 0;
  return download_cf_files (loop, dl_queue, stage_dir, tracked_files, progress, error);
}

static int
stage_cf_files (NuvashaLauncherCfModpack *pack, const char *zip_path, const char *stage_dir,
                gboolean has_files, GPtrArray **tracked_files, guint *blocked_count, GError **error)
{
  CliProgressBar progress;
  cli_progress_init (&progress);
  cli_progress_update (&progress, "Extracting overrides", -1.0);
  int status = 0;
  if (!nuvashalauncher_cf_modpack_extract_overrides_collect (zip_path, pack->overrides_dir,
                                                             stage_dir, tracked_files, error))
    status = 1;
  else
    {
      if (*tracked_files == NULL)
        *tracked_files = g_ptr_array_new_with_free_func (g_free);
      if (has_files)
        status = import_cf_files (pack, stage_dir, *tracked_files, &progress, blocked_count, error);
    }
  cli_progress_finish (&progress);
  return status;
}

static int
import_curseforge_zip (NuvashaLauncherInstanceManager *manager,
                       const char                     *zip_path,
                       const char                     *custom_name,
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

  gboolean has_files = pack->files != NULL && pack->files->len > 0;
  if (has_files && !nuvashalauncher_curseforge_has_api_key ())
    {
      g_printerr ("Importing CurseForge modpacks with remote mods requires a CurseForge API key (set it in Preferences).\n");
      return 1;
    }

  const char *pack_name = (custom_name != NULL && custom_name[0] != '\0')
    ? custom_name
    : ((pack->name != NULL && pack->name[0] != '\0') ? pack->name : "CurseForge Modpack");
  g_autofree char *target_dir =
    nuvashalauncher_instance_manager_default_directory (manager, pack_name);
  g_autofree char *parent_dir = g_path_get_dirname (target_dir);
  if (!nuvashalauncher_fs_make_directory (parent_dir, 0755, &error))
    {
      g_printerr ("%s\n", nuvashalauncher_error_message (error));
      return 1;
    }

  g_autofree char *stage_dir = g_build_filename (parent_dir, ".nuvasha-cf-import-XXXXXX", NULL);
  if (g_mkdtemp (stage_dir) == NULL)
    {
      g_printerr ("Could not create staging directory for modpack import.\n");
      return 1;
    }

  g_autoptr (GPtrArray) tracked_files = NULL;
  guint blocked_count = 0;
  int status = stage_cf_files (pack, zip_path, stage_dir, has_files,
                               &tracked_files, &blocked_count, &error);
  if (status != 0)
    {
      if (error != NULL)
        g_printerr ("%s\n", nuvashalauncher_error_message (error));
      nuvashalauncher_fs_remove_tree (stage_dir);
      return status;
    }

  {
    guint32 archive_fp = 0;
    nuvashalauncher_curseforge_fingerprint_file (zip_path, &archive_fp, NULL);
    NuvashaLauncherModpackMetadata meta = {
      .provider = "CurseForge",
      .name = pack->name != NULL ? pack->name : (char *) pack_name,
      .version_name = pack->version,
      .archive_murmur2 = archive_fp,
      .files = tracked_files,
    };
    if (!nuvashalauncher_modpack_metadata_write (stage_dir, &meta, &error))
      {
        g_printerr ("%s\n", nuvashalauncher_error_message (error));
        nuvashalauncher_fs_remove_tree (stage_dir);
        return 1;
      }
  }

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

  cli_print_instance (instance, json_output);
  return 0;
}

int
cli_import_modpack (const char *archive_path, const char *custom_name, gboolean json_output)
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
    return import_prism_zip (manager, resolved, custom_name, json_output);

  if (nuvashalauncher_modpack_is_curseforge_zip (resolved))
    return import_curseforge_zip (manager, resolved, custom_name, json_output);

  return import_mrpack (manager, resolved, custom_name, json_output);
}
