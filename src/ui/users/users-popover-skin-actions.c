/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Skin import, export, removal, and selection handlers. */
#include "users-popover-skin-private.h"
#include "app/errors.h"
#include "util/fs.h"
#include "util/i18n.h"
#include "widgets/ui-feedback.h"

typedef struct {
  GFile *source_file;
  char *directory;
} SkinImportJob;

typedef struct {
  GFile *file;
  GdkTexture *skin;
} SkinImportResult;

static void
skin_import_job_free (gpointer data)
{
  SkinImportJob *job = data;

  if (job == NULL)
    return;

  g_clear_object (&job->source_file);
  g_free (job->directory);
  g_free (job);
}

static void
skin_import_result_free (SkinImportResult *res)
{
  if (res == NULL)
    return;

  g_clear_object (&res->file);
  g_clear_object (&res->skin);
  g_free (res);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC (SkinImportResult, skin_import_result_free)

static void
show_skin_import_error (NuvashaLauncherSkinMenu *menu, const GError *error)
{
  if (error == NULL || menu->closed ||
      nuvashalauncher_error_is_cancelled (error) ||
      g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_CANCELLED) ||
      g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
    return;

  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA))
    {
      AdwAlertDialog *alert = ADW_ALERT_DIALOG (
        adw_alert_dialog_new (_("Invalid skin"),
                              _("Skin images must be 64x64 or 64x32 PNG files")));
      adw_alert_dialog_set_heading_use_markup (alert, FALSE);
      adw_alert_dialog_set_body_use_markup (alert, FALSE);
      adw_alert_dialog_add_response (alert, "ok", _("OK"));
      adw_alert_dialog_set_close_response (alert, "ok");
      adw_dialog_present (ADW_DIALOG (alert), GTK_WIDGET (menu->dialog));
      return;
    }

  nuvashalauncher_ui_show_error (GTK_WIDGET (menu->dialog), _("Invalid skin"), error);
}

static void
skin_import_worker (GTask        *task,
                    gpointer      source_object G_GNUC_UNUSED,
                    gpointer      task_data,
                    GCancellable *cancellable)
{
  static const guint8 png_signature[] = { 0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a };
  SkinImportJob *job = task_data;
  g_autoptr (GError) error = NULL;
  guint8 signature[sizeof png_signature];
  gsize read = 0;

  g_autoptr (GFileInputStream) stream = g_file_read (job->source_file, cancellable, &error);
  if (stream == NULL ||
      !g_input_stream_read_all (G_INPUT_STREAM (stream), signature, sizeof signature,
                                &read, cancellable, &error))
    {
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  if (read != sizeof signature || memcmp (signature, png_signature, sizeof signature) != 0)
    {
      g_task_return_new_error_literal (task, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                                       _("Skin images must be 64x64 or 64x32 PNG files"));
      return;
    }

  g_autoptr (GdkTexture) skin = gdk_texture_new_from_file (job->source_file, &error);
  if (skin == NULL)
    {
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  if (gdk_texture_get_width (skin) != 64 ||
      (gdk_texture_get_height (skin) != 32 && gdk_texture_get_height (skin) != 64))
    {
      g_task_return_new_error_literal (task, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                                       _("Skin images must be 64x64 or 64x32 PNG files"));
      return;
    }

  g_autofree char *source_basename = g_file_get_basename (job->source_file);
  if (source_basename == NULL)
    {
      g_task_return_new_error_literal (task, G_IO_ERROR, G_IO_ERROR_INVALID_FILENAME,
                                       "Skin file has no basename");
      return;
    }

  if (!nuvashalauncher_fs_make_directory (job->directory, 0755, &error))
    {
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  g_autofree char *destination_basename = unique_skin_filename (job->directory, source_basename);
  g_autofree char *destination_path = g_build_filename (job->directory, destination_basename, NULL);
  g_autoptr (GFile) destination = g_file_new_for_path (destination_path);
  if (!nuvashalauncher_fs_copy_file (job->source_file, destination, G_FILE_COPY_OVERWRITE,
                                     cancellable, &error))
    {
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  SkinImportResult *res = g_new0 (SkinImportResult, 1);
  res->file = g_steal_pointer (&destination);
  res->skin = g_steal_pointer (&skin);
  g_task_return_pointer (task, res, (GDestroyNotify) skin_import_result_free);
}

static void
on_skin_import_done (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer user_data)
{
  g_autoptr (NuvashaLauncherSkinMenu) menu = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (SkinImportResult) imported = g_task_propagate_pointer (G_TASK (result), &error);

  if (imported == NULL)
    {
      show_skin_import_error (menu, error);
      return;
    }

  /* Imported files are immediately usable as the row's preview. Uploading
   * is intentionally separate from choosing a local skin. */
  g_autoptr (GdkTexture) face = face_texture (imported->skin);
  if (!menu->closed && face != NULL)
    {
      g_autofree char *uri = g_file_get_uri (imported->file);
      g_autofree char *basename = g_file_get_basename (imported->file);
      g_autofree char *display_name = skin_display_name (basename);

      gtk_image_set_from_paintable (menu->image, GDK_PAINTABLE (face));
      skin_menu_add_item (menu, display_name, uri, 0);
      gtk_single_selection_set_selected (menu->skin_selection, 0);
    }
}

static void
on_skin_file_chosen (GObject *source, GAsyncResult *result, gpointer user_data)
{
  g_autoptr (NuvashaLauncherSkinMenu) menu = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GFile) file = gtk_file_dialog_open_finish (GTK_FILE_DIALOG (source), result, &error);

  if (file == NULL)
    {
      show_skin_import_error (menu, error);
      return;
    }

  if (menu->closed)
    return;

  SkinImportJob *job = g_new0 (SkinImportJob, 1);
  job->source_file = g_steal_pointer (&file);
  job->directory = skin_directory_path ();

  GCancellable *cancellable = menu->cancellable;
  g_autoptr (GTask) task = g_task_new (NULL, cancellable,
                                       on_skin_import_done, g_steal_pointer (&menu));
  g_task_set_task_data (task, job, skin_import_job_free);
  g_task_run_in_thread (task, skin_import_worker);
}

void
skin_menu_on_import_clicked (GtkButton *button, gpointer user_data)
{
  NuvashaLauncherSkinMenu *source = user_data;
  GtkFileDialog *dialog = gtk_file_dialog_new ();
  GtkRoot *root = gtk_widget_get_root (GTK_WIDGET (button));
  g_autoptr (GtkFileFilter) filter = gtk_file_filter_new ();
  g_autoptr (GFile) home = g_file_new_for_path (g_get_home_dir ());

  gtk_file_dialog_set_initial_folder (dialog, home);
  gtk_file_filter_set_name (filter, _("PNG skin texture"));
  gtk_file_filter_add_mime_type (filter, "image/png");
  gtk_file_dialog_set_default_filter (dialog, filter);
  gtk_file_dialog_open (dialog, GTK_WINDOW (root), NULL,
                        on_skin_file_chosen, g_object_ref (source));
  g_object_unref (dialog);
}

static void
remove_skin_item (NuvashaLauncherSkinMenu *menu, NuvashaLauncherSkinItem *item)
{
  const char *url = nuvashalauncher_skin_item_get_url (item);
  g_autofree char *path = NULL;
  guint pos = 0;

  if (url != NULL && g_str_has_prefix (url, "file://"))
    {
      g_autoptr (GFile) file = g_file_new_for_uri (url);
      path = g_file_get_path (file);
    }
  if (path != NULL)
    {
      g_autoptr (GError) error = NULL;
      if (!nuvashalauncher_fs_unlink (path, &error))
        {
          skin_menu_show_error (menu, error);
          return;
        }
    }
  if (url != NULL)
    g_hash_table_add (menu->deleted_skin_ids, skin_name_for_url (url));

  menu->skin_dirty = TRUE;

  if (g_list_store_find (menu->skin_store, item, &pos))
    g_list_store_remove (menu->skin_store, pos);

  {
    guint n_items = g_list_model_get_n_items (G_LIST_MODEL (menu->skin_store));

    if (n_items > 0)
      gtk_single_selection_set_selected (menu->skin_selection,
                                         pos < n_items ? pos : n_items - 1);
    else
      {
        gtk_single_selection_set_selected (menu->skin_selection,
                                           GTK_INVALID_LIST_POSITION);
        if (menu->account != NULL)
          g_clear_pointer (&menu->account->avatar_url, g_free);
        if (menu->remove_button != NULL)
          gtk_widget_set_sensitive (GTK_WIDGET (menu->remove_button), FALSE);
        nuvashalauncher_users_set_avatar_icon (menu->image);
      }
  }
}

static void
on_remove_skin_confirmed (GObject *source, GAsyncResult *result, gpointer user_data)
{
  NuvashaLauncherSkinMenu *menu = user_data;
  const char *response =
    adw_alert_dialog_choose_finish (ADW_ALERT_DIALOG (source), result);
  NuvashaLauncherSkinItem *item =
    g_object_get_data (G_OBJECT (source), "nuvashalauncher-skin-item");

  if (!menu->closed && g_str_equal (response, "remove") && item != NULL)
    {
      const char *url = nuvashalauncher_skin_item_get_url (item);
      if (url != NULL && menu->account != NULL &&
          g_strcmp0 (url, menu->account->avatar_url) == 0)
        nuvashalauncher_skin_service_delete_active_skin (menu->service, NULL);
      remove_skin_item (menu, item);
    }
  g_object_unref (menu);
}

void
skin_menu_on_remove_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherSkinMenu *menu = user_data;
  NuvashaLauncherSkinItem *item = skin_menu_get_selected_item (menu);

  if (item == NULL || nuvashalauncher_skin_item_get_url (item) == NULL)
    return;

  {
    AdwAlertDialog *alert = ADW_ALERT_DIALOG (
      adw_alert_dialog_new (_("Delete skin?"),
                            _("This skin will be removed from the skin library.")));
    adw_alert_dialog_set_heading_use_markup (alert, FALSE);
    adw_alert_dialog_set_body_use_markup (alert, FALSE);
    adw_alert_dialog_add_response (alert, "cancel", _("Cancel"));
    adw_alert_dialog_add_response (alert, "remove", _("Delete"));
    adw_alert_dialog_set_response_appearance (alert, "remove",
                                              ADW_RESPONSE_DESTRUCTIVE);
    adw_alert_dialog_set_default_response (alert, "cancel");
    adw_alert_dialog_set_close_response (alert, "cancel");
    g_object_set_data_full (G_OBJECT (alert), "nuvashalauncher-skin-item",
                            g_object_ref (item), g_object_unref);
    adw_alert_dialog_choose (alert, GTK_WIDGET (menu->dialog), NULL,
                             on_remove_skin_confirmed, g_object_ref (menu));
  }
}

static void
on_open_skins_finished (GObject      *source,
                        GAsyncResult *result,
                        gpointer      user_data)
{
  NuvashaLauncherSkinMenu *menu = user_data;
  g_autoptr (GError) error = NULL;

  if (!gtk_file_launcher_launch_finish (GTK_FILE_LAUNCHER (source), result, &error) &&
      !g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED) &&
      !menu->closed)
    skin_menu_show_error (menu, error);

  g_object_unref (menu);
}

void
skin_menu_on_open_skins_clicked (GtkButton *button,
                       gpointer user_data)
{
  NuvashaLauncherSkinMenu *menu = user_data;
  g_autofree char *directory = skin_directory_path ();
  g_autoptr (GFile) file = NULL;
  g_autoptr (GtkFileLauncher) launcher = NULL;
  g_autoptr (GError) error = NULL;

  if (!nuvashalauncher_fs_make_directory (directory, 0755, &error))
    {
      skin_menu_show_error (menu, error);
      return;
    }
  file = g_file_new_for_path (directory);
  launcher = gtk_file_launcher_new (file);
  GtkRoot *root = button != NULL ? gtk_widget_get_root (GTK_WIDGET (button)) : NULL;
  gtk_file_launcher_launch (launcher,
                            GTK_IS_WINDOW (root) ? GTK_WINDOW (root) : NULL,
                            NULL, on_open_skins_finished,
                            g_object_ref (menu));
}

void
skin_menu_on_selection_changed (GObject    *selection G_GNUC_UNUSED,
                                GParamSpec *pspec G_GNUC_UNUSED,
                                gpointer    user_data)
{
  NuvashaLauncherSkinMenu *menu = user_data;
  NuvashaLauncherSkinItem *item;
  const char *url;

  if (menu == NULL || menu->closed)
    return;

  item = skin_menu_get_selected_item (menu);
  url = item != NULL ? nuvashalauncher_skin_item_get_url (item) : NULL;
  if (menu->remove_button != NULL)
    gtk_widget_set_sensitive (GTK_WIDGET (menu->remove_button), url != NULL);

  if (url == NULL)
    {
      load_view_texture (menu->view, NULL, FALSE);
      return;
    }

  skin_menu_load_avatar (menu, menu->image, url);
  load_view_texture (menu->view, url, FALSE);

  /* Keep nuvashalauncher's cached profile in step with the selection so the account row
   * and the next opening of this manager show the selected skin. */
  if (!menu->applying_profile && menu->account != NULL)
    {
      g_autoptr (GError) error = NULL;
      menu->skin_dirty = TRUE;
      g_free (menu->account->avatar_url);
      menu->account->avatar_url = g_strdup (url);
      g_free (menu->account->skin_model);
      menu->account->skin_model = g_strdup (menu->slim_model != NULL &&
                                            gtk_check_button_get_active (menu->slim_model)
                                              ? "SLIM" : "CLASSIC");
      if (menu->owner != NULL &&
          !nuvashalauncher_accounts_update_appearance (menu->owner->accounts, menu->account, &error))
        skin_menu_show_error (menu, error);
    }
}
