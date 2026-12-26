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
#include "util/fs.h"
#include "widgets/icons.h"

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
  if (job == NULL)
    return;

  if (job->pack_path != NULL)
    {
      nuvashalauncher_modpack_remove_archive (job->pack_path, NULL);
      g_clear_pointer (&job->pack_path, g_free);
    }

  if (job->download != NULL)
    {
      nuvashalauncher_download_finish (job->download);
      g_clear_object (&job->download);
    }

  if (job->operation != NULL)
    {
      nuvashalauncher_task_scope_unref (job->operation);
      job->operation = NULL;
    }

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

  if (job->download == NULL)
    return;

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
      if (error != NULL &&
          !g_error_matches (error, NUVASHALAUNCHER_MODPACK_ERROR,
                            NUVASHALAUNCHER_MODPACK_ERROR_CANCELLED) &&
          !nuvashalauncher_error_is_cancelled (error))
        g_warning ("%s", nuvashalauncher_error_message (error));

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
  if (job->modpack == NULL)
    {
      if (error != NULL)
        g_warning ("%s", nuvashalauncher_error_message (error));
      direct_modpack_job_finish (job, FALSE);
      return;
    }

  if (!nuvashalauncher_modpack_resolve (job->modpack, &error))
    {
      if (error != NULL)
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

  if (job->download != NULL)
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
  guint next_index;
  guint total;
  guint done;
  guint in_flight;
  gboolean cancelled;
  guint failed_count;
  guint blocked_count;
} CfPackDownloadState;

static guint
cf_pack_class_id_for_mod (GHashTable *mod_classes, guint mod_id)
{
  if (mod_classes == NULL)
    return 6;
  gpointer val = g_hash_table_lookup (mod_classes, GUINT_TO_POINTER (mod_id));
  return val != NULL ? GPOINTER_TO_UINT (val) : 6;
}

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
    nuvashalauncher_fs_copy_tree (src, dst, NULL, &error);
  }
  nuvashalauncher_fs_remove_tree (st->staging_dir);
  if (error != NULL)
    {
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  /* Write unified modpack.json for CurseForge modpack updates & metadata. */
  {
    g_autoptr (GPtrArray) pack_files = g_ptr_array_new_with_free_func (g_free);
    g_autoptr (GHashTable) seen_files = g_hash_table_new (g_str_hash, g_str_equal);
    for (guint i = 0; st->resolved_files != NULL && i < st->resolved_files->len; i++)
      {
        NuvashaLauncherCurseforgeFile *f = g_ptr_array_index (st->resolved_files, i);
        if (f->file_name != NULL && f->file_name[0] != '\0')
          {
            guint cid = cf_pack_class_id_for_mod (st->mod_classes, f->mod_id);
            const char *folder = nuvashalauncher_curseforge_folder_for_class_id (cid);
            char *rel = g_strconcat (folder, "/", f->file_name, NULL);
            if (g_hash_table_add (seen_files, rel))
              g_ptr_array_add (pack_files, rel);
            else
              g_free (rel);
          }
      }
    for (guint i = 0; st->override_files != NULL && i < st->override_files->len; i++)
      {
        const char *ov = g_ptr_array_index (st->override_files, i);
        if (ov != NULL && *ov != '\0' && !g_hash_table_contains (seen_files, ov))
          {
            char *dup = g_strdup (ov);
            g_hash_table_add (seen_files, dup);
            g_ptr_array_add (pack_files, dup);
          }
      }

    guint32 archive_fp = 0;
    if ((job->project_id == NULL || *job->project_id == '\0') &&
        job->pack_path != NULL && *job->pack_path != '\0')
      nuvashalauncher_curseforge_fingerprint_file (job->pack_path, &archive_fp, NULL);

    NuvashaLauncherModpackMetadata meta = {
      .provider = (char *) "CurseForge",
      .name = (st->pack->name != NULL && *st->pack->name != '\0') ? st->pack->name : st->final_name,
      .summary = job->summary,
      .project_id = job->project_id,
      .version_id = job->version_id,
      .version_name = (job->version_name != NULL && *job->version_name != '\0')
                        ? job->version_name : st->pack->version,
      .archive_murmur2 = archive_fp,
      .files = pack_files,
    };
    nuvashalauncher_modpack_metadata_write (w->dest_dir, &meta, NULL);
  }

  /* Persist CurseForge provider, project_id, version_id, and required
   * dependencies into each content folder's .index.json for Export and Updates. */
  if (st->resolved_files != NULL)
    {
      static const NuvashaLauncherContentType types[] = {
        NUVASHALAUNCHER_CONTENT_MOD,
        NUVASHALAUNCHER_CONTENT_RESOURCE_PACK,
        NUVASHALAUNCHER_CONTENT_SHADER_PACK,
        NUVASHALAUNCHER_CONTENT_DATAPACK,
      };
      for (gsize ti = 0; ti < G_N_ELEMENTS (types); ti++)
        {
          g_autoptr (GPtrArray) batch = g_ptr_array_new_with_free_func (
            (GDestroyNotify) nuvashalauncher_content_index_entry_free);
          for (guint i = 0; i < st->resolved_files->len; i++)
            {
              NuvashaLauncherCurseforgeFile *f = g_ptr_array_index (st->resolved_files, i);
              if (f->file_name == NULL || f->file_name[0] == '\0')
                continue;
              guint cid = cf_pack_class_id_for_mod (st->mod_classes, f->mod_id);
              if (nuvashalauncher_curseforge_content_type_for_class_id (cid) != types[ti])
                continue;
              const char *folder = nuvashalauncher_curseforge_folder_for_class_id (cid);
              g_autofree char *mod_path = g_build_filename (w->dest_dir, folder, f->file_name, NULL);
              if (!g_file_test (mod_path, G_FILE_TEST_IS_REGULAR))
                continue;

              NuvashaLauncherContentIndexEntry *entry = g_new0 (NuvashaLauncherContentIndexEntry, 1);
              g_autoptr (GFile) mod_gfile = g_file_new_for_path (mod_path);
              g_autoptr (GFileInfo) mod_info = g_file_query_info (
                mod_gfile, G_FILE_ATTRIBUTE_STANDARD_SIZE "," G_FILE_ATTRIBUTE_TIME_MODIFIED "," G_FILE_ATTRIBUTE_TIME_MODIFIED_USEC,
                G_FILE_QUERY_INFO_NONE, NULL, NULL);
              entry->filename = g_strdup (f->file_name);
              entry->size = mod_info != NULL
                ? (guint64) g_file_info_get_size (mod_info)
                : f->file_length;
              if (mod_info != NULL)
                {
                  g_autoptr (GDateTime) dt = g_file_info_get_modification_date_time (mod_info);
                  if (dt != NULL)
                    entry->mtime_usec = g_date_time_to_unix (dt) * G_USEC_PER_SEC +
                                        g_date_time_get_microsecond (dt);
                }
              entry->hash = g_strdup (f->sha1);
              entry->murmur2 = f->murmur2;
              entry->download_url = g_strdup (f->download_url);
              entry->provider = g_strdup ("CurseForge");
              entry->project_id = g_strdup_printf ("%u", f->mod_id);
              entry->version_id = g_strdup_printf ("%u", f->file_id);
              entry->version_name = g_strdup (f->display_name);
              entry->required_dependencies = g_ptr_array_new_with_free_func (g_free);
              for (guint j = 0; f->dependencies != NULL && j < f->dependencies->len; j++)
                {
                  NuvashaLauncherCurseforgeDependency *d = g_ptr_array_index (f->dependencies, j);
                  if (d->relation_type == 3)
                    g_ptr_array_add (entry->required_dependencies, g_strdup_printf ("%u", d->mod_id));
                }
              g_ptr_array_add (batch, entry);
            }
          if (batch->len > 0)
            nuvashalauncher_content_index_update_batch_sync (
              w->dest_dir, types[ti], batch, NULL);
        }
    }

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
        ngettext ("%u mod in \"%s\" disabled third-party downloads on CurseForge and must be downloaded manually.",
                  "%u mods in \"%s\" disabled third-party downloads on CurseForge and must be downloaded manually.",
                  st->blocked_count),
        st->blocked_count, st->final_name != NULL ? st->final_name : "modpack");
      g_warning ("%s", body);
      GApplication *app = g_application_get_default ();
      GtkWindow *win = GTK_IS_APPLICATION (app)
        ? gtk_application_get_active_window (GTK_APPLICATION (app)) : NULL;
      if (win != NULL)
        {
          AdwDialog *alert = adw_alert_dialog_new (_("Manual Download Required"), body);
          adw_alert_dialog_add_response (ADW_ALERT_DIALOG (alert), "close", _("Close"));
          adw_alert_dialog_set_default_response (ADW_ALERT_DIALOG (alert), "close");
          adw_dialog_present (alert, GTK_WIDGET (win));
        }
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

  if (job->download != NULL)
    nuvashalauncher_download_set_detail (job->download, _("Finalizing instance"));

  CfPackFinalizeWork *w = g_new0 (CfPackFinalizeWork, 1);
  w->st = st;
  w->instance = g_object_ref (instance);
  w->dest_dir = g_steal_pointer (&dest_dir);

  g_autoptr (GTask) task = g_task_new (NULL, NULL, on_cf_pack_finalize_done, w);
  g_task_set_task_data (task, w, cf_pack_finalize_work_free);
  g_task_run_in_thread (task, cf_pack_finalize_thread);
}

static void cf_pack_pump (CfPackDownloadState *st);

static void
on_cf_pack_mod_downloaded (GObject *source G_GNUC_UNUSED,
                           GAsyncResult *result,
                           gpointer user_data)
{
  CfPackDownloadState *st = user_data;
  g_autoptr (GError) error = NULL;
  if (!nuvashalauncher_download_file_finish (result, &error))
    {
      if (nuvashalauncher_error_is_cancelled (error))
        st->cancelled = TRUE;
      else
        {
          st->failed_count++;
          if (error != NULL)
            g_warning ("CurseForge modpack mod download failed: %s",
                       nuvashalauncher_error_message (error));
        }
    }

  st->done++;
  st->in_flight--;
  if (st->job->download != NULL)
    nuvashalauncher_download_set_progress (st->job->download, st->done, st->total);

  cf_pack_pump (st);
}

static void
cf_pack_pump (CfPackDownloadState *st)
{
  DirectModpackJob *job = st->job;
  GCancellable *cancellable = job->download != NULL
    ? nuvashalauncher_download_get_cancellable (job->download) : NULL;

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
      NuvashaLauncherCurseforgeFile *f = g_ptr_array_index (st->resolved_files, st->next_index++);
      if (f->download_url == NULL || f->download_url[0] == '\0' ||
          f->file_name == NULL || f->file_name[0] == '\0')
        {
          if (f->download_url == NULL || f->download_url[0] == '\0')
            st->blocked_count++;
          st->done++;
          continue;
        }

      guint cid = cf_pack_class_id_for_mod (st->mod_classes, f->mod_id);
      const char *folder = nuvashalauncher_curseforge_folder_for_class_id (cid);
      g_autofree char *target_dir = g_build_filename (st->staging_dir, folder, NULL);
      nuvashalauncher_fs_make_directory (target_dir, 0755, NULL);
      g_autofree char *dest = g_build_filename (target_dir, f->file_name, NULL);
      st->in_flight++;
      nuvashalauncher_task_scope_release_when_done (
        nuvashalauncher_download_file_async (
          nuvashalauncher_downloads_get_service (), f->download_url, dest,
          f->sha1, G_CHECKSUM_SHA1, NULL, on_cf_pack_mod_downloaded, st),
        cancellable);
    }

  if (job->download != NULL)
    nuvashalauncher_download_set_progress (job->download, st->done, st->total);

  if (st->in_flight == 0 &&
      (st->resolved_files == NULL || st->next_index >= st->resolved_files->len))
    {
      if (st->cancelled || st->failed_count > 0)
        {
          if (st->failed_count > 0)
            g_warning ("CurseForge modpack install aborted: %u mod download(s) failed.",
                       st->failed_count);
          cf_pack_abort (st);
        }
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
    {
      st->mod_classes = g_hash_table_new (g_direct_hash, g_direct_equal);
      for (guint i = 0; i < projects->len; i++)
        {
          NuvashaLauncherCurseforgeProject *p = g_ptr_array_index (projects, i);
          if (p->mod_id > 0 && p->class_id > 0)
            g_hash_table_insert (st->mod_classes,
                                 GUINT_TO_POINTER (p->mod_id),
                                 GUINT_TO_POINTER (p->class_id));
        }
    }

  if (job->download != NULL)
    nuvashalauncher_download_set_detail (job->download, _("Downloading mods"));
  cf_pack_pump (st);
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

  if (cf_files->len == 0)
    {
      cf_pack_finalize_instance (st);
      return;
    }

  nuvashalauncher_fs_make_directory (st->mods_dir, 0755, NULL);
  st->resolved_files = g_ptr_array_ref (cf_files);
  st->total = cf_files->len;

  /* Resolve each project's classId so resource packs / shaders route to their folders. */
  g_autoptr (GArray) mod_ids = g_array_new (FALSE, FALSE, sizeof (guint));
  g_autoptr (GHashTable) seen = g_hash_table_new (g_direct_hash, g_direct_equal);
  for (guint i = 0; i < cf_files->len; i++)
    {
      NuvashaLauncherCurseforgeFile *f = g_ptr_array_index (cf_files, i);
      if (f->mod_id > 0 && g_hash_table_add (seen, GUINT_TO_POINTER (f->mod_id)))
        g_array_append_val (mod_ids, f->mod_id);
    }

  if (mod_ids->len > 0)
    {
      nuvashalauncher_task_scope_release_when_done (
        nuvashalauncher_curseforge_mods_by_ids_async (
          (const guint *) mod_ids->data, mod_ids->len,
          on_cf_pack_mod_classes_resolved, st),
        job->download != NULL ? nuvashalauncher_download_get_cancellable (job->download) : NULL);
      return;
    }

  if (job->download != NULL)
    nuvashalauncher_download_set_detail (job->download, _("Downloading mods"));
  cf_pack_pump (st);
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

  w->staging_dir = g_dir_make_tmp ("nuvasha-cfpack-XXXXXX", &error);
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

  g_autofree guint *file_ids = g_new0 (guint, st->pack->files->len);
  for (guint i = 0; i < st->pack->files->len; i++)
    {
      NuvashaLauncherCfModpackFile *f = g_ptr_array_index (st->pack->files, i);
      file_ids[i] = f->file_id;
    }

  if (job->download != NULL)
    nuvashalauncher_download_set_detail (job->download, _("Resolving mods"));
  nuvashalauncher_task_scope_release_when_done (
    nuvashalauncher_curseforge_get_files_batch_async (
      file_ids, st->pack->files->len, on_cf_pack_files_resolved, st),
    job->download != NULL ? nuvashalauncher_download_get_cancellable (job->download) : NULL);
}

static void
start_cf_pack_extract (DirectModpackJob *job, const char *zip_path)
{
  if (job->download != NULL)
    nuvashalauncher_download_set_detail (job->download, _("Extracting files"));

  CfPackExtractWork *w = g_new0 (CfPackExtractWork, 1);
  w->job = job;
  w->zip_path = g_strdup (zip_path);
  g_autoptr (GTask) task = g_task_new (
    NULL,
    job->download != NULL ? nuvashalauncher_download_get_cancellable (job->download) : NULL,
    on_cf_pack_extract_done, w);
  g_task_set_task_data (task, w, cf_pack_extract_work_free);
  g_task_run_in_thread (task, cf_pack_extract_thread);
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
      if (error != NULL &&
          !nuvashalauncher_error_is_cancelled (error))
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

void
start_modpack_direct_install_with_manager (NuvashaLauncherInstanceManager *manager,
                                           NuvashaLauncherCatalogProject *project,
                                           NuvashaLauncherCatalogVersion *version,
                                           ModpackInstallFinishedFunc on_finished,
                                           gpointer user_data,
                                           GDestroyNotify destroy_data)
{
  NuvashaLauncherCatalogFile *file = NULL;
  const char *name = NULL;
  DirectModpackJob *job = NULL;

  if (version != NULL && version->files != NULL)
    {
      for (guint i = 0; i < version->files->len; i++)
        {
          NuvashaLauncherCatalogFile *candidate = g_ptr_array_index (version->files, i);

          if (candidate->filename != NULL &&
              candidate->url != NULL && candidate->url[0] != '\0' &&
              (g_str_has_suffix (candidate->filename, ".mrpack") ||
               g_str_has_suffix (candidate->filename, ".zip")))
            {
              file = candidate;
              break;
            }
        }
    }

  if (file == NULL)
    {
      if (on_finished != NULL)
        on_finished (FALSE, user_data);
      if (destroy_data != NULL && user_data != NULL)
        destroy_data (user_data);
      return;
    }

  name = (project != NULL && project->title != NULL && *project->title != '\0')
           ? project->title
           : "modpack";

  g_autofree char *template = modpack_install_create_private_temp_path (NULL);

  if (template == NULL)
    {
      if (on_finished != NULL)
        on_finished (FALSE, user_data);
      if (destroy_data != NULL && user_data != NULL)
        destroy_data (user_data);
      return;
    }

  job = g_new0 (DirectModpackJob, 1);
  job->manager = manager != NULL ? g_object_ref (manager) : NULL;
  job->download = g_object_ref (
    nuvashalauncher_downloads_add (NUVASHALAUNCHER_DOWNLOAD_MODPACK, name));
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
    nuvashalauncher_download_file_async (
      nuvashalauncher_downloads_get_service (), file->url, job->pack_path,
      file->sha1, G_CHECKSUM_SHA1, on_direct_pack_progress,
      on_direct_pack_downloaded, job),
    nuvashalauncher_download_get_cancellable (job->download));
}

void
start_modpack_direct_install (NuvashaLauncherDownloadModpackDialog *self,
                              NuvashaLauncherCatalogProject *project,
                              NuvashaLauncherCatalogVersion *version,
                              ModpackInstallFinishedFunc on_finished,
                              gpointer user_data,
                              GDestroyNotify destroy_data)
{
  start_modpack_direct_install_with_manager (
    self != NULL ? self->manager : NULL,
    project, version, on_finished, user_data, destroy_data);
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
    nuvashalauncher_downloads_add (NUVASHALAUNCHER_DOWNLOAD_MODPACK, base));

  start_cf_pack_extract (job, zip_path);
}
