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
#include "util/errors.h"
#include "widgets/modrinth-browser-ui.h"

#include <glib/gstdio.h>
#include <unistd.h>

typedef struct
{
  NuvashaLauncherInstancePage *page;
  GApplication *application;
  int lock_fd;
  NuvashaLauncherDownload *download;
  char *directory;
  char *workspace;
  char *archive;
  char *stage;
  NuvashaLauncherModpack *pack;
  NuvashaLauncherModrinthVersion *publication;
  char *archive_hash;
} ModpackUpdate;

static const NuvashaLauncherModrinthFile *
archive_file (const NuvashaLauncherModrinthVersion *version)
{
  const NuvashaLauncherModrinthFile *fallback = NULL;

  for (guint i = 0; i < version->files->len; i++)
    {
      const NuvashaLauncherModrinthFile *file = g_ptr_array_index (version->files, i);
      if (file->filename == NULL || !g_str_has_suffix (file->filename, ".mrpack") ||
          file->sha1 == NULL || file->sha512 == NULL ||
          !nuvashalauncher_modpack_download_url_allowed (file->url))
        continue;
      if (file->primary)
        return file;
      if (fallback == NULL)
        fallback = file;
    }
  return fallback;
}

static void
finish_update (ModpackUpdate *update, GError *error)
{
  g_clear_fd (&update->lock_fd, NULL);
  nuvashalauncher_instance_set_updating_modpack (update->page->instance, FALSE);
  if (error != NULL)
    {
      if (!nuvashalauncher_error_is_cancelled (error))
        instance_page_show_error (update->page, error);
    }
  else
    {
      instance_page_reload_pack_components (update->page);
      invalidate_directory_dependent_tabs (update->page);
      instance_page_show_toast (update->page, _("Modpack updated"));
    }
  if (update->stage != NULL)
    nuvashalauncher_task_scope_release_when_done (
      nuvashalauncher_fs_remove_tree_async (update->stage, NULL, NULL), NULL);
  nuvashalauncher_task_scope_release_when_done (
    nuvashalauncher_fs_remove_tree_async (update->workspace, NULL, NULL), NULL);
  g_application_release (update->application);
  g_object_unref (update->application);
  nuvashalauncher_download_finish (update->download);
  g_object_unref (update->download);
  g_object_unref (update->page);
  g_clear_pointer (&update->pack, nuvashalauncher_modpack_free);
  nuvashalauncher_modrinth_version_free (update->publication);
  g_free (update->archive_hash);
  g_free (update->stage);
  g_free (update->archive);
  g_free (update->workspace);
  g_free (update->directory);
  g_free (update);
}

static void
merge_thread (GTask *task, gpointer source G_GNUC_UNUSED,
              gpointer data, GCancellable *cancellable)
{
  ModpackUpdate *update = data;
  g_autoptr (GError) error = NULL;
  if (nuvashalauncher_modpack_merge_instance (update->directory, update->stage, cancellable, &error))
    g_task_return_boolean (task, TRUE);
  else
    g_task_return_error (task, g_steal_pointer (&error));
}

static void
on_merged (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer user_data)
{
  ModpackUpdate *update = user_data;
  g_autoptr (GError) error = NULL;
  if (g_task_propagate_boolean (G_TASK (result), &error))
    {
      g_autofree char *stage = g_steal_pointer (&update->stage);
      nuvashalauncher_modpack_commit_update (update->page->manager, update->page->instance,
                                            update->pack, update->directory, stage, &error);
    }
  finish_update (update, error);
}

static void
on_staged (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer user_data)
{
  ModpackUpdate *update = user_data;
  g_autoptr (GError) error = NULL;
  update->stage = g_task_propagate_pointer (G_TASK (result), &error);
  if (update->stage == NULL)
    {
      finish_update (update, error);
      return;
    }

  if (!nuvashalauncher_modpack_link_publication (
        update->stage, update->archive_hash, update->publication, &error))
    {
      finish_update (update, error);
      return;
    }

  g_autoptr (GTask) task = g_task_new (NULL,
    nuvashalauncher_download_get_cancellable (update->download), on_merged, update);
  g_task_set_task_data (task, update, NULL);
  g_task_run_in_thread (task, merge_thread);
}

static void
on_archive_parsed (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer user_data)
{
  ModpackUpdate *update = user_data;
  g_autoptr (GError) error = NULL;
  update->pack = nuvashalauncher_modpack_new_from_zip_finish (result, &error);
  if (update->pack == NULL || !nuvashalauncher_modpack_resolve (update->pack, &error))
    {
      finish_update (update, error);
      return;
    }

  g_autoptr (GKeyFile) record = nuvashalauncher_modpack_read_inventory (update->directory);
  g_auto (GStrv) paths = record != NULL
    ? g_key_file_get_string_list (record, "Modpack", "files", NULL, NULL) : NULL;
  g_autoptr (GPtrArray) available = nuvashalauncher_modpack_optional_client_files (update->pack);
  g_autoptr (GPtrArray) chosen = g_ptr_array_new ();
  for (guint i = 0; paths != NULL && i < available->len; i++)
    {
      NuvashaLauncherModpackFile *file = g_ptr_array_index (available, i);
      if (g_strv_contains ((const char * const *) paths, file->path))
        g_ptr_array_add (chosen, file);
    }

  nuvashalauncher_download_set_detail (update->download, _("Preparing modpack update"));
  nuvashalauncher_task_scope_release_when_done (
    nuvashalauncher_modpack_stage_async (update->pack, update->directory, chosen,
                                         on_staged, update),
    nuvashalauncher_download_get_cancellable (update->download));
}

static void
on_archive_downloaded (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer user_data)
{
  ModpackUpdate *update = user_data;
  g_autoptr (GError) error = NULL;
  if (!nuvashalauncher_download_file_finish (result, &error))
    {
      finish_update (update, error);
      return;
    }

  nuvashalauncher_task_scope_release_when_done (
    nuvashalauncher_modpack_new_from_zip_async (update->archive, on_archive_parsed, update),
    nuvashalauncher_download_get_cancellable (update->download));
}

static void
start_modpack_update (NuvashaLauncherInstancePage *page,
                      NuvashaLauncherModrinthVersion *version)
{
  const NuvashaLauncherModrinthFile *file = archive_file (version);
  if (file == NULL)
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

  g_autofree char *directory = instance_string (page->instance, "directory");
  g_autofree char *parent = g_path_get_dirname (directory);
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

  g_autofree char *workspace = nuvashalauncher_fs_make_temporary_directory (
    parent, ".nuvasha-update-XXXXXX", &error);
  if (workspace == NULL)
    {
      g_clear_fd (&lock_fd, NULL);
      instance_page_show_error (page, error);
      return;
    }

  ModpackUpdate *update = g_new0 (ModpackUpdate, 1);
  update->lock_fd = lock_fd;
  update->page = g_object_ref (page);
  update->application = g_object_ref (g_application_get_default ());
  g_application_hold (update->application);
  update->directory = g_steal_pointer (&directory);
  update->workspace = g_steal_pointer (&workspace);
  update->archive = g_build_filename (update->workspace, "pack.mrpack", NULL);
  update->download = g_object_ref (nuvashalauncher_downloads_add (
    NUVASHALAUNCHER_DOWNLOAD_MODPACK, version->name));
  nuvashalauncher_instance_set_updating_modpack (page->instance, TRUE);

  update->publication = nuvashalauncher_modrinth_version_copy (version);
  update->archive_hash = g_strdup (file->sha1);
  nuvashalauncher_task_scope_release_when_done (
    nuvashalauncher_download_file_dual_hash_async (
      nuvashalauncher_downloads_get_service (), file->url, update->archive,
      file->sha1, G_CHECKSUM_SHA1, file->sha512, G_CHECKSUM_SHA512,
      (goffset) nuvashalauncher_modpack_get_content_limit (), NULL, on_archive_downloaded, update),
    nuvashalauncher_download_get_cancellable (update->download));
}


#define MODPACK_VERSION_BATCH_SIZE 25

typedef struct
{
  GWeakRef page;
  GCancellable *cancellable;
  AdwDialog *dialog;
  char *project_id;
  char *installed_id;
  gboolean is_curseforge;
  GPtrArray *versions;
  guint loaded;
  gboolean appending;
  GtkListBox *list;
  GtkWidget *update_button;
  GtkWidget *spinner;
  GtkLabel *button_label;
  GtkLabel *message;
} ModpackPicker;

static void
modpack_picker_free (gpointer data)
{
  ModpackPicker *picker = data;
  g_weak_ref_clear (&picker->page);
  g_clear_object (&picker->dialog);
  g_object_unref (picker->cancellable);
  g_free (picker->project_id);
  g_free (picker->installed_id);
  g_clear_pointer (&picker->versions, g_ptr_array_unref);
  g_free (picker);
}

static NuvashaLauncherModrinthVersion *
selected_version (ModpackPicker *picker)
{
  GtkListBoxRow *row = gtk_list_box_get_selected_row (picker->list);
  return row != NULL ? g_object_get_data (G_OBJECT (row), "pack-version") : NULL;
}

static void
refresh_picker (ModpackPicker *picker)
{
  g_autoptr (NuvashaLauncherInstancePage) page = g_weak_ref_get (&picker->page);
  if (page == NULL || page->instance == NULL)
    return;

  gboolean updating = nuvashalauncher_instance_is_updating_modpack (page->instance);
  gboolean busy = nuvashalauncher_launch_state_is_busy (
    nuvashalauncher_launcher_get_state (page->launcher));
  NuvashaLauncherModrinthVersion *version = selected_version (picker);

  gtk_widget_set_sensitive (GTK_WIDGET (picker->list), !updating);
  gtk_widget_set_sensitive (picker->update_button, !updating && !busy &&
                            version != NULL &&
                            g_strcmp0 (version->version_id, picker->installed_id) != 0);
  gtk_widget_set_visible (picker->spinner, updating);
  gtk_label_set_text (picker->button_label, updating ? _("Updating…") : _("Update"));
  gtk_label_set_text (picker->message, _("Stop Minecraft to change versions."));
  gtk_widget_set_visible (GTK_WIDGET (picker->message), busy && !updating);
}

static void
refresh_installed_version (ModpackPicker *picker, NuvashaLauncherInstance *instance)
{
  g_autofree char *directory = instance_string (instance, "directory");
  g_autoptr (GKeyFile) record = nuvashalauncher_modpack_read_inventory (directory);
  g_clear_pointer (&picker->installed_id, g_free);
  if (record != NULL)
    picker->installed_id = g_key_file_get_string (record, "Modpack", "publication-id", NULL);

  for (GtkWidget *row = gtk_widget_get_first_child (GTK_WIDGET (picker->list));
       row != NULL; row = gtk_widget_get_next_sibling (row))
    {
      NuvashaLauncherModrinthVersion *version = g_object_get_data (G_OBJECT (row), "pack-version");
      GtkWidget *label = g_object_get_data (G_OBJECT (row), "installed-label");
      gtk_widget_set_visible (label, g_strcmp0 (version->version_id, picker->installed_id) == 0);
    }
}

static void
on_picker_update_state (NuvashaLauncherInstance *instance, GParamSpec *property G_GNUC_UNUSED,
                        AdwDialog *dialog)
{
  ModpackPicker *picker = g_object_get_data (G_OBJECT (dialog), "modpack-picker");
  if (picker == NULL || gtk_widget_in_destruction (GTK_WIDGET (dialog)))
    return;

  if (!nuvashalauncher_instance_is_updating_modpack (instance))
    refresh_installed_version (picker, instance);
  refresh_picker (picker);
}

static void
on_picker_launch_state (NuvashaLauncher *launcher G_GNUC_UNUSED,
                        NuvashaLauncherLaunchState state G_GNUC_UNUSED,
                        const char *detail G_GNUC_UNUSED, AdwDialog *dialog)
{
  ModpackPicker *picker = g_object_get_data (G_OBJECT (dialog), "modpack-picker");
  if (picker != NULL && !gtk_widget_in_destruction (GTK_WIDGET (dialog)))
    refresh_picker (picker);
}

static void
on_selection_changed (GtkListBox *list, GtkListBoxRow *row G_GNUC_UNUSED, AdwDialog *dialog)
{
  /* GtkListBox emits row-selected when it removes the selected row in dispose. */
  if (gtk_widget_in_destruction (GTK_WIDGET (list)) ||
      gtk_widget_in_destruction (GTK_WIDGET (dialog)))
    return;

  ModpackPicker *picker = g_object_get_data (G_OBJECT (dialog), "modpack-picker");
  if (picker != NULL)
    refresh_picker (picker);
}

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
    g_autoptr (GKeyFile) prev_record = nuvashalauncher_modpack_read_inventory (up->directory);
    g_auto (GStrv) prev_files = prev_record != NULL
      ? g_key_file_get_string_list (prev_record, "Modpack", "files", NULL, NULL) : NULL;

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

    if (prev_files != NULL)
      {
        for (guint i = 0; prev_files[i] != NULL; i++)
          {
            const char *rel = prev_files[i];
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

  g_autoptr (GKeyFile) record = g_key_file_new ();
  g_key_file_set_string (record, "Modpack", "provider", "CurseForge");
  g_key_file_set_string (record, "Modpack", "project-id", up->project_id);
  g_key_file_set_string (record, "Modpack", "publication-id", up->version_id);
  if (up->version_name != NULL && *up->version_name != '\0')
    g_key_file_set_string (record, "Modpack", "publication-version", up->version_name);
  if (new_pack_files->len > 0)
    g_key_file_set_string_list (record, "Modpack", "files",
                                (const char *const *) new_pack_files->pdata,
                                new_pack_files->len);
  g_autofree char *inv_path =
    g_build_filename (up->directory, NUVASHALAUNCHER_MODPACK_INVENTORY_FILE, NULL);
  g_key_file_save_to_file (record, inv_path, NULL);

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
                "modpack-name",
                (up->pack->name != NULL && *up->pack->name != '\0') ? up->pack->name : NULL,
                "modpack-version-id",
                (up->pack->version != NULL && *up->pack->version != '\0')
                  ? up->pack->version : up->version_name,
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

static void
start_cf_modpack_update (NuvashaLauncherInstancePage *page,
                         const char *project_id,
                         NuvashaLauncherModrinthVersion *version)
{
  NuvashaLauncherModrinthFile *file = nuvashalauncher_modrinth_version_primary_file (version);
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

static void
on_apply_clicked (GtkButton *button G_GNUC_UNUSED, AdwDialog *dialog)
{
  ModpackPicker *picker = g_object_get_data (G_OBJECT (dialog), "modpack-picker");
  if (picker == NULL)
    return;

  g_autoptr (NuvashaLauncherInstancePage) page = g_weak_ref_get (&picker->page);
  NuvashaLauncherModrinthVersion *version = selected_version (picker);
  if (page == NULL || page->instance == NULL || version == NULL ||
      g_strcmp0 (version->version_id, picker->installed_id) == 0 ||
      nuvashalauncher_instance_is_updating_modpack (page->instance))
    return;

  if (picker->is_curseforge)
    start_cf_modpack_update (page, picker->project_id, version);
  else
    start_modpack_update (page, version);
}

static void
add_version_row (ModpackPicker *picker, NuvashaLauncherModrinthVersion *version)
{
  AdwActionRow *row = ADW_ACTION_ROW (adw_action_row_new ());
  g_autofree char *title = nuvashalauncher_modrinth_modpack_version_title (version);
  adw_preferences_row_set_use_markup (ADW_PREFERENCES_ROW (row), FALSE);
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row), title);
  if (g_strcmp0 (version->name, version->version_number) != 0)
    adw_action_row_set_subtitle (row, version->name);
  nuvashalauncher_modrinth_add_version_badge (row, version->version_type);
  nuvashalauncher_ui_compact_version_row (row);

  GtkWidget *installed = gtk_label_new (g_dpgettext2 (NULL, "modpack version", "Installed"));
  gtk_widget_add_css_class (installed, "dim-label");
  adw_action_row_add_suffix (row, installed);
  g_object_set_data (G_OBJECT (row), "installed-label", installed);
  g_object_set_data_full (G_OBJECT (row), "pack-version",
                          nuvashalauncher_modrinth_version_copy (version),
                          (GDestroyNotify) nuvashalauncher_modrinth_version_free);
  gtk_widget_set_visible (installed, g_strcmp0 (version->version_id, picker->installed_id) == 0);
  gtk_list_box_append (picker->list, GTK_WIDGET (row));
}

static void
append_version_batch (ModpackPicker *picker)
{
  if (picker->appending)
    return;

  picker->appending = TRUE;
  guint end = MIN (picker->loaded + MODPACK_VERSION_BATCH_SIZE, picker->versions->len);
  for (; picker->loaded < end; picker->loaded++)
    add_version_row (picker, g_ptr_array_index (picker->versions, picker->loaded));
  picker->appending = FALSE;
}

static void
on_version_scroll (GtkAdjustment *adjustment, AdwDialog *dialog)
{
  ModpackPicker *picker = g_object_get_data (G_OBJECT (dialog), "modpack-picker");
  if (picker == NULL || gtk_widget_in_destruction (GTK_WIDGET (dialog)) ||
      g_cancellable_is_cancelled (picker->cancellable) || picker->loaded == picker->versions->len)
    return;

  double bottom = gtk_adjustment_get_value (adjustment) + gtk_adjustment_get_page_size (adjustment);
  if (bottom >= gtk_adjustment_get_upper (adjustment) - 120.0)
    append_version_batch (picker);
}

static void
populate_picker (ModpackPicker *picker, GPtrArray *versions, NuvashaLauncherInstancePage *page)
{
  g_autoptr (AdwDialog) dialog = g_steal_pointer (&picker->dialog);
  AdwToolbarView *toolbar = ADW_TOOLBAR_VIEW (adw_dialog_get_child (dialog));
  picker->list = GTK_LIST_BOX (gtk_list_box_new ());
  GtkScrolledWindow *scroll = nuvashalauncher_modrinth_version_picker_set_list (dialog, picker->list);
  picker->versions = g_ptr_array_ref (versions);
  refresh_installed_version (picker, page->instance);
  append_version_batch (picker);

  GtkWidget *footer = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  gtk_widget_set_margin_top (footer, 12);
  gtk_widget_set_margin_bottom (footer, 12);
  gtk_widget_set_margin_start (footer, 12);
  gtk_widget_set_margin_end (footer, 12);
  picker->message = GTK_LABEL (gtk_label_new (NULL));
  gtk_label_set_wrap (picker->message, TRUE);
  gtk_label_set_xalign (picker->message, 0);
  gtk_widget_set_hexpand (GTK_WIDGET (picker->message), TRUE);
  gtk_box_append (GTK_BOX (footer), GTK_WIDGET (picker->message));

  GtkWidget *button_content = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  picker->spinner = adw_spinner_new ();
  picker->button_label = GTK_LABEL (gtk_label_new (NULL));
  gtk_box_append (GTK_BOX (button_content), picker->spinner);
  gtk_box_append (GTK_BOX (button_content), GTK_WIDGET (picker->button_label));
  picker->update_button = gtk_button_new ();
  gtk_button_set_child (GTK_BUTTON (picker->update_button), button_content);
  gtk_widget_set_halign (picker->update_button, GTK_ALIGN_END);
  gtk_widget_set_hexpand (picker->update_button, TRUE);
  gtk_widget_add_css_class (picker->update_button, "suggested-action");
  gtk_box_append (GTK_BOX (footer), picker->update_button);
  adw_toolbar_view_add_bottom_bar (toolbar, footer);

  g_object_set_data_full (G_OBJECT (dialog), "modpack-picker", picker, modpack_picker_free);
  g_signal_connect_object (picker->list, "row-selected",
                           G_CALLBACK (on_selection_changed), dialog, 0);
  g_signal_connect_object (picker->update_button, "clicked",
                           G_CALLBACK (on_apply_clicked), dialog, 0);
  g_signal_connect_object (page->instance, "notify::updating-modpack",
                           G_CALLBACK (on_picker_update_state), dialog, 0);
  g_signal_connect_object (page->launcher, "state", G_CALLBACK (on_picker_launch_state), dialog, 0);
  GtkAdjustment *position = gtk_scrolled_window_get_vadjustment (scroll);
  g_signal_connect_object (position, "value-changed", G_CALLBACK (on_version_scroll), dialog, 0);
  refresh_picker (picker);
}

static void
on_versions_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer user_data)
{
  ModpackPicker *picker = user_data;
  g_autoptr (GPtrArray) versions = nuvashalauncher_modrinth_versions_finish (result, NULL);
  g_autoptr (NuvashaLauncherInstancePage) page = g_weak_ref_get (&picker->page);
  if (page == NULL || page->instance == NULL || g_cancellable_is_cancelled (picker->cancellable))
    {
      modpack_picker_free (picker);
      return;
    }

  for (guint i = versions != NULL ? versions->len : 0; i > 0; i--)
    {
      NuvashaLauncherModrinthVersion *version = g_ptr_array_index (versions, i - 1);
      if (g_strcmp0 (version->project_id, picker->project_id) != 0 || archive_file (version) == NULL)
        g_ptr_array_remove_index (versions, i - 1);
    }

  if (versions == NULL || versions->len == 0)
    {
      nuvashalauncher_modrinth_version_picker_show_empty (picker->dialog, NULL,
        versions == NULL ? _("Could not load versions. Try again.") : _("No versions available"));
      modpack_picker_free (picker);
      return;
    }

  populate_picker (picker, versions, page);
}

static void
on_cf_versions_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer user_data)
{
  ModpackPicker *picker = user_data;
  g_autoptr (GPtrArray) cf_files = nuvashalauncher_curseforge_files_finish (result, NULL);
  g_autoptr (NuvashaLauncherInstancePage) page = g_weak_ref_get (&picker->page);
  if (page == NULL || page->instance == NULL || g_cancellable_is_cancelled (picker->cancellable))
    {
      modpack_picker_free (picker);
      return;
    }

  g_autoptr (GPtrArray) versions =
    g_ptr_array_new_with_free_func ((GDestroyNotify) nuvashalauncher_modrinth_version_free);
  if (cf_files != NULL)
    {
      for (guint i = 0; i < cf_files->len; i++)
        {
          NuvashaLauncherCurseforgeFile *f = g_ptr_array_index (cf_files, i);
          if (f->download_url == NULL || f->download_url[0] == '\0')
            continue;
          g_ptr_array_add (versions, nuvashalauncher_curseforge_file_to_modrinth_version (f));
        }
    }

  if (versions->len == 0)
    {
      nuvashalauncher_modrinth_version_picker_show_empty (picker->dialog, NULL,
        cf_files == NULL ? _("Could not load versions. Try again.") : _("No versions available"));
      modpack_picker_free (picker);
      return;
    }

  populate_picker (picker, versions, page);
}

static void
open_version_picker (AdwActionRow *row G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherInstancePage *page = user_data;
  g_autofree char *directory = instance_string (page->instance, "directory");
  g_autoptr (GKeyFile) record = nuvashalauncher_modpack_read_inventory (directory);
  g_autofree char *project = record != NULL
    ? g_key_file_get_string (record, "Modpack", "project-id", NULL) : NULL;
  if (project == NULL || *project == '\0')
    return;
  g_autofree char *provider = record != NULL
    ? g_key_file_get_string (record, "Modpack", "provider", NULL) : NULL;
  gboolean is_cf = g_strcmp0 (provider, "CurseForge") == 0;

  g_autoptr (GCancellable) cancellable = g_cancellable_new ();
  g_autofree char *name = instance_string (page->instance, "modpack-name");
  AdwDialog *dialog = nuvashalauncher_modrinth_version_picker_open (
    GTK_WIDGET (page), name, cancellable, &page->modpack_picker);
  if (dialog == NULL)
    return;

  ModpackPicker *picker = g_new0 (ModpackPicker, 1);
  g_weak_ref_init (&picker->page, page);
  picker->cancellable = g_steal_pointer (&cancellable);
  picker->dialog = g_object_ref (dialog);
  picker->project_id = g_steal_pointer (&project);
  picker->is_curseforge = is_cf;
  if (is_cf)
    {
      guint mod_id = (guint) g_ascii_strtoll (picker->project_id, NULL, 10);
      nuvashalauncher_task_scope_release_when_done (
        nuvashalauncher_curseforge_files_async (mod_id, NULL, NULL, on_cf_versions_ready, picker),
        picker->cancellable);
    }
  else
    {
      nuvashalauncher_task_scope_release_when_done (
        nuvashalauncher_modrinth_modpack_versions_async (picker->project_id, on_versions_ready, picker),
        picker->cancellable);
    }
}

GtkWidget *
instance_page_modpack_action_new (NuvashaLauncherInstancePage *page)
{
  g_autofree char *directory = instance_string (page->instance, "directory");
  g_autoptr (GKeyFile) record = nuvashalauncher_modpack_read_inventory (directory);
  g_autofree char *project = record != NULL
    ? g_key_file_get_string (record, "Modpack", "project-id", NULL) : NULL;
  if (project == NULL || *project == '\0')
    return NULL;

  GtkWidget *row = adw_action_row_new ();
  GtkWidget *arrow = gtk_image_new_from_icon_name ("go-next-symbolic");
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row), _("Modpack Versions"));
  gtk_list_box_row_set_activatable (GTK_LIST_BOX_ROW (row), TRUE);
  adw_action_row_add_suffix (ADW_ACTION_ROW (row), arrow);
  g_signal_connect_object (row, "activated", G_CALLBACK (open_version_picker), page, 0);
  return row;
}
