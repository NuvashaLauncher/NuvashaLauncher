/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "download-modpack-dialog-private.h"
#include "content/content-index.h"
#include "curseforge/curseforge.h"
#include "modpack/modpack-curseforge.h"
#include "util/fs.h"

#include "download/download.h"
#include "download/downloads.h"
#include "app/errors.h"
#include "util/i18n.h"
#include "util/task.h"
#include "modpack/modpack.h"
#include "widgets/icons.h"
#include "window/main-window.h"

#include <errno.h>
#include <glib/gstdio.h>
#include <string.h>
#include <unistd.h>


/* Self-contained direct modpack install used by the version picker:
 * keeps the dialog open, skips confirmation popups, and notifies the
 * caller when the install completes or fails. */
typedef struct {
  NuvashaLauncherInstanceManager *manager;
  NuvashaLauncherDownload *download;
  NuvashaLauncherModpack *modpack;
  NuvashaLauncherTaskScope *operation;
  char *pack_path;
  guint32 archive_fp;
  char *instance_name;
  char *icon_url;
  char *project_id;
  char *version_id;
  char *version_name;
  char *summary;
  ModpackInstallFinishedFunc on_finished;
  gpointer user_data;
  GDestroyNotify destroy_data;
} DirectModpackJob;

static void
direct_modpack_job_finish (DirectModpackJob *job, gboolean success)
{
  if (job->pack_path != NULL)
    {
      nuvashalauncher_fs_unlink (job->pack_path, NULL);
      g_clear_pointer (&job->pack_path, g_free);
    }

  if (job->version_id != NULL)
    {
      g_autoptr (GCancellable) active =
        nuvashalauncher_downloads_ref_active_cancellable ("modpack", job->version_id);
      if (active == nuvashalauncher_download_get_cancellable (job->download))
        nuvashalauncher_downloads_unmark_active_key ("modpack", job->version_id);
    }
  nuvashalauncher_download_finish (job->download);
  g_object_unref (job->download);
  g_clear_pointer (&job->operation, nuvashalauncher_task_scope_unref);

  if (job->on_finished != NULL)
    job->on_finished (success, job->user_data);

  if (job->destroy_data != NULL && job->user_data != NULL)
    job->destroy_data (job->user_data);

  g_clear_pointer (&job->modpack, nuvashalauncher_modpack_free);
  g_clear_object (&job->manager);
  g_free (job->instance_name);
  g_free (job->icon_url);
  g_free (job->project_id);
  g_free (job->version_id);
  g_free (job->version_name);
  g_free (job->summary);
  g_free (job);
}

static void
on_direct_install_progress (guint done, guint total, const char *path, gpointer user_data)
{
  DirectModpackJob *job = user_data;

  if (path == NULL)
    nuvashalauncher_download_set_detail (job->download, _("Extracting files"));
  nuvashalauncher_download_set_progress (job->download, done, total);
}

static void
on_direct_install_done (GObject *source G_GNUC_UNUSED,
                        GAsyncResult *result,
                        gpointer user_data)
{
  DirectModpackJob *job = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherInstance) instance =
    nuvashalauncher_modpack_install_finish (result, &error);

  if (instance == NULL)
    {
      if (error != NULL && !nuvashalauncher_error_is_cancelled (error))
        {
          g_warning ("%s", nuvashalauncher_error_message (error));
          if (job->pack_path == NULL)
            nuvashalauncher_ui_show_error (NULL, _("Could not install the modpack"), error);
        }

      direct_modpack_job_finish (job, FALSE);
      return;
    }

  nuvashalauncher_modpack_identify_publication (instance);

  if (job->icon_url != NULL && *job->icon_url != '\0' && job->manager != NULL)
    {
      ModpackInstallIconData *data = g_new0 (ModpackInstallIconData, 1);
      data->manager = g_object_ref (job->manager);
      data->instance = g_object_ref (instance);
      data->scope = nuvashalauncher_icon_load_async (job->icon_url,
                                                     modpack_install_on_icon_finished,
                                                     data);
    }

  direct_modpack_job_finish (job, TRUE);
}

static void
on_direct_pack_parsed (GObject *source G_GNUC_UNUSED,
                       GAsyncResult *result,
                       gpointer user_data)
{
  DirectModpackJob *job = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) empty_optional = NULL;
  const char *name = NULL;

  job->modpack = nuvashalauncher_modpack_new_from_zip_finish (result, &error);
  if (job->modpack == NULL || !nuvashalauncher_modpack_resolve (job->modpack, &error))
    {
      if (error != NULL && !nuvashalauncher_error_is_cancelled (error))
        g_warning ("%s", nuvashalauncher_error_message (error));
      direct_modpack_job_finish (job, FALSE);
      return;
    }

  name = job->instance_name;
  if (name == NULL || *name == '\0')
    name = job->modpack->name;
  if (name == NULL || *name == '\0')
    name = "modpack";

  g_autofree char *final_name = modpack_install_unique_instance_name (job->manager, name);
  name = final_name;

  nuvashalauncher_download_set_detail (
    job->download, job->modpack->files->len > 0 ? _("Downloading files")
                                                : _("Extracting files"));

  empty_optional = g_ptr_array_new ();
  job->operation = nuvashalauncher_modpack_install_async (
    job->modpack, job->manager, name, NULL, empty_optional,
    on_direct_install_progress, on_direct_install_done, job);
  nuvashalauncher_task_scope_follow_cancellable (
    job->operation, nuvashalauncher_download_get_cancellable (job->download));
}

static void
on_direct_pack_progress (goffset bytes_done, goffset total, gpointer user_data)
{
  DirectModpackJob *job = user_data;

  nuvashalauncher_download_set_bytes (job->download, (guint64) bytes_done,
                                        total > 0 ? (guint64) total : 0);
}

typedef struct {
  DirectModpackJob *job;
  NuvashaLauncherCfModpack *pack;
  GPtrArray *resolved_files; /* NuvashaLauncherCurseforgeFile* */
  char *final_name;
  char *staging_dir;
  char *mods_dir;
  GHashTable *mod_classes;  /* GUINT_TO_POINTER(mod_id) -> GUINT_TO_POINTER(class_id) */
  GPtrArray *override_files; /* owned char* relative paths extracted from overrides */
  goffset max_file_size;
  guint next_index;
  guint total;
  guint done;
  guint in_flight;
  gboolean cancelled;
  gboolean *verified;
  GString *failures;
  guint blocked_count;
} CfPackDownloadState;

static void
cf_pack_download_state_free (CfPackDownloadState *st)
{
  if (st == NULL)
    return;
  g_clear_pointer (&st->pack, nuvashalauncher_cf_modpack_free);
  g_clear_pointer (&st->resolved_files, g_ptr_array_unref);
  g_clear_pointer (&st->mod_classes, g_hash_table_unref);
  g_clear_pointer (&st->override_files, g_ptr_array_unref);
  g_free (st->final_name);
  g_free (st->staging_dir);
  g_free (st->mods_dir);
  g_free (st->verified);
  if (st->failures)
    g_string_free (st->failures, TRUE);
  g_free (st);
}

static void
cf_pack_abort (CfPackDownloadState *st)
{
  DirectModpackJob *job = st->job;
  if (st->staging_dir != NULL)
    nuvashalauncher_task_scope_release_when_done (
      nuvashalauncher_fs_remove_tree_async (st->staging_dir, NULL, NULL), NULL);
  cf_pack_download_state_free (st);
  direct_modpack_job_finish (job, FALSE);
}

typedef struct {
  CfPackDownloadState *st;
  NuvashaLauncherInstance *instance;
  char *dest_dir;
} CfPackFinalizeWork;

static void
cf_pack_finalize_work_free (gpointer data)
{
  CfPackFinalizeWork *w = data;
  if (w == NULL)
    return;
  g_clear_object (&w->instance);
  g_free (w->dest_dir);
  g_free (w);
}

static void
cf_pack_finalize_thread (GTask *task, gpointer source G_GNUC_UNUSED,
                         gpointer task_data, GCancellable *cancellable G_GNUC_UNUSED)
{
  CfPackFinalizeWork *w = task_data;
  CfPackDownloadState *st = w->st;
  DirectModpackJob *job = st->job;
  g_autoptr (GError) error = NULL;

  {
    g_autoptr (GFile) src = g_file_new_for_path (st->staging_dir);
    g_autoptr (GFile) dst = g_file_new_for_path (w->dest_dir);
    nuvashalauncher_fs_copy_tree (src, dst, &error);
  }
  nuvashalauncher_fs_remove_tree (st->staging_dir);
  if (error != NULL)
    {
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  /* Write unified modpack.json for CurseForge modpack updates & metadata. */
  {
    g_autoptr (GPtrArray) pack_files = nuvashalauncher_cf_modpack_paths (
      st->resolved_files, st->mod_classes, st->override_files);

    NuvashaLauncherModpackMetadata meta = {
      .provider = (char *) "CurseForge",
      .name = (st->pack->name != NULL && *st->pack->name != '\0') ? st->pack->name : st->final_name,
      .summary = job->summary,
      .project_id = job->project_id,
      .version_id = job->version_id,
      .version_name = (job->version_name != NULL && *job->version_name != '\0')
                        ? job->version_name : st->pack->version,
      .archive_murmur2 = job->archive_fp,
      .files = pack_files,
    };
    if (!nuvashalauncher_modpack_metadata_write (w->dest_dir, &meta, &error))
      {
        g_task_return_error (task, g_steal_pointer (&error));
        return;
      }
  }

  nuvashalauncher_cf_modpack_sync_indexes (w->dest_dir, st->resolved_files, st->mod_classes, NULL);
  g_task_return_boolean (task, TRUE);
}

static void
on_cf_pack_finalize_done (GObject *source G_GNUC_UNUSED,
                          GAsyncResult *result,
                          gpointer user_data)
{
  CfPackFinalizeWork *w = user_data;
  CfPackDownloadState *st = w->st;
  DirectModpackJob *job = st->job;
  g_autoptr (GError) error = NULL;
  gboolean ok = g_task_propagate_boolean (G_TASK (result), &error);

  if (!ok)
    {
      if (error != NULL)
        g_warning ("%s", nuvashalauncher_error_message (error));
      if (w->dest_dir != NULL)
        nuvashalauncher_task_scope_release_when_done (
          nuvashalauncher_fs_remove_tree_async (w->dest_dir, NULL, NULL), NULL);
      if (job->manager != NULL && w->instance != NULL)
        {
          GListStore *store = nuvashalauncher_instance_manager_get_instances (job->manager);
          guint pos = 0;
          if (store != NULL && g_list_store_find (store, w->instance, &pos))
            {
              g_list_store_remove (store, pos);
              nuvashalauncher_instance_manager_save (job->manager, NULL);
            }
        }
      cf_pack_download_state_free (st);
      direct_modpack_job_finish (job, FALSE);
      return;
    }

  if (st->blocked_count > 0)
    {
      g_autofree char *body = g_strdup_printf (
        ngettext ("“%s” installed without %u optional mod",
                  "“%s” installed without %u optional mods", st->blocked_count),
        st->final_name ? st->final_name : st->pack->name, st->blocked_count);
      GApplication *app = g_application_get_default ();
      GtkWindow *win = GTK_IS_APPLICATION (app) ? gtk_application_get_active_window (GTK_APPLICATION (app)) : NULL;
      if (NUVASHALAUNCHER_IS_MAIN_WINDOW (win))
        nuvashalauncher_main_window_show_toast (NUVASHALAUNCHER_MAIN_WINDOW (win), body);
      else
        g_message ("%s", body);
    }

  if (job->icon_url != NULL && *job->icon_url != '\0')
    {
      ModpackInstallIconData *icon_data = g_new0 (ModpackInstallIconData, 1);
      icon_data->manager = g_object_ref (job->manager);
      icon_data->instance = g_object_ref (w->instance);
      icon_data->scope = nuvashalauncher_icon_load_async (
        job->icon_url, modpack_install_on_icon_finished, icon_data);
    }

  if (w->instance != NULL)
    nuvashalauncher_modpack_identify_publication (w->instance);

  cf_pack_download_state_free (st);
  direct_modpack_job_finish (job, TRUE);
}

static void
cf_pack_finalize_instance (CfPackDownloadState *st)
{
  DirectModpackJob *job = st->job;
  g_autoptr (GError) error = NULL;

  /* Register the instance only after all overrides and mods are downloaded. */
  g_autoptr (NuvashaLauncherInstance) instance =
    nuvashalauncher_instance_manager_create (
      job->manager, st->final_name, NULL,
      st->pack->minecraft_version, st->pack->loader, st->pack->loader_version, &error);
  if (instance == NULL)
    {
      if (error != NULL)
        g_warning ("%s", nuvashalauncher_error_message (error));
      cf_pack_abort (st);
      return;
    }

  g_autofree char *dest_dir = NULL;
  g_object_get (instance, "directory", &dest_dir, NULL);

  /* Apply optional recommendedRam from the CurseForge manifest. */
  if (st->pack->recommended_ram > 0)
    {
      guint rec = MIN (st->pack->recommended_ram, nuvashalauncher_settings_get_max_memory_mib ());
      if (rec >= 512)
        {
          g_object_set (instance, "memory-mib", rec, NULL);
          nuvashalauncher_instance_manager_save (job->manager, NULL);
        }
    }

  nuvashalauncher_download_set_detail (job->download, _("Finalizing instance"));

  CfPackFinalizeWork *w = g_new0 (CfPackFinalizeWork, 1);
  w->st = st;
  w->instance = g_object_ref (instance);
  w->dest_dir = g_steal_pointer (&dest_dir);

  nuvashalauncher_task_scope_run_worker (
    nuvashalauncher_task_scope_new (NULL, NULL, on_cf_pack_finalize_done, w),
    cf_pack_finalize_thread, w, cf_pack_finalize_work_free);
}

static void cf_pack_pump (CfPackDownloadState *st);

typedef struct {
  CfPackDownloadState *state;
  guint index;
} PackFileRequest;

static void
offer_pack_retry (CfPackDownloadState *st, const char *message, GAsyncReadyCallback callback)
{
  GApplication *app = g_application_get_default ();
  GtkWindow *window = GTK_IS_APPLICATION (app) ? gtk_application_get_active_window (GTK_APPLICATION (app)) : NULL;
  if (!window)
    {
      g_message ("%s", message);
      cf_pack_abort (st);
      return;
    }
  AdwAlertDialog *dialog = nuvashalauncher_ui_action_dialog (
    _("Incomplete Modpack"), message, "retry", _("Retry"), ADW_RESPONSE_DEFAULT);
  adw_alert_dialog_choose (dialog, GTK_WIDGET (window),
                           nuvashalauncher_download_get_cancellable (st->job->download), callback, st);
}

static void
retry_pack_downloads (GObject *source, GAsyncResult *result, gpointer data)
{
  CfPackDownloadState *st = data;
  const char *response = adw_alert_dialog_choose_finish (ADW_ALERT_DIALOG (source), result);
  if (g_strcmp0 (response, "retry") != 0)
    {
      cf_pack_abort (st);
      return;
    }
  g_string_truncate (st->failures, 0);
  st->next_index = 0;
  cf_pack_pump (st);
}

static void
on_cf_pack_mod_downloaded (GObject *source G_GNUC_UNUSED,
                           GAsyncResult *result,
                           gpointer user_data)
{
  g_autofree PackFileRequest *request = user_data;
  CfPackDownloadState *st = request->state;
  g_autoptr (GError) error = NULL;
  if (nuvashalauncher_download_file_finish (result, &error))
    {
      st->verified[request->index] = TRUE;
      st->done++;
    }
  else if (nuvashalauncher_error_is_cancelled (error))
    st->cancelled = TRUE;
  else
    {
      NuvashaLauncherCurseforgeFile *file = g_ptr_array_index (st->resolved_files, request->index);
      g_string_append_printf (st->failures, _("%s — %s\n"), file->file_name,
                              nuvashalauncher_error_message (error));
    }
  st->in_flight--;

  cf_pack_pump (st);
}

static void
cf_pack_pump (CfPackDownloadState *st)
{
  DirectModpackJob *job = st->job;
  GCancellable *cancellable = nuvashalauncher_download_get_cancellable (job->download);

  if (st->cancelled || (cancellable != NULL && g_cancellable_is_cancelled (cancellable)))
    {
      st->cancelled = TRUE;
      if (st->in_flight == 0)
        cf_pack_abort (st);
      return;
    }

  while (st->in_flight < 8 && st->resolved_files != NULL &&
         st->next_index < st->resolved_files->len)
    {
      guint index = st->next_index++;
      if (st->verified[index])
        continue;
      PackFileRequest *request = g_new0 (PackFileRequest, 1);
      request->state = st;
      request->index = index;
      NuvashaLauncherCurseforgeFile *f = g_ptr_array_index (st->resolved_files, index);
      const char *folder = nuvashalauncher_cf_modpack_folder (st->mod_classes, f->mod_id);
      g_autofree char *target_dir = g_build_filename (st->staging_dir, folder, NULL);
      nuvashalauncher_fs_make_directory (target_dir, 0755, NULL);
      g_autofree char *dest = g_build_filename (target_dir, f->file_name, NULL);
      st->in_flight++;
      nuvashalauncher_task_scope_release_when_done (
        nuvashalauncher_cf_modpack_fetch_async (
          nuvashalauncher_downloads_get_service (), f, dest, st->max_file_size, on_cf_pack_mod_downloaded, request),
        cancellable);
    }

  nuvashalauncher_download_set_progress (job->download, st->done, st->total);

  if (st->in_flight == 0 &&
      (st->resolved_files == NULL || st->next_index >= st->resolved_files->len))
    {
      if (st->failures->len)
        offer_pack_retry (st, st->failures->str, retry_pack_downloads);
      else
        cf_pack_finalize_instance (st);
    }
}

static void
on_cf_pack_mod_classes_resolved (GObject *source G_GNUC_UNUSED,
                                 GAsyncResult *result,
                                 gpointer user_data)
{
  CfPackDownloadState *st = user_data;
  DirectModpackJob *job = st->job;
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) projects =
    nuvashalauncher_curseforge_mods_by_ids_finish (result, &error);

  if (projects != NULL)
    st->mod_classes = nuvashalauncher_curseforge_mod_classes (projects);

  nuvashalauncher_download_set_detail (job->download, _("Downloading mods"));
  cf_pack_pump (st);
}

static void resolve_pack_files (CfPackDownloadState *st);

static void
on_retry_pack (GObject *source, GAsyncResult *result, gpointer data)
{
  CfPackDownloadState *st = data;
  const char *response = adw_alert_dialog_choose_finish (ADW_ALERT_DIALOG (source), result);
  if (g_strcmp0 (response, "retry") == 0)
    {
      st->blocked_count = 0;
      resolve_pack_files (st);
    }
  else
    cf_pack_abort (st);
}

static void
on_cf_pack_files_resolved (GObject *source G_GNUC_UNUSED,
                           GAsyncResult *result,
                           gpointer user_data)
{
  CfPackDownloadState *st = user_data;
  DirectModpackJob *job = st->job;
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) cf_files =
    nuvashalauncher_curseforge_get_files_batch_finish (result, &error);

  if (cf_files == NULL)
    {
      if (error != NULL && !nuvashalauncher_error_is_cancelled (error))
        g_warning ("%s", nuvashalauncher_error_message (error));
      cf_pack_abort (st);
      return;
    }

  if (!nuvashalauncher_cf_modpack_check_files (st->pack, cf_files, &st->blocked_count, &error))
    {
      offer_pack_retry (st, error->message, on_retry_pack);
      return;
    }
  if (cf_files->len == 0)
    {
      cf_pack_finalize_instance (st);
      return;
    }

  nuvashalauncher_fs_make_directory (st->mods_dir, 0755, NULL);
  st->resolved_files = g_ptr_array_ref (cf_files);
  st->total = cf_files->len;
  st->verified = g_new0 (gboolean, st->total);
  st->failures = g_string_new (NULL);

  /* Resolve each project's classId so resource packs / shaders route to their folders. */
  g_autoptr (GArray) mod_ids = nuvashalauncher_curseforge_mod_ids (cf_files);

  if (mod_ids->len > 0)
    {
      nuvashalauncher_task_scope_release_when_done (
        nuvashalauncher_curseforge_mods_by_ids_async (
          (const guint *) mod_ids->data, mod_ids->len,
          on_cf_pack_mod_classes_resolved, st),
        nuvashalauncher_download_get_cancellable (job->download));
      return;
    }

  nuvashalauncher_download_set_detail (job->download, _("Downloading mods"));
  cf_pack_pump (st);
}

static void
resolve_pack_files (CfPackDownloadState *st)
{
  g_autofree guint *file_ids = g_new0 (guint, st->pack->files->len);
  for (guint i = 0; i < st->pack->files->len; i++)
    {
      NuvashaLauncherCfModpackFile *f = g_ptr_array_index (st->pack->files, i);
      file_ids[i] = f->file_id;
    }

  nuvashalauncher_download_set_detail (st->job->download, _("Resolving mods"));
  nuvashalauncher_task_scope_release_when_done (
    nuvashalauncher_curseforge_get_files_batch_async (
      file_ids, st->pack->files->len, on_cf_pack_files_resolved, st),
    nuvashalauncher_download_get_cancellable (st->job->download));
}

typedef struct {
  DirectModpackJob *job;
  char *zip_path;
  NuvashaLauncherCfModpack *pack;
  char *staging_dir;
  GPtrArray *override_files;
} CfPackExtractWork;

static void
cf_pack_extract_work_free (gpointer data)
{
  CfPackExtractWork *w = data;
  if (w == NULL)
    return;
  g_free (w->zip_path);
  g_clear_pointer (&w->pack, nuvashalauncher_cf_modpack_free);
  g_clear_pointer (&w->override_files, g_ptr_array_unref);
  g_free (w->staging_dir);
  g_free (w);
}

static void
cf_pack_extract_thread (GTask *task, gpointer source G_GNUC_UNUSED,
                        gpointer task_data, GCancellable *cancellable G_GNUC_UNUSED)
{
  CfPackExtractWork *w = task_data;
  g_autoptr (GError) error = NULL;

  w->pack = nuvashalauncher_cf_modpack_read_zip (w->zip_path, &error);
  if (w->pack == NULL)
    {
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  /* Local imports do not own the archive. Fingerprint the extraction
   * source without adding it to the temporary files removed at finish. */
  if (!w->job->project_id || !*w->job->project_id)
    nuvashalauncher_curseforge_fingerprint_file (w->zip_path, &w->job->archive_fp, NULL);

  w->staging_dir = nuvashalauncher_modpack_create_staging_dir ("cfpack", &error);
  if (w->staging_dir == NULL)
    {
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  if (!nuvashalauncher_cf_modpack_extract_overrides_collect (
        w->zip_path, w->pack->overrides_dir, w->staging_dir, &w->override_files, &error))
    {
      nuvashalauncher_fs_remove_tree (w->staging_dir);
      g_clear_pointer (&w->staging_dir, g_free);
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  g_task_return_boolean (task, TRUE);
}

static void
on_cf_pack_extract_done (GObject *source G_GNUC_UNUSED,
                         GAsyncResult *result,
                         gpointer user_data)
{
  CfPackExtractWork *w = user_data;
  DirectModpackJob *job = w->job;
  g_autoptr (GError) error = NULL;
  gboolean ok = g_task_propagate_boolean (G_TASK (result), &error);

  if (!ok ||
      (job->download != NULL &&
       g_cancellable_is_cancelled (nuvashalauncher_download_get_cancellable (job->download))))
    {
      if (error != NULL && !nuvashalauncher_error_is_cancelled (error))
        g_warning ("%s", nuvashalauncher_error_message (error));
      if (w->staging_dir != NULL)
        nuvashalauncher_task_scope_release_when_done (
          nuvashalauncher_fs_remove_tree_async (w->staging_dir, NULL, NULL), NULL);
      direct_modpack_job_finish (job, FALSE);
      return;
    }

  const char *base_name = (job->instance_name != NULL && *job->instance_name != '\0')
    ? job->instance_name
    : (w->pack->name != NULL && *w->pack->name != '\0' ? w->pack->name : "modpack");
  g_autofree char *final_name = modpack_install_unique_instance_name (job->manager, base_name);

  CfPackDownloadState *st = g_new0 (CfPackDownloadState, 1);
  st->max_file_size = nuvashalauncher_modpack_get_file_limit ();
  st->job = job;
  st->pack = g_steal_pointer (&w->pack);
  st->final_name = g_steal_pointer (&final_name);
  st->staging_dir = g_steal_pointer (&w->staging_dir);
  st->override_files = g_steal_pointer (&w->override_files);
  st->mods_dir = g_build_filename (st->staging_dir, "mods", NULL);

  if (st->pack->files->len == 0)
    {
      cf_pack_finalize_instance (st);
      return;
    }

  resolve_pack_files (st);
}

static void
start_cf_pack_extract (DirectModpackJob *job, const char *zip_path)
{
  nuvashalauncher_download_set_detail (job->download, _("Extracting files"));

  CfPackExtractWork *w = g_new0 (CfPackExtractWork, 1);
  w->job = job;
  w->zip_path = g_strdup (zip_path);
  nuvashalauncher_task_scope_run_worker (
    nuvashalauncher_task_scope_new (NULL, nuvashalauncher_download_get_cancellable (job->download), on_cf_pack_extract_done, w),
    cf_pack_extract_thread, w, cf_pack_extract_work_free);
}

static void
on_direct_pack_downloaded (GObject *source G_GNUC_UNUSED,
                           GAsyncResult *result,
                           gpointer user_data)
{
  DirectModpackJob *job = user_data;
  g_autoptr (GError) error = NULL;

  if (!nuvashalauncher_download_file_finish (result, &error))
    {
      if (error != NULL && !nuvashalauncher_error_is_cancelled (error))
        g_warning ("%s", nuvashalauncher_error_message (error));
      direct_modpack_job_finish (job, FALSE);
      return;
    }

  if (nuvashalauncher_modpack_is_curseforge_zip (job->pack_path))
    {
      start_cf_pack_extract (job, job->pack_path);
      return;
    }

  nuvashalauncher_task_scope_release_when_done (
    nuvashalauncher_modpack_new_from_zip_async (job->pack_path, on_direct_pack_parsed, job),
    nuvashalauncher_download_get_cancellable (job->download));
}

static NuvashaLauncherCatalogFile *
direct_archive_file (NuvashaLauncherCatalogVersion *version)
{
  if (!version || !version->files)
    return NULL;
  for (guint i = 0; i < version->files->len; i++)
    {
      NuvashaLauncherCatalogFile *candidate = g_ptr_array_index (version->files, i);

      if (candidate->filename != NULL &&
          candidate->url != NULL && candidate->url[0] != '\0' &&
          (g_str_has_suffix (candidate->filename, ".mrpack") ||
           g_str_has_suffix (candidate->filename, ".zip")))
        return candidate;
    }
  return NULL;
}

void
start_modpack_direct_install_with_manager (NuvashaLauncherInstanceManager *manager,
                                           NuvashaLauncherCatalogProject *project,
                                           NuvashaLauncherCatalogVersion *version,
                                           ModpackInstallFinishedFunc on_finished,
                                           gpointer user_data,
                                           GDestroyNotify destroy_data)
{
  NuvashaLauncherCatalogFile *file = direct_archive_file (version);
  g_autofree char *template = file ? nuvashalauncher_modpack_create_temp_archive (NULL) : NULL;
  if (template == NULL)
    {
      if (on_finished != NULL)
        on_finished (FALSE, user_data);
      if (destroy_data != NULL && user_data != NULL)
        destroy_data (user_data);
      return;
    }

  const char *name = (project != NULL && project->title != NULL && *project->title != '\0')
           ? project->title
           : "modpack";
  DirectModpackJob *job = g_new0 (DirectModpackJob, 1);
  job->manager = manager != NULL ? g_object_ref (manager) : NULL;
  job->download = g_object_ref (
    nuvashalauncher_downloads_add (name));
  nuvashalauncher_downloads_mark_active_key (
    "modpack", version->version_id, nuvashalauncher_download_get_cancellable (job->download));
  nuvashalauncher_download_set_detail (job->download, _("Downloading modpack"));
  job->pack_path = g_steal_pointer (&template);
  job->instance_name = g_strdup (name);
  job->icon_url = project != NULL ? g_strdup (project->icon_url) : NULL;
  job->project_id = version->project_id != NULL
    ? g_strdup (version->project_id)
    : (project != NULL ? g_strdup (project->project_id) : NULL);
  job->version_id = g_strdup (version->version_id);
  job->version_name = g_strdup (version->version_number != NULL && *version->version_number != '\0'
                                  ? version->version_number : version->name);
  job->summary = project != NULL ? g_strdup (project->description) : NULL;
  job->on_finished = on_finished;
  job->user_data = user_data;
  job->destroy_data = destroy_data;

  nuvashalauncher_task_scope_release_when_done (
    nuvashalauncher_download_file_limited_async (
      nuvashalauncher_downloads_get_service (), file->url, job->pack_path,
      file->sha1, G_CHECKSUM_SHA1, nuvashalauncher_modpack_get_file_limit (), on_direct_pack_progress,
      on_direct_pack_downloaded, job),
    nuvashalauncher_download_get_cancellable (job->download));
}

void
nuvashalauncher_download_modpack_dialog_import_file (NuvashaLauncherInstanceManager *manager,
                                                     const char *path)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (manager));
  g_return_if_fail (path != NULL && *path != '\0');

  g_autofree char *name = g_path_get_basename (path);
  DirectModpackJob *job = g_new0 (DirectModpackJob, 1);
  job->manager = g_object_ref (manager);
  job->download = g_object_ref (nuvashalauncher_downloads_add (name));
  nuvashalauncher_download_set_detail (job->download, _("Reading modpack"));

  /* Only temporary downloads belong in pack_path, which cleanup unlinks. */
  nuvashalauncher_task_scope_release_when_done (
    nuvashalauncher_modpack_new_from_zip_async (path, on_direct_pack_parsed, job),
    nuvashalauncher_download_get_cancellable (job->download));
}

void
nuvashalauncher_download_modpack_import_curseforge_zip (NuvashaLauncherInstanceManager *manager,
                                                        const char                     *zip_path)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (manager));
  g_return_if_fail (zip_path != NULL && *zip_path != '\0');

  g_autofree char *base = g_path_get_basename (zip_path);
  if (g_str_has_suffix (base, ".zip"))
    base[strlen (base) - 4] = '\0';

  DirectModpackJob *job = g_new0 (DirectModpackJob, 1);
  job->manager = g_object_ref (manager);
  job->download = g_object_ref (
    nuvashalauncher_downloads_add (base));

  start_cf_pack_extract (job, zip_path);
}
