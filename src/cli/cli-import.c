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
 * PrismLauncher / MultiMC .zip import (runs on main thread so
 * GListStore mutations stay on the main context)
 * ---------------------------------------------------------- */

static int
import_prism_zip (NuvashaLauncherInstanceManager *manager,
                  const char                     *zip_path,
                  const char                     *custom_name,
                  gboolean                        json_output)
{
  g_autofree char *instances_root = g_build_filename (
    g_get_user_data_dir (), "nuvashalauncher", "instances", NULL);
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

  print_imported_instance (instance, json_output);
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

  const char *name = (custom_name != NULL && custom_name[0] != '\0')
    ? custom_name
    : ((data.pack->name != NULL && data.pack->name[0] != '\0') ? data.pack->name : "Modpack");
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

#define CF_CLI_MAX_CONCURRENT 16u

typedef struct {
  GMainLoop *loop;
  NuvashaLauncherDownloadService *dl;
  const char *stage_dir;
  GHashTable *mod_classes;   /* GUINT_TO_POINTER(mod_id) -> GUINT_TO_POINTER(class_id) */
  GPtrArray *queue;          /* borrowed NuvashaLauncherCurseforgeFile* */
  GPtrArray *index_entries[4]; /* MOD, RESOURCE_PACK, SHADER_PACK, DATAPACK */
  GPtrArray *active_scopes;  /* owned NuvashaLauncherTaskScope* */
  CliProgressBar *progress;
  guint next_index;
  guint completed;
  gboolean failed;
  int received_signal;
  GError *error;
} CfParallelDl;

static guint
cf_cli_class_id (GHashTable *mod_classes, guint mod_id)
{
  if (mod_classes == NULL)
    return 6;
  gpointer v = g_hash_table_lookup (mod_classes, GUINT_TO_POINTER (mod_id));
  return v != NULL ? GPOINTER_TO_UINT (v) : 6;
}

static guint
cf_cli_type_slot (NuvashaLauncherContentType type)
{
  switch (type)
    {
    case NUVASHALAUNCHER_CONTENT_RESOURCE_PACK: return 1;
    case NUVASHALAUNCHER_CONTENT_SHADER_PACK:   return 2;
    case NUVASHALAUNCHER_CONTENT_DATAPACK:      return 3;
    default:                                    return 0;
    }
}

typedef struct {
  CfParallelDl *ctx;
  NuvashaLauncherCurseforgeFile *cf;
  NuvashaLauncherTaskScope *scope;
  char *dest;
} CfDlItem;

static void cf_parallel_cancel_all (CfParallelDl *ctx);
static void cf_parallel_pump (CfParallelDl *ctx);

static void
cf_parallel_cancel_all (CfParallelDl *ctx)
{
  for (guint i = 0; i < ctx->active_scopes->len; i++)
    nuvashalauncher_task_scope_cancel (g_ptr_array_index (ctx->active_scopes, i));
}

static gboolean
on_cf_parallel_signal (gpointer user_data)
{
  struct { CfParallelDl *ctx; guint source_id; int sig; } *w = user_data;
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
      NuvashaLauncherContentIndexEntry *ie = g_new0 (NuvashaLauncherContentIndexEntry, 1);
      ie->filename = g_strdup (item->cf->file_name);
      if (item->dest != NULL)
        {
          g_autoptr (GFile) f = g_file_new_for_path (item->dest);
          g_autoptr (GFileInfo) fi = g_file_query_info (
            f,
            G_FILE_ATTRIBUTE_STANDARD_SIZE ","
            G_FILE_ATTRIBUTE_TIME_MODIFIED ","
            G_FILE_ATTRIBUTE_TIME_MODIFIED_USEC,
            G_FILE_QUERY_INFO_NONE, NULL, NULL);
          if (fi != NULL)
            {
              ie->size = (guint64) MAX (0, g_file_info_get_size (fi));
              guint64 sec = g_file_info_get_attribute_uint64 (fi, G_FILE_ATTRIBUTE_TIME_MODIFIED);
              guint32 usec = g_file_info_get_attribute_uint32 (fi, G_FILE_ATTRIBUTE_TIME_MODIFIED_USEC);
              ie->mtime_usec = (gint64) sec * G_USEC_PER_SEC + (gint64) usec;
            }
        }
      ie->murmur2 = item->cf->murmur2;
      ie->provider = g_strdup ("CurseForge");
      ie->project_id = g_strdup_printf ("%u", item->cf->mod_id);
      ie->version_id = g_strdup_printf ("%u", item->cf->file_id);
      ie->version_name = g_strdup (item->cf->display_name);
      ie->download_url = g_strdup (item->cf->download_url);
      ie->hash = g_strdup (item->cf->sha1);
      if (item->cf->dependencies != NULL && item->cf->dependencies->len > 0)
        {
          ie->required_dependencies = g_ptr_array_new_with_free_func (g_free);
          for (guint d = 0; d < item->cf->dependencies->len; d++)
            {
              NuvashaLauncherCurseforgeDependency *dep =
                g_ptr_array_index (item->cf->dependencies, d);
              if (dep != NULL && dep->relation_type == 3 && dep->mod_id > 0)
                g_ptr_array_add (ie->required_dependencies,
                                 g_strdup_printf ("cf:%u", dep->mod_id));
            }
        }
      guint cid = cf_cli_class_id (ctx->mod_classes, item->cf->mod_id);
      guint slot = cf_cli_type_slot (nuvashalauncher_curseforge_content_type_for_class_id (cid));
      g_ptr_array_add (ctx->index_entries[slot], ie);
      ctx->completed++;
      cli_progress_update (ctx->progress, "Downloading mods",
                           (double) ctx->completed / (double) ctx->queue->len);
    }

  g_free (item->dest);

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
      guint cid = cf_cli_class_id (ctx->mod_classes, cf->mod_id);
      const char *folder = nuvashalauncher_curseforge_folder_for_class_id (cid);
      g_autofree char *target_dir = g_build_filename (ctx->stage_dir, folder, NULL);
      nuvashalauncher_fs_make_directory (target_dir, 0755, NULL);
      g_autofree char *dest = g_build_filename (target_dir, cf->file_name, NULL);
      CfDlItem *item = g_new0 (CfDlItem, 1);
      item->ctx = ctx;
      item->cf = cf;
      item->dest = g_strdup (dest);
      item->scope = nuvashalauncher_download_file_async (
        ctx->dl, cf->download_url, dest,
        (cf->sha1 != NULL && cf->sha1[0] != '\0') ? cf->sha1 : NULL,
        G_CHECKSUM_SHA1, NULL, on_cf_parallel_file_done, item);
      if (item->scope != NULL)
        g_ptr_array_add (ctx->active_scopes, item->scope);
      else
        {
          g_free (item->dest);
          g_free (item);
        }
    }
}

static int
import_curseforge_zip (NuvashaLauncherContext         *ctx,
                       NuvashaLauncherInstanceManager *manager,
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

  NuvashaLauncherSettings *settings = nuvashalauncher_context_get_settings (ctx);
  if (settings != NULL)
    nuvashalauncher_curseforge_set_api_key (
      nuvashalauncher_settings_get_curseforge_api_key (settings));

  if (pack->files != NULL && pack->files->len > 0 && !nuvashalauncher_curseforge_has_api_key ())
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

  CliProgressBar progress;
  cli_progress_init (&progress);
  cli_progress_update (&progress, "Extracting overrides", -1.0);

  g_autoptr (GPtrArray) tracked_files = NULL;
  if (!nuvashalauncher_cf_modpack_extract_overrides_collect (zip_path, pack->overrides_dir,
                                                             stage_dir, &tracked_files, &error))
    {
      cli_progress_finish (&progress);
      g_printerr ("%s\n", nuvashalauncher_error_message (error));
      nuvashalauncher_fs_remove_tree (stage_dir);
      return 1;
    }
  if (tracked_files == NULL)
    tracked_files = g_ptr_array_new_with_free_func (g_free);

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
          CfBatchStep step = { .loop = loop };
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

      g_autoptr (GPtrArray) dl_queue = g_ptr_array_new ();
      for (guint i = 0; i < resolved_files->len; i++)
        {
          NuvashaLauncherCurseforgeFile *cf = g_ptr_array_index (resolved_files, i);
          if (cf->download_url == NULL || cf->download_url[0] == '\0')
            {
              blocked_count++;
              continue;
            }
          if (cf->file_name == NULL || cf->file_name[0] == '\0')
            continue;
          g_ptr_array_add (dl_queue, cf);
        }

      g_autoptr (GHashTable) mod_classes = g_hash_table_new (g_direct_hash, g_direct_equal);
      if (dl_queue->len > 0)
        {
          g_autoptr (GArray) mod_ids = g_array_new (FALSE, FALSE, sizeof (guint));
          g_autoptr (GHashTable) seen = g_hash_table_new (g_direct_hash, g_direct_equal);
          for (guint i = 0; i < dl_queue->len; i++)
            {
              NuvashaLauncherCurseforgeFile *cf = g_ptr_array_index (dl_queue, i);
              if (cf->mod_id > 0 && g_hash_table_add (seen, GUINT_TO_POINTER (cf->mod_id)))
                g_array_append_val (mod_ids, cf->mod_id);
            }
          if (mod_ids->len > 0)
            {
              CfModsBatchStep mstep = { .loop = loop };
              NuvashaLauncherTaskScope *mscope = nuvashalauncher_curseforge_mods_by_ids_async (
                (const guint *) mod_ids->data, mod_ids->len, on_cf_mods_batch_done, &mstep);
              if (mscope != NULL)
                {
                  cli_run_scope_loop (loop, &mscope);
                  g_clear_pointer (&mscope, nuvashalauncher_task_scope_unref);
                }
              if (mstep.projects != NULL)
                {
                  for (guint i = 0; i < mstep.projects->len; i++)
                    {
                      NuvashaLauncherCurseforgeProject *p = g_ptr_array_index (mstep.projects, i);
                      if (p->mod_id > 0 && p->class_id > 0)
                        g_hash_table_insert (mod_classes,
                                             GUINT_TO_POINTER (p->mod_id),
                                             GUINT_TO_POINTER (p->class_id));
                    }
                  g_ptr_array_unref (mstep.projects);
                }
              g_clear_error (&mstep.error);
            }
        }

      if (dl_queue->len > 0)
        {
          NuvashaLauncherDownloadService *dl = nuvashalauncher_download_service_new ();
          g_autoptr (GPtrArray) active_scopes = g_ptr_array_new_with_free_func (
            (GDestroyNotify) nuvashalauncher_task_scope_unref);

          CfParallelDl pdl = {
            .loop = loop,
            .dl = dl,
            .stage_dir = stage_dir,
            .mod_classes = mod_classes,
            .queue = dl_queue,
            .active_scopes = active_scopes,
            .progress = &progress,
          };
          for (guint s = 0; s < 4; s++)
            pdl.index_entries[s] = g_ptr_array_new_with_free_func (
              (GDestroyNotify) nuvashalauncher_content_index_entry_free);

          struct { CfParallelDl *ctx; guint source_id; int sig; } sigint_w = { &pdl, 0, SIGINT };
          struct { CfParallelDl *ctx; guint source_id; int sig; } sigterm_w = { &pdl, 0, SIGTERM };
          sigint_w.source_id = g_unix_signal_add (SIGINT, on_cf_parallel_signal, &sigint_w);
          sigterm_w.source_id = g_unix_signal_add (SIGTERM, on_cf_parallel_signal, &sigterm_w);

          cli_progress_update (&progress, "Downloading mods", 0.0);
          cf_parallel_pump (&pdl);
          if (pdl.active_scopes->len > 0)
            g_main_loop_run (loop);

          g_clear_handle_id (&sigint_w.source_id, g_source_remove);
          g_clear_handle_id (&sigterm_w.source_id, g_source_remove);
          nuvashalauncher_download_service_free (dl);

          if (pdl.received_signal != 0 || pdl.failed)
            {
              for (guint s = 0; s < 4; s++)
                g_clear_pointer (&pdl.index_entries[s], g_ptr_array_unref);
              cli_progress_finish (&progress);
              if (pdl.received_signal == 0 && pdl.error != NULL)
                g_printerr ("%s\n", nuvashalauncher_error_message (pdl.error));
              g_clear_error (&pdl.error);
              nuvashalauncher_fs_remove_tree (stage_dir);
              g_main_loop_unref (loop);
              return pdl.received_signal != 0 ? 128 + pdl.received_signal : 1;
            }

          static const NuvashaLauncherContentType slot_types[4] = {
            NUVASHALAUNCHER_CONTENT_MOD,
            NUVASHALAUNCHER_CONTENT_RESOURCE_PACK,
            NUVASHALAUNCHER_CONTENT_SHADER_PACK,
            NUVASHALAUNCHER_CONTENT_DATAPACK,
          };
          static const char *const slot_folders[4] = {
            "mods", "resourcepacks", "shaderpacks", "datapacks",
          };
          for (guint s = 0; s < 4; s++)
            {
              for (guint j = 0; j < pdl.index_entries[s]->len; j++)
                {
                  NuvashaLauncherContentIndexEntry *ie = g_ptr_array_index (pdl.index_entries[s], j);
                  if (ie->filename != NULL && *ie->filename != '\0')
                    g_ptr_array_add (tracked_files,
                                     g_strdup_printf ("%s/%s", slot_folders[s], ie->filename));
                }
              if (pdl.index_entries[s]->len > 0)
                nuvashalauncher_content_index_update_batch_sync (
                  stage_dir, slot_types[s], pdl.index_entries[s], NULL);
              g_clear_pointer (&pdl.index_entries[s], g_ptr_array_unref);
            }
        }
    }

  cli_progress_finish (&progress);
  g_main_loop_unref (loop);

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
    nuvashalauncher_modpack_metadata_write (stage_dir, &meta, NULL);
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

  print_imported_instance (instance, json_output);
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
    return import_curseforge_zip (ctx, manager, resolved, custom_name, json_output);

  return import_mrpack (manager, resolved, custom_name, json_output);
}
