/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "instance-page-private.h"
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
  guint next_index;
  guint in_flight;
  guint completed;
  guint total;
  guint blocked_count;
  GError *first_error;
} CfModpackUpdate;

static gboolean
file_matches_sha1 (const char *path, const char *expected_sha1)
{
  if (expected_sha1 == NULL || expected_sha1[0] == '\0')
    return g_file_test (path, G_FILE_TEST_IS_REGULAR);
  g_autoptr (GFile) f = g_file_new_for_path (path);
  g_autoptr (GFileInputStream) in = g_file_read (f, NULL, NULL);
  if (in == NULL)
    return FALSE;
  g_autoptr (GChecksum) cs = g_checksum_new (G_CHECKSUM_SHA1);
  guint8 buf[16384];
  gssize n;
  while ((n = g_input_stream_read (G_INPUT_STREAM (in), buf, sizeof (buf), NULL, NULL)) > 0)
    g_checksum_update (cs, buf, (gssize) n);
  if (n < 0)
    return FALSE;
  return g_ascii_strcasecmp (g_checksum_get_string (cs), expected_sha1) == 0;
}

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
            ngettext ("Modpack updated (%u mod requires manual download from CurseForge)",
                      "Modpack updated (%u mods require manual download from CurseForge)",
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

static guint
cf_update_class_id_for_mod (GHashTable *mod_classes, guint mod_id)
{
  if (mod_classes == NULL)
    return 6;
  gpointer val = g_hash_table_lookup (mod_classes, GUINT_TO_POINTER (mod_id));
  return val != NULL ? GPOINTER_TO_UINT (val) : 6;
}

static void
prune_empty_parents_within (const char *root_dir, const char *file_path)
{
  g_autofree char *dir = g_path_get_dirname (file_path);
  while (dir != NULL && g_strcmp0 (dir, root_dir) != 0 &&
         g_str_has_prefix (dir, root_dir))
    {
      if (g_rmdir (dir) != 0)
        break;
      char *parent = g_path_get_dirname (dir);
      g_free (dir);
      dir = parent;
    }
}

static void
cf_update_apply_thread (GTask *task, gpointer source G_GNUC_UNUSED,
                        gpointer task_data, GCancellable *cancellable G_GNUC_UNUSED)
{
  CfModpackUpdate *up = task_data;
  g_autoptr (GError) error = NULL;

  /* Merge staged overrides and newly downloaded files into the live instance directory. */
  if (up->staging_dir != NULL)
    {
      g_autoptr (GFile) src = g_file_new_for_path (up->staging_dir);
      g_autoptr (GFile) dst = g_file_new_for_path (up->directory);
      if (!nuvashalauncher_fs_copy_tree (src, dst, NULL, &error))
        {
          g_task_return_error (task, g_steal_pointer (&error));
          return;
        }
      nuvashalauncher_fs_remove_tree (up->staging_dir);
      g_clear_pointer (&up->staging_dir, g_free);
    }

  /* Build the complete set of relative paths owned by the new pack version
   * (routed content files + extracted overrides). */
  g_autoptr (GPtrArray) new_pack_files = g_ptr_array_new_with_free_func (g_free);
  g_autoptr (GHashTable) keep_rel_paths =
    g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  for (guint i = 0; up->resolved_files != NULL && i < up->resolved_files->len; i++)
    {
      NuvashaLauncherCurseforgeFile *f = g_ptr_array_index (up->resolved_files, i);
      if (f->file_name == NULL || f->file_name[0] == '\0')
        continue;
      guint cid = cf_update_class_id_for_mod (up->mod_classes, f->mod_id);
      const char *folder = nuvashalauncher_curseforge_folder_for_class_id (cid);
      g_autofree char *rel = g_strconcat (folder, "/", f->file_name, NULL);
      if (g_hash_table_add (keep_rel_paths, g_strdup (rel)))
        g_ptr_array_add (new_pack_files, g_strdup (rel));
    }
  for (guint i = 0; up->override_files != NULL && i < up->override_files->len; i++)
    {
      const char *ov = g_ptr_array_index (up->override_files, i);
      if (ov != NULL && *ov != '\0' && g_hash_table_add (keep_rel_paths, g_strdup (ov)))
        g_ptr_array_add (new_pack_files, g_strdup (ov));
    }

  /* Atomically remove obsolete pack-owned files (both content files and
   * overrides from the previous pack version), then upsert new .index.json
   * entries per content type. */
  {
    g_autoptr (NuvashaLauncherModpackMetadata) prev_meta =
      nuvashalauncher_modpack_metadata_read (up->directory);

    static const struct {
      NuvashaLauncherContentType type;
      const char *folder;
      const char *prefix;
    } cfolders[] = {
      { NUVASHALAUNCHER_CONTENT_MOD,           "mods",          "mods/" },
      { NUVASHALAUNCHER_CONTENT_RESOURCE_PACK, "resourcepacks", "resourcepacks/" },
      { NUVASHALAUNCHER_CONTENT_SHADER_PACK,   "shaderpacks",   "shaderpacks/" },
      { NUVASHALAUNCHER_CONTENT_DATAPACK,      "datapacks",     "datapacks/" },
    };

    GPtrArray *remove_per_type[G_N_ELEMENTS (cfolders)];
    for (gsize ti = 0; ti < G_N_ELEMENTS (cfolders); ti++)
      remove_per_type[ti] = g_ptr_array_new_with_free_func (g_free);

    if (prev_meta != NULL && prev_meta->files != NULL && prev_meta->files->len > 0)
      {
        for (guint i = 0; i < prev_meta->files->len; i++)
          {
            const char *rel = g_ptr_array_index (prev_meta->files, i);
            if (!nuvashalauncher_modpack_path_is_safe (rel))
              continue;
            if (g_hash_table_contains (keep_rel_paths, rel))
              continue;
            g_autofree char *old_path = g_build_filename (up->directory, rel, NULL);
            nuvashalauncher_fs_unlink (old_path, NULL);
            prune_empty_parents_within (up->directory, old_path);
            for (gsize ti = 0; ti < G_N_ELEMENTS (cfolders); ti++)
              {
                if (g_str_has_prefix (rel, cfolders[ti].prefix))
                  {
                    g_ptr_array_add (remove_per_type[ti],
                                     g_strdup (rel + strlen (cfolders[ti].prefix)));
                    break;
                  }
              }
          }
      }
    else
      {
        g_autoptr (GPtrArray) old_entries =
          nuvashalauncher_content_index_load_sync (up->directory, NUVASHALAUNCHER_CONTENT_MOD, NULL);
        if (old_entries != NULL)
          {
            for (guint i = 0; i < old_entries->len; i++)
              {
                NuvashaLauncherContentIndexEntry *oe = g_ptr_array_index (old_entries, i);
                if (oe->filename == NULL || oe->provider == NULL ||
                    g_ascii_strcasecmp (oe->provider, "CurseForge") != 0)
                  continue;
                g_autofree char *rel = g_strconcat ("mods/", oe->filename, NULL);
                if (!g_hash_table_contains (keep_rel_paths, rel))
                  {
                    g_autofree char *old_path =
                      g_build_filename (up->directory, "mods", oe->filename, NULL);
                    nuvashalauncher_fs_unlink (old_path, NULL);
                    g_ptr_array_add (remove_per_type[0], g_strdup (oe->filename));
                  }
              }
          }
      }

    for (gsize ti = 0; ti < G_N_ELEMENTS (cfolders); ti++)
      {
        g_autoptr (GPtrArray) batch = g_ptr_array_new_with_free_func (
          (GDestroyNotify) nuvashalauncher_content_index_entry_free);
        for (guint i = 0; up->resolved_files != NULL && i < up->resolved_files->len; i++)
          {
            NuvashaLauncherCurseforgeFile *f = g_ptr_array_index (up->resolved_files, i);
            if (f->file_name == NULL || f->file_name[0] == '\0')
              continue;
            guint cid = cf_update_class_id_for_mod (up->mod_classes, f->mod_id);
            if (nuvashalauncher_curseforge_content_type_for_class_id (cid) != cfolders[ti].type)
              continue;
            g_autofree char *mod_path =
              g_build_filename (up->directory, cfolders[ti].folder, f->file_name, NULL);
            if (!g_file_test (mod_path, G_FILE_TEST_IS_REGULAR))
              continue;

            NuvashaLauncherContentIndexEntry *entry = g_new0 (NuvashaLauncherContentIndexEntry, 1);
            g_autoptr (GFile) mod_gfile = g_file_new_for_path (mod_path);
            g_autoptr (GFileInfo) mod_info = g_file_query_info (
              mod_gfile, G_FILE_ATTRIBUTE_STANDARD_SIZE "," G_FILE_ATTRIBUTE_TIME_MODIFIED "," G_FILE_ATTRIBUTE_TIME_MODIFIED_USEC,
              G_FILE_QUERY_INFO_NONE, NULL, NULL);
            entry->filename = g_strdup (f->file_name);
            entry->size = mod_info != NULL ? (guint64) g_file_info_get_size (mod_info) : f->file_length;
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
        if (remove_per_type[ti]->len > 0 || batch->len > 0)
          nuvashalauncher_content_index_apply_batch_sync (
            up->directory, cfolders[ti].type, remove_per_type[ti], batch, NULL);
        g_ptr_array_unref (remove_per_type[ti]);
      }
  }

  g_autoptr (NuvashaLauncherModpackMetadata) prev_meta =
    nuvashalauncher_modpack_metadata_read (up->directory);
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
  nuvashalauncher_modpack_metadata_write (up->directory, &new_meta, NULL);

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

  g_object_set (up->page->instance,
                "minecraft-version", up->pack->minecraft_version,
                "loader", up->pack->loader,
                "loader-version", up->pack->loader_version,
                NULL);
  nuvashalauncher_instance_manager_save (up->page->manager, NULL);

  cf_modpack_update_finish (up, NULL);
}

static void
cf_modpack_update_finalize (CfModpackUpdate *up)
{
  nuvashalauncher_download_set_detail (up->download, _("Finalizing instance"));
  g_autoptr (GTask) task = g_task_new (NULL, NULL, on_cf_update_apply_done, up);
  g_task_set_task_data (task, up, NULL);
  g_task_run_in_thread (task, cf_update_apply_thread);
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
          up->first_error = g_error_copy (error);
          g_cancellable_cancel (nuvashalauncher_download_get_cancellable (up->download));
        }
    }
  up->in_flight--;
  up->completed++;
  nuvashalauncher_download_set_progress (up->download, up->completed, up->total);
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
      guint cid = cf_update_class_id_for_mod (up->mod_classes, f->mod_id);
      const char *folder = nuvashalauncher_curseforge_folder_for_class_id (cid);
      g_autofree char *staged_dir = g_build_filename (up->staging_dir, folder, NULL);
      g_mkdir_with_parents (staged_dir, 0755);
      g_autofree char *dest = g_build_filename (staged_dir, f->file_name, NULL);
      up->in_flight++;
      nuvashalauncher_task_scope_release_when_done (
        nuvashalauncher_download_file_async (
          nuvashalauncher_downloads_get_service (),
          f->download_url, dest, f->sha1, G_CHECKSUM_SHA1, NULL,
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
      if (f->download_url == NULL || f->download_url[0] == '\0' ||
          f->file_name == NULL || f->file_name[0] == '\0')
        {
          if (f->download_url == NULL || f->download_url[0] == '\0')
            up->blocked_count++;
          up->completed++;
          continue;
        }
      guint cid = cf_update_class_id_for_mod (up->mod_classes, f->mod_id);
      const char *folder = nuvashalauncher_curseforge_folder_for_class_id (cid);
      g_autofree char *existing = g_build_filename (up->directory, folder, f->file_name, NULL);
      if (g_file_test (existing, G_FILE_TEST_IS_REGULAR) &&
          file_matches_sha1 (existing, f->sha1))
        {
          up->completed++;
          continue;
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
  g_autoptr (GTask) task = g_task_new (
    NULL, nuvashalauncher_download_get_cancellable (up->download),
    on_cf_update_filter_done, up);
  g_task_set_task_data (task, up, NULL);
  g_task_run_in_thread (task, cf_update_filter_thread);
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
    {
      up->mod_classes = g_hash_table_new (g_direct_hash, g_direct_equal);
      for (guint i = 0; i < projects->len; i++)
        {
          NuvashaLauncherCurseforgeProject *p = g_ptr_array_index (projects, i);
          if (p->mod_id > 0 && p->class_id > 0)
            g_hash_table_insert (up->mod_classes,
                                 GUINT_TO_POINTER (p->mod_id),
                                 GUINT_TO_POINTER (p->class_id));
        }
    }

  cf_update_start_filter (up);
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
  up->total = up->resolved_files->len;

  g_autoptr (GArray) mod_ids = g_array_new (FALSE, FALSE, sizeof (guint));
  g_autoptr (GHashTable) seen = g_hash_table_new (g_direct_hash, g_direct_equal);
  for (guint i = 0; i < up->resolved_files->len; i++)
    {
      NuvashaLauncherCurseforgeFile *f = g_ptr_array_index (up->resolved_files, i);
      if (f->mod_id > 0 && g_hash_table_add (seen, GUINT_TO_POINTER (f->mod_id)))
        g_array_append_val (mod_ids, f->mod_id);
    }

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

  up->staging_dir = g_dir_make_tmp ("nuvasha-cfupdate-XXXXXX", &error);
  if (up->staging_dir == NULL)
    {
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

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
  g_autoptr (GTask) task = g_task_new (
    NULL, nuvashalauncher_download_get_cancellable (up->download),
    on_cf_update_extract_done, up);
  g_task_set_task_data (task, up, NULL);
  g_task_run_in_thread (task, cf_update_extract_thread);
}

void
instance_page_start_cf_modpack_update (NuvashaLauncherInstancePage *page,
                         const char *project_id,
                         NuvashaLauncherCatalogVersion *version)
{
  NuvashaLauncherCatalogFile *file = nuvashalauncher_catalog_version_primary_file (version);
  if (file == NULL || file->url == NULL || *file->url == '\0')
    {
      instance_page_show_toast (page, _("Pack could not be fetched"));
      return;
    }

  if (nuvashalauncher_launch_state_is_busy (nuvashalauncher_launcher_get_state (page->launcher)))
    {
      instance_page_show_toast (page, _("Stop Minecraft to change versions."));
      return;
    }
  if (nuvashalauncher_instance_has_file_changes (page->instance))
    {
      instance_page_show_toast (page, _("Wait for the current instance operation to finish."));
      return;
    }
  if (!g_list_store_find (nuvashalauncher_instance_manager_get_instances (page->manager),
                          page->instance, NULL))
    return;

  g_autoptr (GError) error = NULL;
  int lock_fd = nuvashalauncher_instance_lock_directory (page->instance, &error);
  if (lock_fd < 0)
    {
      if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_BUSY))
        instance_page_show_toast (page, _("Stop Minecraft to change versions."));
      else
        instance_page_show_error (page, error);
      return;
    }

  g_autofree char *cache_dir = g_build_filename (g_get_user_cache_dir (), "nuvashalauncher", NULL);
  g_mkdir_with_parents (cache_dir, 0700);
  g_autofree char *zip_path = g_build_filename (cache_dir, "cf-pack-update-XXXXXX.zip", NULL);
  int fd = g_mkstemp_full (zip_path, 0, 0600);
  if (fd < 0)
    {
      g_clear_fd (&lock_fd, NULL);
      instance_page_show_toast (page, _("Pack could not be fetched"));
      return;
    }
  close (fd);

  CfModpackUpdate *up = g_new0 (CfModpackUpdate, 1);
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
    nuvashalauncher_downloads_add (NUVASHALAUNCHER_DOWNLOAD_MODPACK, name));
  nuvashalauncher_download_set_detail (up->download, _("Downloading modpack"));
  nuvashalauncher_instance_set_updating_modpack (page->instance, TRUE);

  nuvashalauncher_task_scope_release_when_done (
    nuvashalauncher_download_file_async (
      nuvashalauncher_downloads_get_service (), file->url, up->archive_path,
      file->sha1, G_CHECKSUM_SHA1, NULL, on_cf_update_zip_downloaded, up),
    nuvashalauncher_download_get_cancellable (up->download));
}
