/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "instance-page-private.h"
#include "app/application.h"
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
  NuvashaLauncherCatalogVersion *publication;
  char *archive_hash;
} ModpackUpdate;

static const NuvashaLauncherCatalogFile *
archive_file (const NuvashaLauncherCatalogVersion *version)
{
  const NuvashaLauncherCatalogFile *fallback = NULL;

  for (guint i = 0; i < version->files->len; i++)
    {
      const NuvashaLauncherCatalogFile *file = g_ptr_array_index (version->files, i);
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
        {
          instance_page_show_error (update->page, error);
          nuvashalauncher_application_notify_if_inactive (
            update->application, "modpack-update", _("Error"), error->message);
        }
    }
  else
    {
      instance_page_reload_pack_components (update->page);
      invalidate_directory_dependent_tabs (update->page);
      instance_page_show_toast (update->page, _("Modpack updated"));
      nuvashalauncher_application_notify_if_inactive (
        update->application, "modpack-update", _("Modpack updated"), NULL);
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
  nuvashalauncher_catalog_version_free (update->publication);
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
start_merge (ModpackUpdate *update)
{
  nuvashalauncher_task_scope_run_worker (
    nuvashalauncher_task_scope_new (NULL, nuvashalauncher_download_get_cancellable (update->download),
                                    on_merged, update),
    merge_thread, update, NULL);
}

static void
on_collision_confirmed (GObject *source, GAsyncResult *result, gpointer user_data)
{
  ModpackUpdate *update = user_data;
  const char *response = adw_alert_dialog_choose_finish (ADW_ALERT_DIALOG (source), result);

  if (g_strcmp0 (response, "update") == 0)
    {
      start_merge (update);
      return;
    }

  g_autoptr (GError) cancelled =
    g_error_new_literal (G_IO_ERROR, G_IO_ERROR_CANCELLED, "cancelled");
  finish_update (update, cancelled);
}

static void
collisions_thread (GTask *task, gpointer source G_GNUC_UNUSED,
                   gpointer data, GCancellable *cancellable)
{
  ModpackUpdate *update = data;
  g_autoptr (GError) error = NULL;
  GPtrArray *collisions =
    nuvashalauncher_modpack_list_collisions (update->directory, update->stage, cancellable, &error);

  if (collisions != NULL)
    g_task_return_pointer (task, collisions, (GDestroyNotify) g_ptr_array_unref);
  else
    g_task_return_error (task, g_steal_pointer (&error));
}

static void
on_collisions_checked (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer user_data)
{
  ModpackUpdate *update = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) collisions = g_task_propagate_pointer (G_TASK (result), &error);

  if (error != NULL)
    {
      finish_update (update, error);
      return;
    }

  if (collisions == NULL || collisions->len == 0 ||
      gtk_widget_get_root (GTK_WIDGET (update->page)) == NULL)
    {
      start_merge (update);
      return;
    }

  g_autoptr (GString) body = g_string_new (
    _("The following existing files will be replaced by the modpack update:"));
  g_string_append (body, "\n\n");
  guint shown = MIN (collisions->len, 8);
  for (guint i = 0; i < shown; i++)
    {
      g_string_append (body, g_ptr_array_index (collisions, i));
      if (i + 1 < shown)
        g_string_append_c (body, '\n');
    }
  if (collisions->len > shown)
    g_string_append (body, "\n…");

  AdwAlertDialog *dialog = ADW_ALERT_DIALOG (
    adw_alert_dialog_new (_("Overwrite existing files?"), body->str));
  adw_alert_dialog_add_responses (dialog,
                                  "cancel", _("Cancel"),
                                  "update", _("Update"),
                                  NULL);
  adw_alert_dialog_set_response_appearance (dialog, "update", ADW_RESPONSE_DESTRUCTIVE);
  adw_alert_dialog_set_default_response (dialog, "cancel");
  adw_alert_dialog_set_close_response (dialog, "cancel");
  adw_alert_dialog_choose (dialog, GTK_WIDGET (update->page),
                           nuvashalauncher_download_get_cancellable (update->download),
                           on_collision_confirmed, update);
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

  nuvashalauncher_task_scope_run_worker (
    nuvashalauncher_task_scope_new (NULL, nuvashalauncher_download_get_cancellable (update->download),
                                    on_collisions_checked, update),
    collisions_thread, update, NULL);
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

  g_autoptr (NuvashaLauncherModpackMetadata) meta =
    nuvashalauncher_modpack_metadata_read (update->directory);
  g_autoptr (GPtrArray) available = nuvashalauncher_modpack_optional_client_files (update->pack);
  g_autoptr (GPtrArray) chosen = g_ptr_array_new ();
  for (guint i = 0; meta != NULL && meta->files != NULL && i < available->len; i++)
    {
      NuvashaLauncherModpackFile *file = g_ptr_array_index (available, i);
      for (guint j = 0; j < meta->files->len; j++)
        {
          if (g_strcmp0 (g_ptr_array_index (meta->files, j), file->path) == 0)
            {
              g_ptr_array_add (chosen, file);
              break;
            }
        }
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

int
instance_page_lock_modpack_update (NuvashaLauncherInstancePage *page,
                                   const NuvashaLauncherCatalogFile *file)
{
  if (file == NULL || file->url == NULL || *file->url == '\0')
    {
      instance_page_show_toast (page, _("Pack could not be fetched"));
      return -1;
    }

  if (nuvashalauncher_launch_state_is_busy (nuvashalauncher_launcher_get_state (page->launcher)))
    {
      instance_page_show_toast (page, _("Stop Minecraft to change versions."));
      return -1;
    }
  if (nuvashalauncher_instance_has_file_changes (page->instance))
    {
      instance_page_show_toast (page, _("Wait for the current instance operation to finish."));
      return -1;
    }
  if (!g_list_store_find (nuvashalauncher_instance_manager_get_instances (page->manager),
                          page->instance, NULL))
    return -1;

  g_autoptr (GError) error = NULL;
  int lock_fd = nuvashalauncher_instance_lock_directory (page->instance, &error);
  if (lock_fd < 0)
    {
      if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_BUSY))
        instance_page_show_toast (page, _("Stop Minecraft to change versions."));
      else
        instance_page_show_error (page, error);
      return -1;
    }

  return lock_fd;
}

static void
start_modpack_update (NuvashaLauncherInstancePage *page,
                      NuvashaLauncherCatalogVersion *version)
{
  const NuvashaLauncherCatalogFile *file = archive_file (version);
  int lock_fd = instance_page_lock_modpack_update (page, file);
  if (lock_fd < 0)
    return;

  g_autofree char *directory = instance_string (page->instance, "directory");
  g_autofree char *parent = g_path_get_dirname (directory);
  g_autoptr (GError) error = NULL;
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

  update->publication = nuvashalauncher_catalog_version_copy (version);
  update->archive_hash = g_strdup (file->sha1);
  nuvashalauncher_task_scope_release_when_done (
    nuvashalauncher_download_file_dual_hash_async (
      nuvashalauncher_downloads_get_service (), file->url, update->archive,
      file->sha1, G_CHECKSUM_SHA1, file->sha512, G_CHECKSUM_SHA512,
      MIN (nuvashalauncher_modpack_get_file_limit (),
           (goffset) nuvashalauncher_modpack_get_content_limit ()),
      NULL, on_archive_downloaded, update),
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

static NuvashaLauncherCatalogVersion *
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
  NuvashaLauncherCatalogVersion *version = selected_version (picker);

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
  g_autoptr (NuvashaLauncherModpackMetadata) meta =
    nuvashalauncher_modpack_metadata_read (directory);
  g_clear_pointer (&picker->installed_id, g_free);
  if (meta != NULL)
    picker->installed_id = g_strdup (meta->version_id);

  for (GtkWidget *row = gtk_widget_get_first_child (GTK_WIDGET (picker->list));
       row != NULL; row = gtk_widget_get_next_sibling (row))
    {
      NuvashaLauncherCatalogVersion *version = g_object_get_data (G_OBJECT (row), "pack-version");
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

static void
on_apply_clicked (GtkButton *button G_GNUC_UNUSED, AdwDialog *dialog)
{
  ModpackPicker *picker = g_object_get_data (G_OBJECT (dialog), "modpack-picker");
  if (picker == NULL)
    return;

  g_autoptr (NuvashaLauncherInstancePage) page = g_weak_ref_get (&picker->page);
  NuvashaLauncherCatalogVersion *version = selected_version (picker);
  if (page == NULL || page->instance == NULL || version == NULL ||
      g_strcmp0 (version->version_id, picker->installed_id) == 0 ||
      nuvashalauncher_instance_is_updating_modpack (page->instance))
    return;

  if (picker->is_curseforge)
    instance_page_start_cf_modpack_update (page, picker->project_id, version);
  else
    start_modpack_update (page, version);
}

static void
add_version_row (ModpackPicker *picker, NuvashaLauncherCatalogVersion *version)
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
                          nuvashalauncher_catalog_version_copy (version),
                          (GDestroyNotify) nuvashalauncher_catalog_version_free);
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
      NuvashaLauncherCatalogVersion *version = g_ptr_array_index (versions, i - 1);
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
    g_ptr_array_new_with_free_func ((GDestroyNotify) nuvashalauncher_catalog_version_free);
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
  g_autoptr (NuvashaLauncherModpackMetadata) meta =
    nuvashalauncher_modpack_metadata_read (directory);
  if (meta == NULL || meta->project_id == NULL || *meta->project_id == '\0')
    return;
  gboolean is_cf = g_strcmp0 (meta->provider, "CurseForge") == 0;

  g_autoptr (GCancellable) cancellable = g_cancellable_new ();
  const char *pack_name = (meta->name != NULL && *meta->name != '\0') ? meta->name : NULL;
  g_autofree char *fallback_name = pack_name == NULL ? instance_string (page->instance, "name") : NULL;
  AdwDialog *dialog = nuvashalauncher_modrinth_version_picker_open (
    GTK_WIDGET (page), pack_name != NULL ? pack_name : fallback_name,
    cancellable, &page->modpack_picker);
  if (dialog == NULL)
    return;

  ModpackPicker *picker = g_new0 (ModpackPicker, 1);
  g_weak_ref_init (&picker->page, page);
  picker->cancellable = g_steal_pointer (&cancellable);
  picker->dialog = g_object_ref (dialog);
  picker->project_id = g_strdup (meta->project_id);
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
  g_autoptr (NuvashaLauncherModpackMetadata) meta =
    nuvashalauncher_modpack_metadata_read (directory);
  if (meta == NULL || meta->project_id == NULL || *meta->project_id == '\0')
    return NULL;

  GtkWidget *row = adw_action_row_new ();
  GtkWidget *arrow = gtk_image_new_from_icon_name ("go-next-symbolic");
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row), _("Modpack Versions"));
  gtk_list_box_row_set_activatable (GTK_LIST_BOX_ROW (row), TRUE);
  adw_action_row_add_suffix (ADW_ACTION_ROW (row), arrow);
  g_signal_connect_object (row, "activated", G_CALLBACK (open_version_picker), page, 0);
  return row;
}
