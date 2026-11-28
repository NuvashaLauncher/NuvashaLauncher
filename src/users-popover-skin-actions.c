/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Skin import, export, removal, and selection handlers. */
#include "users-popover-skin-private.h"
#include "fs.h"
#include "i18n.h"
#include "ui-feedback.h"

static void
on_skin_file_chosen (GObject *source, GAsyncResult *result, gpointer user_data)
{
  SkinMenu *menu = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GFile) file = NULL;
  g_autoptr (GdkTexture) skin = NULL;
  g_autoptr (GdkTexture) face = NULL;

  file = gtk_file_dialog_open_finish (GTK_FILE_DIALOG (source), result, &error);
  if (file == NULL)
    goto done;

  {
    static const guint8 png_signature[] = { 0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a };
    guint8 signature[sizeof png_signature];
    gsize read = 0;
    g_autoptr (GFileInputStream) stream = g_file_read (file, NULL, &error);
    if (stream == NULL ||
        !g_input_stream_read_all (G_INPUT_STREAM (stream), signature, sizeof signature,
                                  &read, NULL, &error))
      goto done;
    if (read != sizeof signature || memcmp (signature, png_signature, sizeof signature) != 0)
      {
        error = g_error_new_literal (G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
          _("Skin images must be 64x64 or 64x32 PNG files"));
        goto done;
      }
  }
  skin = gdk_texture_new_from_file (file, &error);
  if (skin == NULL)
    goto done;
  if (gdk_texture_get_width (skin) != 64 ||
      (gdk_texture_get_height (skin) != 32 && gdk_texture_get_height (skin) != 64))
    {
      g_clear_error (&error);
       error = g_error_new_literal (G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                                    _("Skin images must be 64x64 or 64x32 PNG files"));
      goto done;
    }

  {
    g_autofree char *directory = skin_directory_path ();
    g_autofree char *source_basename = g_file_get_basename (file);
    g_autofree char *destination_basename = NULL;
    g_autofree char *destination_path = NULL;
    g_autoptr (GFile) destination = NULL;

    if (source_basename == NULL || !nuvashalauncher_fs_make_directory (directory, 0755, &error))
      goto done;
    destination_basename = unique_skin_filename (directory, source_basename);
    destination_path = g_build_filename (directory, destination_basename, NULL);
    destination = g_file_new_for_path (destination_path);
    if (!nuvashalauncher_fs_copy_file (file, destination, G_FILE_COPY_OVERWRITE,
                           NULL, &error))
      goto done;
    g_clear_object (&file);
    file = g_steal_pointer (&destination);
  }

  /* Imported files are immediately usable as the row's preview. Uploading
   * is intentionally separate from choosing a local skin. */
  face = face_texture (skin);
  if (face != NULL)
    {
      gtk_image_set_from_paintable (menu->image, GDK_PAINTABLE (face));
      {
        char *uri = g_file_get_uri (file);
        g_autofree char *basename = g_file_get_basename (file);
        g_autofree char *display_name = skin_display_name (basename);
        g_autoptr (AdwActionRow) row = skin_menu_row_new (menu, display_name, uri);
        gtk_list_box_insert (menu->skins, GTK_WIDGET (row), 0);
        gtk_list_box_select_row (menu->skins, GTK_LIST_BOX_ROW (row));
        load_view_texture (menu->view, uri, FALSE);
        g_free (uri);
      }
    }

done:
  if (error != NULL && !menu->closed &&
      !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED) &&
      !g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_CANCELLED) &&
      !g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
    {
      AdwAlertDialog *alert = ADW_ALERT_DIALOG (
        adw_alert_dialog_new (_("Invalid skin"),
          g_error_matches (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA)
            ? _("Skin images must be 64x64 or 64x32 PNG files")
            : nuvashalauncher_error_message (error)));
      adw_alert_dialog_set_heading_use_markup (alert, FALSE);
      adw_alert_dialog_set_body_use_markup (alert, FALSE);
      adw_alert_dialog_set_extra_child (alert, nuvashalauncher_ui_error_details (error));
      adw_alert_dialog_add_response (alert, "ok", _("OK"));
      adw_alert_dialog_set_close_response (alert, "ok");
      adw_dialog_present (ADW_DIALOG (alert), GTK_WIDGET (menu->dialog));
    }
  /* The dialog owns the skin list and may still be open after the file
   * chooser returns.  Its small controller is kept for the lifetime of the
   * dialog. */
  skin_menu_unref (menu);
}

void
skin_menu_on_import_clicked (GtkButton *button, gpointer user_data)
{
  SkinMenu *source = user_data;
  GtkFileDialog *dialog = gtk_file_dialog_new ();
  GtkRoot *root = gtk_widget_get_root (GTK_WIDGET (button));
  g_autoptr (GtkFileFilter) filter = gtk_file_filter_new ();
  g_autoptr (GFile) home = g_file_new_for_path (g_get_home_dir ());

  gtk_file_dialog_set_initial_folder (dialog, home);
  gtk_file_filter_set_name (filter, _("PNG skin texture"));
  gtk_file_filter_add_mime_type (filter, "image/png");
  gtk_file_dialog_set_default_filter (dialog, filter);
  gtk_file_dialog_open (dialog, GTK_WINDOW (root), NULL,
                        on_skin_file_chosen, skin_menu_ref (source));
  g_object_unref (dialog);
}

static void
remove_skin_row (SkinMenu *menu, GtkListBoxRow *row)
{
  const char *url = g_object_get_data (G_OBJECT (row), "nuvashalauncher-skin-url");
  g_autofree char *path = NULL;

  if (url != NULL && g_str_has_prefix (url, "file://"))
    {
      g_autoptr (GFile) file = g_file_new_for_uri (url);
      path = g_file_get_path (file);
    }
  else if (url != NULL && (g_str_has_prefix (url, "http://") ||
                           g_str_has_prefix (url, "https://")))
    {
      g_autofree char *identity = skin_name_for_url (url);
      g_autofree char *name = g_strconcat (identity, ".png", NULL);
      g_autofree char *dir = skin_directory_path ();
      path = g_build_filename (dir, name, NULL);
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

  if (menu->current_skin_row != NULL &&
      GTK_LIST_BOX_ROW (menu->current_skin_row) == row)
    menu->current_skin_row = NULL;

  int index = gtk_list_box_row_get_index (row);
  gtk_list_box_remove (menu->skins, GTK_WIDGET (row));
  row = gtk_list_box_get_row_at_index (menu->skins, index);
  if (row == NULL && index > 0)
    row = gtk_list_box_get_row_at_index (menu->skins, index - 1);
  if (row != NULL)
    gtk_list_box_select_row (menu->skins, row);
  else
    nuvashalauncher_users_set_avatar_icon (menu->image);
}

static void
on_remove_skin_confirmed (GObject *source, GAsyncResult *result, gpointer user_data)
{
  SkinMenu *menu = user_data;
  const char *response =
    adw_alert_dialog_choose_finish (ADW_ALERT_DIALOG (source), result);
  GtkListBoxRow *row = g_object_get_data (G_OBJECT (source), "nuvashalauncher-skin-row");

  if (g_str_equal (response, "remove") && row != NULL)
    {
      const char *url = g_object_get_data (G_OBJECT (row), "nuvashalauncher-skin-url");
      if (url != NULL && menu->account != NULL &&
          g_strcmp0 (url, menu->account->avatar_url) == 0)
        nuvashalauncher_skin_service_delete_active_skin (menu->service, menu->cancellable);
      remove_skin_row (menu, row);
    }
  skin_menu_unref (menu);
}

void
skin_menu_on_remove_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  SkinMenu *menu = user_data;
  GtkListBoxRow *row = gtk_list_box_get_selected_row (menu->skins);

  if (row == NULL ||
      g_object_get_data (G_OBJECT (row), "nuvashalauncher-skin-url") == NULL)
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
    g_object_set_data_full (G_OBJECT (alert), "nuvashalauncher-skin-row",
                            g_object_ref (row), g_object_unref);
    adw_alert_dialog_choose (alert, GTK_WIDGET (menu->dialog), NULL,
                             on_remove_skin_confirmed, skin_menu_ref (menu));
  }
}

static void
on_open_skins_finished (GObject      *source G_GNUC_UNUSED,
                        GAsyncResult *result,
                        gpointer      user_data)
{
  SkinMenu *menu = user_data;
  g_autoptr (GError) error = NULL;

  if (!g_app_info_launch_default_for_uri_finish (result, &error) &&
      !menu->closed)
    skin_menu_show_error (menu, error);

  skin_menu_unref (menu);
}

void
skin_menu_on_open_skins_clicked (GtkButton *button G_GNUC_UNUSED,
                       gpointer user_data)
{
  SkinMenu *menu = user_data;
  g_autofree char *directory =
    g_build_filename (g_get_user_data_dir (), "nuvashalauncher", "skins", NULL);
  g_autofree char *uri = NULL;
  g_autoptr (GError) error = NULL;

  if (!nuvashalauncher_fs_make_directory (directory, 0755, &error))
    {
      skin_menu_show_error (menu, error);
      return;
    }
  uri = g_filename_to_uri (directory, NULL, NULL);
  if (uri != NULL)
    g_app_info_launch_default_for_uri_async (uri, NULL, NULL,
                                             on_open_skins_finished,
                                             skin_menu_ref (menu));
}

static void
on_export_skin_copied (GObject *source, GAsyncResult *result, gpointer user_data)
{
  g_autoptr (GError) error = NULL;

  if (!nuvashalauncher_fs_copy_finish (G_FILE (source), result, &error))
    nuvashalauncher_ui_show_error (NULL, _("Technical details"), error);

  g_object_unref (user_data);
}

static void
on_export_skin_chosen (GObject *source, GAsyncResult *result, gpointer user_data)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GFile) destination =
    gtk_file_dialog_save_finish (GTK_FILE_DIALOG (source), result, &error);
  GFile *source_file = user_data;

  if (destination != NULL)
    nuvashalauncher_fs_copy_async (source_file, destination, G_FILE_COPY_OVERWRITE,
                           G_PRIORITY_DEFAULT, NULL, NULL, NULL,
                           on_export_skin_copied, source_file);
  else
    {
      if (error != NULL &&
          !g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_CANCELLED) &&
          !g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
        nuvashalauncher_ui_show_error (NULL, _("Technical details"), error);
      g_object_unref (source_file);
    }
}

void
skin_menu_on_export_clicked (GtkButton *button, gpointer user_data)
{
  SkinMenu *menu = user_data;
  GtkListBoxRow *row = gtk_list_box_get_selected_row (menu->skins);
  const char *url;
  GtkFileDialog *dialog;
  g_autoptr (GFile) source_file = NULL;
  g_autofree char *initial_name = NULL;

  if (row == NULL ||
      (url = g_object_get_data (G_OBJECT (row), "nuvashalauncher-skin-url")) == NULL)
    return;
  source_file = g_file_new_for_uri (url);
  initial_name = g_file_get_basename (source_file);
  dialog = gtk_file_dialog_new ();
  gtk_file_dialog_set_initial_name (
    dialog, initial_name != NULL && *initial_name != '\0'
              ? initial_name : "skin.png");
  gtk_file_dialog_save (dialog,
                        GTK_WINDOW (gtk_widget_get_root (GTK_WIDGET (button))),
                        NULL, on_export_skin_chosen, g_object_ref (source_file));
  g_object_unref (dialog);
}

void
skin_menu_on_skin_selected (GtkListBox *list, GtkListBoxRow *row, gpointer user_data)
{
  SkinMenu *menu = user_data;
  const char *url;

  if (row == NULL)
    return;
  url = g_object_get_data (G_OBJECT (row), "nuvashalauncher-skin-url");
  if (menu->remove_button != NULL)
    gtk_widget_set_sensitive (GTK_WIDGET (menu->remove_button),
                              url != NULL);

  if (url == NULL)
    return;

  gtk_list_box_select_row (list, row);
  if (g_str_has_prefix (url, "file://"))
    {
      g_autoptr (GFile) file = g_file_new_for_uri (url);
      g_autofree char *path = g_file_get_path (file);
      if (path == NULL || !nuvashalauncher_users_set_local_avatar (menu->image, path))
        nuvashalauncher_users_set_avatar_icon (menu->image);
    }
  else
    {
      g_autofree char *cached = cached_skin_path (url);
      if (cached == NULL || !nuvashalauncher_users_set_local_avatar (menu->image, cached))
        {
          if (menu->owner != NULL)
            nuvashalauncher_users_set_avatar (menu->owner, menu->image, url);
          else
            nuvashalauncher_users_set_avatar_icon (menu->image);
        }
    }
  load_view_texture (menu->view, url, FALSE);

  /* Keep nuvashalauncher's cached profile in step with the selection so the account row
   * and the next opening of this manager show the selected skin. */
  if (!menu->applying_profile && menu->account != NULL)
    {
      g_autoptr (GError) error = NULL;
      g_free (menu->account->avatar_url);
      menu->account->avatar_url = g_strdup (url);
      g_free (menu->account->skin_model);
      menu->account->skin_model = g_strdup (menu->slim_model != NULL &&
                                            gtk_check_button_get_active (menu->slim_model)
                                              ? "SLIM" : "CLASSIC");
      if (menu->owner != NULL &&
          !nuvashalauncher_accounts_update (menu->owner->accounts, menu->account, &error))
        skin_menu_show_error (menu, error);
      nuvashalauncher_skin_service_upload_skin (menu->service, url,
        g_ascii_strcasecmp (menu->account->skin_model, "SLIM") == 0
          ? "SLIM" : "CLASSIC");
    }
}
