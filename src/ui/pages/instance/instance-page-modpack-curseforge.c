/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "instance-page-private.h"
#include "util/task.h"
#include "modpack/modpack.h"
#include "modpack/modpack-curseforge.h"
#include "content/content-index.h"
#include "curseforge/curseforge.h"
#include "modrinth/modrinth.h"
#include "util/fs.h"
#include "util/i18n.h"
#include "app/errors.h"
#include "widgets/modrinth-browser-ui.h"

#include <glib/gstdio.h>
#include <unistd.h>
#include <errno.h>
#include "widgets/ui-feedback.h"


typedef struct {
  NuvashaLauncherInstancePage *page;
  GApplication *application;
  NuvashaLauncherDownload *download;
  int lock_fd;
  char *directory;
  char *staging_dir;
  char *archive_path;
  char *project_id;
  char *version_id;
  char *version_name;
  NuvashaLauncherCfModpack *pack;
  GPtrArray *resolved_files;
  GHashTable *mod_classes;   /* GUINT_TO_POINTER(mod_id) -> GUINT_TO_POINTER(class_id) */
  GPtrArray *override_files; /* owned char* relative paths extracted from overrides */
  GPtrArray *to_download;    /* borrowed NuvashaLauncherCurseforgeFile* from resolved_files */
  goffset max_file_size;
  guint next_index;
  guint in_flight;
  guint completed;
  guint total;
  guint blocked_count;
  GError *first_error;
} CfModpackUpdate;

static void
cf_modpack_update_finish (CfModpackUpdate *up, GError *error)
{
  nuvashalauncher_instance_set_updating_modpack (up->page->instance, FALSE);
  if (error != NULL)
    {
      if (!nuvashalauncher_error_is_cancelled (error))
        instance_page_show_error (up->page, error);
    }
  else
    {
      instance_page_reload_pack_components (up->page);
      invalidate_directory_dependent_tabs (up->page);
      if (up->blocked_count > 0)
        {
          g_autofree char *msg = g_strdup_printf (
            ngettext ("Modpack updated without %u optional mod",
                      "Modpack updated without %u optional mods",
                      up->blocked_count),
            up->blocked_count);
          instance_page_show_toast (up->page, msg);
        }
      else
        instance_page_show_toast (up->page, _("Modpack updated"));
    }
  if (up->staging_dir != NULL)
    nuvashalauncher_task_scope_release_when_done (
      nuvashalauncher_fs_remove_tree_async (up->staging_dir, NULL, NULL), NULL);
  if (up->archive_path != NULL)
    nuvashalauncher_fs_unlink (up->archive_path, NULL);
  g_clear_fd (&up->lock_fd, NULL);
  g_application_release (up->application);
  g_object_unref (up->application);
  nuvashalauncher_download_finish (up->download);
  g_object_unref (up->download);
  g_object_unref (up->page);
  g_clear_pointer (&up->pack, nuvashalauncher_cf_modpack_free);
  g_clear_pointer (&up->to_download, g_ptr_array_unref);
  g_clear_pointer (&up->resolved_files, g_ptr_array_unref);
  g_clear_pointer (&up->mod_classes, g_hash_table_unref);
  g_clear_pointer (&up->override_files, g_ptr_array_unref);
  g_clear_error (&up->first_error);
  g_free (up->directory);
  g_free (up->staging_dir);
  g_free (up->archive_path);
  g_free (up->project_id);
  g_free (up->version_id);
  g_free (up->version_name);
  g_free (up);
}

static void cf_modpack_update_pump (CfModpackUpdate *up);

static void
cf_update_apply_thread (GTask *task, gpointer source G_GNUC_UNUSED,
                        gpointer task_data, GCancellable *cancellable G_GNUC_UNUSED)
{
  CfModpackUpdate *up = task_data;
  g_autoptr (GError) error = NULL;

  g_autoptr (NuvashaLauncherModpackMetadata) prev_meta =
    nuvashalauncher_modpack_metadata_read (up->directory);

  if (!nuvashalauncher_modpack_merge_instance (up->directory, up->staging_dir, cancellable, &error))
    {
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  g_autoptr (GPtrArray) new_pack_files = nuvashalauncher_cf_modpack_paths (
    up->resolved_files, up->mod_classes, up->override_files);
  g_autoptr (GPtrArray) removed = g_ptr_array_new ();
  for (guint i = 0; prev_meta && prev_meta->files && i < prev_meta->files->len; i++)
    {
      const char *relative = g_ptr_array_index (prev_meta->files, i);
      g_autofree char *path = g_build_filename (up->staging_dir, relative, NULL);
      if (nuvashalauncher_modpack_path_is_safe (relative) &&
          !g_file_test (path, G_FILE_TEST_EXISTS | G_FILE_TEST_IS_SYMLINK))
        g_ptr_array_add (removed, (gpointer) relative);
    }
  nuvashalauncher_cf_modpack_sync_indexes (up->staging_dir, up->resolved_files, up->mod_classes, removed);

  NuvashaLauncherModpackMetadata new_meta = {
    .provider = (char *) "CurseForge",
    .name = (up->pack->name != NULL && *up->pack->name != '\0')
              ? up->pack->name
              : (prev_meta != NULL ? prev_meta->name : NULL),
    .summary = prev_meta != NULL ? prev_meta->summary : NULL,
    .project_id = up->project_id,
    .version_id = up->version_id,
    .version_name = (up->version_name != NULL && *up->version_name != '\0')
                      ? up->version_name : up->pack->version,
    .channel = prev_meta != NULL ? prev_meta->channel : NULL,
    .published_usec = prev_meta != NULL ? prev_meta->published_usec : 0,
    .files = new_pack_files,
  };
  if (!nuvashalauncher_modpack_metadata_write (up->staging_dir, &new_meta, &error))
    {
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  g_task_return_boolean (task, TRUE);
}

static void
on_cf_update_apply_done (GObject *source G_GNUC_UNUSED,
                         GAsyncResult *result, gpointer user_data)
{
  CfModpackUpdate *up = user_data;
  g_autoptr (GError) error = NULL;
  if (!g_task_propagate_boolean (G_TASK (result), &error))
    {
      cf_modpack_update_finish (up, error);
      return;
    }

  NuvashaLauncherModpack pack = {
    .minecraft_version = up->pack->minecraft_version,
    .loader = up->pack->loader,
    .loader_version = up->pack->loader_version,
  };
  g_autofree char *stage = g_steal_pointer (&up->staging_dir);
  nuvashalauncher_modpack_commit_update (up->page->manager, up->page->instance,
                                        &pack, up->directory, stage, &error);
  cf_modpack_update_finish (up, error);
}

static void
cf_update_merge (CfModpackUpdate *up)
{
  nuvashalauncher_download_set_detail (up->download, _("Finalizing instance"));
  nuvashalauncher_task_scope_run_worker (
    nuvashalauncher_task_scope_new (NULL, nuvashalauncher_download_get_cancellable (up->download),
                                    on_cf_update_apply_done, up),
    cf_update_apply_thread, up, NULL);
}

static void
check_cf_conflicts (GTask *task, gpointer source G_GNUC_UNUSED, gpointer data, GCancellable *cancel)
{
  CfModpackUpdate *up = data;
  g_autoptr (GError) error = NULL;
  GPtrArray *paths = nuvashalauncher_modpack_list_collisions (up->directory, up->staging_dir, cancel, &error);
  if (paths == NULL)
    g_task_return_error (task, g_steal_pointer (&error));
  else
    g_task_return_pointer (task, paths, (GDestroyNotify) g_ptr_array_unref);
}

static void
on_cf_replace (GObject *source, GAsyncResult *result, gpointer data)
{
  CfModpackUpdate *up = data;
  const char *answer = adw_alert_dialog_choose_finish (ADW_ALERT_DIALOG (source), result);
  if (g_str_equal (answer, "replace"))
    cf_update_merge (up);
  else
    {
      g_autoptr (GError) error = g_error_new_literal (G_IO_ERROR, G_IO_ERROR_CANCELLED, "Cancelled");
      cf_modpack_update_finish (up, error);
    }
}

static void
on_cf_conflicts (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer data)
{
  CfModpackUpdate *up = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) paths = g_task_propagate_pointer (G_TASK (result), &error);
  if (paths == NULL)
    cf_modpack_update_finish (up, error);
  else if (paths->len == 0)
    cf_update_merge (up);
  else
    {
      g_autoptr (GString) body = g_string_new (_("The update will replace these personal files:"));
      for (guint i = 0; i < paths->len; i++)
        g_string_append_printf (body, "\n%s", (char *) g_ptr_array_index (paths, i));
      AdwAlertDialog *dialog = nuvashalauncher_ui_action_dialog (
        _("Replace Files?"), body->str, "replace", _("Replace"), ADW_RESPONSE_DESTRUCTIVE);
      adw_alert_dialog_choose (dialog, GTK_WIDGET (up->page),
                               nuvashalauncher_download_get_cancellable (up->download), on_cf_replace, up);
    }
}

static void
cf_modpack_update_finalize (CfModpackUpdate *up)
{
  nuvashalauncher_task_scope_run_worker (
    nuvashalauncher_task_scope_new (NULL, nuvashalauncher_download_get_cancellable (up->download),
                                    on_cf_conflicts, up),
    check_cf_conflicts, up, NULL);
}

static void
on_cf_update_mod_downloaded (GObject *source G_GNUC_UNUSED,
                             GAsyncResult *result, gpointer user_data)
{
  CfModpackUpdate *up = user_data;
  g_autoptr (GError) error = NULL;
  if (!nuvashalauncher_download_file_finish (result, &error))
    {
      if (up->first_error == NULL && error != NULL)
        {
          up->first_error = g_steal_pointer (&error);
          g_cancellable_cancel (nuvashalauncher_download_get_cancellable (up->download));
        }
    }
  up->in_flight--;
  up->completed++;
  cf_modpack_update_pump (up);
}

static void
cf_modpack_update_pump (CfModpackUpdate *up)
{
  GCancellable *cancellable = nuvashalauncher_download_get_cancellable (up->download);
  if (g_cancellable_is_cancelled (cancellable) || up->first_error != NULL)
    {
      if (up->in_flight == 0)
        {
          if (up->first_error != NULL)
            cf_modpack_update_finish (up, up->first_error);
          else
            {
              g_autoptr (GError) err = g_error_new_literal (
                G_IO_ERROR, G_IO_ERROR_CANCELLED, "Cancelled");
              cf_modpack_update_finish (up, err);
            }
        }
      return;
    }

  while (up->in_flight < 8 && up->to_download != NULL &&
         up->next_index < up->to_download->len)
    {
      NuvashaLauncherCurseforgeFile *f = g_ptr_array_index (up->to_download, up->next_index++);
      const char *folder = nuvashalauncher_cf_modpack_folder (up->mod_classes, f->mod_id);
      g_autofree char *staged_dir = g_build_filename (up->staging_dir, folder, NULL);
      g_mkdir_with_parents (staged_dir, 0755);
      g_autofree char *dest = g_build_filename (staged_dir, f->file_name, NULL);
      up->in_flight++;
      nuvashalauncher_task_scope_release_when_done (
        nuvashalauncher_cf_modpack_fetch_async (
          nuvashalauncher_downloads_get_service (), f, dest, up->max_file_size,
          on_cf_update_mod_downloaded, up),
        cancellable);
    }

  nuvashalauncher_download_set_progress (up->download, up->completed, up->total);
  if (up->in_flight == 0 && (up->to_download == NULL || up->next_index >= up->to_download->len))
    cf_modpack_update_finalize (up);
}

static void
cf_update_filter_thread (GTask *task, gpointer source G_GNUC_UNUSED,
                         gpointer task_data, GCancellable *cancellable)
{
  CfModpackUpdate *up = task_data;
  up->to_download = g_ptr_array_new ();

  for (guint i = 0; up->resolved_files != NULL && i < up->resolved_files->len; i++)
    {
      if (g_cancellable_is_cancelled (cancellable))
        {
          g_task_return_error (task, g_error_new_literal (G_IO_ERROR, G_IO_ERROR_CANCELLED, "Cancelled"));
          return;
        }
      NuvashaLauncherCurseforgeFile *f = g_ptr_array_index (up->resolved_files, i);
      const char *folder = nuvashalauncher_cf_modpack_folder (up->mod_classes, f->mod_id);
      g_autofree char *existing = g_build_filename (up->directory, folder, f->file_name, NULL);
      if (f->sha1 != NULL && *f->sha1 && nuvashalauncher_fs_file_matches_sha1 (existing, f->sha1))
        {
          g_autofree char *parent = g_build_filename (up->staging_dir, folder, NULL);
          g_autofree char *dest = g_build_filename (parent, f->file_name, NULL);
          if (g_mkdir_with_parents (parent, 0755) == 0 &&
              nuvashalauncher_fs_try_clone_path (existing, dest, FALSE))
            {
              up->completed++;
              continue;
            }
        }
      g_ptr_array_add (up->to_download, f);
    }

  g_task_return_boolean (task, TRUE);
}

static void
on_cf_update_filter_done (GObject *source G_GNUC_UNUSED,
                          GAsyncResult *result, gpointer user_data)
{
  CfModpackUpdate *up = user_data;
  g_autoptr (GError) error = NULL;
  if (!g_task_propagate_boolean (G_TASK (result), &error))
    {
      cf_modpack_update_finish (up, error);
      return;
    }
  nuvashalauncher_download_set_detail (up->download, _("Downloading mods"));
  cf_modpack_update_pump (up);
}

static void
cf_update_start_filter (CfModpackUpdate *up)
{
  nuvashalauncher_download_set_detail (up->download, _("Checking files"));
  nuvashalauncher_task_scope_run_worker (
    nuvashalauncher_task_scope_new (NULL, nuvashalauncher_download_get_cancellable (up->download), on_cf_update_filter_done, up),
    cf_update_filter_thread, up, NULL);
}

static void
on_cf_update_mod_classes_resolved (GObject *source G_GNUC_UNUSED,
                                   GAsyncResult *result, gpointer user_data)
{
  CfModpackUpdate *up = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) projects =
    nuvashalauncher_curseforge_mods_by_ids_finish (result, &error);

  if (projects != NULL)
    up->mod_classes = nuvashalauncher_curseforge_mod_classes (projects);

  cf_update_start_filter (up);
}

static void resolve_update_files (CfModpackUpdate *up);

static void
retry_update_files (GObject *source, GAsyncResult *result, gpointer data)
{
  CfModpackUpdate *up = data;
  const char *response = adw_alert_dialog_choose_finish (ADW_ALERT_DIALOG (source), result);
  if (g_strcmp0 (response, "retry") == 0)
    {
      g_clear_pointer (&up->resolved_files, g_ptr_array_unref);
      up->blocked_count = 0;
      resolve_update_files (up);
      return;
    }
  g_autoptr (GError) error = g_error_new_literal (G_IO_ERROR, G_IO_ERROR_CANCELLED, "Cancelled");
  cf_modpack_update_finish (up, error);
}

static void
on_cf_update_files_resolved (GObject *source G_GNUC_UNUSED,
                             GAsyncResult *result, gpointer user_data)
{
  CfModpackUpdate *up = user_data;
  g_autoptr (GError) error = NULL;
  up->resolved_files = nuvashalauncher_curseforge_get_files_batch_finish (result, &error);
  if (up->resolved_files == NULL)
    {
      cf_modpack_update_finish (up, error);
      return;
    }
  if (!nuvashalauncher_cf_modpack_check_files (up->pack, up->resolved_files, &up->blocked_count, &error))
    {
      if (!gtk_widget_get_root (GTK_WIDGET (up->page)))
        {
          cf_modpack_update_finish (up, error);
          return;
        }
      AdwAlertDialog *dialog = nuvashalauncher_ui_action_dialog (
        _("Incomplete Modpack"), error->message, "retry", _("Retry"), ADW_RESPONSE_DEFAULT);
      adw_alert_dialog_choose (dialog, GTK_WIDGET (up->page),
                               nuvashalauncher_download_get_cancellable (up->download), retry_update_files, up);
      return;
    }
  up->total = up->resolved_files->len;

  g_autoptr (GArray) mod_ids = nuvashalauncher_curseforge_mod_ids (up->resolved_files);

  if (mod_ids->len > 0)
    {
      nuvashalauncher_task_scope_release_when_done (
        nuvashalauncher_curseforge_mods_by_ids_async (
          (const guint *) mod_ids->data, mod_ids->len,
          on_cf_update_mod_classes_resolved, up),
        nuvashalauncher_download_get_cancellable (up->download));
      return;
    }

  cf_update_start_filter (up);
}

static void
resolve_update_files (CfModpackUpdate *up)
{
  if (up->pack->files != NULL && up->pack->files->len > 0)
    {
      g_autofree guint *fids = g_new0 (guint, up->pack->files->len);
      for (guint i = 0; i < up->pack->files->len; i++)
        {
          NuvashaLauncherCfModpackFile *mf = g_ptr_array_index (up->pack->files, i);
          fids[i] = mf->file_id;
        }
      nuvashalauncher_task_scope_release_when_done (
        nuvashalauncher_curseforge_get_files_batch_async (
          fids, up->pack->files->len, on_cf_update_files_resolved, up),
        nuvashalauncher_download_get_cancellable (up->download));
    }
  else
    {
      cf_modpack_update_finalize (up);
    }
}

static void
cf_update_extract_thread (GTask *task, gpointer source G_GNUC_UNUSED,
                          gpointer task_data, GCancellable *cancellable)
{
  CfModpackUpdate *up = task_data;
  g_autoptr (GError) error = NULL;

  if (g_cancellable_is_cancelled (cancellable))
    {
      g_task_return_error (task, g_error_new_literal (G_IO_ERROR, G_IO_ERROR_CANCELLED, "Cancelled"));
      return;
    }

  up->pack = nuvashalauncher_cf_modpack_read_zip (up->archive_path, &error);
  if (up->pack == NULL)
    {
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  g_autofree char *parent = g_path_get_dirname (up->directory);
  g_autofree char *stage = g_build_filename (parent, ".cfupdate-XXXXXX", NULL);
  if (g_mkdtemp (stage) == NULL)
    {
      g_task_return_new_error (task, G_IO_ERROR, g_io_error_from_errno (errno),
                               "Cannot prepare an update in %s", parent);
      return;
    }
  up->staging_dir = g_steal_pointer (&stage);

  if (!nuvashalauncher_cf_modpack_extract_overrides_collect (
        up->archive_path, up->pack->overrides_dir, up->staging_dir, &up->override_files, &error))
    {
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  g_task_return_boolean (task, TRUE);
}

static void
on_cf_update_extract_done (GObject *source G_GNUC_UNUSED,
                           GAsyncResult *result, gpointer user_data)
{
  CfModpackUpdate *up = user_data;
  g_autoptr (GError) error = NULL;
  if (!g_task_propagate_boolean (G_TASK (result), &error))
    {
      cf_modpack_update_finish (up, error);
      return;
    }

  resolve_update_files (up);
}

static void
on_cf_update_zip_downloaded (GObject *source G_GNUC_UNUSED,
                             GAsyncResult *result, gpointer user_data)
{
  CfModpackUpdate *up = user_data;
  g_autoptr (GError) error = NULL;
  if (!nuvashalauncher_download_file_finish (result, &error))
    {
      cf_modpack_update_finish (up, error);
      return;
    }

  nuvashalauncher_download_set_detail (up->download, _("Extracting files"));
  nuvashalauncher_task_scope_run_worker (
    nuvashalauncher_task_scope_new (NULL, nuvashalauncher_download_get_cancellable (up->download), on_cf_update_extract_done, up),
    cf_update_extract_thread, up, NULL);
}

void
instance_page_start_cf_modpack_update (NuvashaLauncherInstancePage *page,
                         const char *project_id,
                         NuvashaLauncherCatalogVersion *version)
{
  NuvashaLauncherCatalogFile *file = nuvashalauncher_catalog_version_primary_file (version);
  int lock_fd = instance_page_lock_modpack_update (page, file);
  if (lock_fd < 0)
    return;

  g_autofree char *zip_path = nuvashalauncher_modpack_create_temp_archive (NULL);
  if (zip_path == NULL)
    {
      g_clear_fd (&lock_fd, NULL);
      instance_page_show_toast (page, _("Pack could not be fetched"));
      return;
    }

  CfModpackUpdate *up = g_new0 (CfModpackUpdate, 1);
  up->max_file_size = nuvashalauncher_modpack_get_file_limit ();
  up->lock_fd = lock_fd;
  up->page = g_object_ref (page);
  up->application = g_object_ref (g_application_get_default ());
  g_application_hold (up->application);
  up->directory = instance_string (page->instance, "directory");
  up->archive_path = g_steal_pointer (&zip_path);
  up->project_id = g_strdup (project_id);
  up->version_id = g_strdup (version->version_id);
  up->version_name = g_strdup (version->version_number != NULL && *version->version_number != '\0'
                                 ? version->version_number : version->name);

  g_autofree char *name = instance_string (page->instance, "name");
  up->download = g_object_ref (
    nuvashalauncher_downloads_add (name));
  nuvashalauncher_download_set_detail (up->download, _("Downloading modpack"));
  nuvashalauncher_instance_set_updating_modpack (page->instance, TRUE);

  nuvashalauncher_task_scope_release_when_done (
    nuvashalauncher_download_file_limited_async (
      nuvashalauncher_downloads_get_service (), file->url, up->archive_path,
      file->sha1, G_CHECKSUM_SHA1, up->max_file_size, NULL, on_cf_update_zip_downloaded, up),
    nuvashalauncher_download_get_cancellable (up->download));
}
