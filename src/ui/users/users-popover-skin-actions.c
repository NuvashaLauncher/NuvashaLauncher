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
  if (!menu->closed && face != NULL)
    {
      gtk_image_set_from_paintable (menu->image, GDK_PAINTABLE (face));
      {
        char *uri = g_file_get_uri (file);
        g_autofree char *basename = g_file_get_basename (file);
        g_autofree char *display_name = skin_display_name (basename);
        skin_menu_add_item (menu, display_name, uri, 0);
        gtk_single_selection_set_selected (menu->skin_selection, 0);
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
remove_skin_item (SkinMenu *menu, NuvashaLauncherSkinItem *item)
{
  const char *url = nuvashalauncher_skin_item_get_url (item);
  g_autofree char *path = NULL;
  guint pos = 0;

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

  if (menu->current_skin_item == item)
    g_clear_object (&menu->current_skin_item);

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
        if (menu->remove_button != NULL)
          gtk_widget_set_sensitive (GTK_WIDGET (menu->remove_button), FALSE);
        nuvashalauncher_users_set_avatar_icon (menu->image);
      }
  }
}

static void
on_remove_skin_confirmed (GObject *source, GAsyncResult *result, gpointer user_data)
{
  SkinMenu *menu = user_data;
  const char *response =
    adw_alert_dialog_choose_finish (ADW_ALERT_DIALOG (source), result);
  NuvashaLauncherSkinItem *item =
    g_object_get_data (G_OBJECT (source), "nuvashalauncher-skin-item");

  if (!menu->closed && g_str_equal (response, "remove") && item != NULL)
    {
      const char *url = nuvashalauncher_skin_item_get_url (item);
      if (url != NULL && menu->account != NULL &&
          g_strcmp0 (url, menu->account->avatar_url) == 0)
        nuvashalauncher_skin_service_delete_active_skin (menu->service, menu->cancellable);
      remove_skin_item (menu, item);
    }
  skin_menu_unref (menu);
}

void
skin_menu_on_remove_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  SkinMenu *menu = user_data;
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

void
skin_menu_on_selection_changed (GObject    *selection G_GNUC_UNUSED,
                                GParamSpec *pspec G_GNUC_UNUSED,
                                gpointer    user_data)
{
  SkinMenu *menu = user_data;
  NuvashaLauncherSkinItem *item;
  const char *url;

  if (menu == NULL || menu->closed)
    return;

  item = skin_menu_get_selected_item (menu);
  url = item != NULL ? nuvashalauncher_skin_item_get_url (item) : NULL;
  if (menu->remove_button != NULL)
    gtk_widget_set_sensitive (GTK_WIDGET (menu->remove_button), url != NULL);

  if (url == NULL)
    return;

  skin_menu_load_avatar (menu, menu->image, url);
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
