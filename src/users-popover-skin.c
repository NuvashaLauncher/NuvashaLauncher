/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Avatar loading and the account skin manager. */
#include "users-popover-skin-private.h"
#include "fs.h"
#include "minecraft-services.h"
#include "ui-feedback.h"
#include "i18n.h"
#include <libsoup/soup.h>

#define AVATAR_SIZE 40

static void select_saved_skin (SkinMenu *);
static void append_profile_skins (SkinMenu *, const char *);
static void apply_profile_json (SkinMenu *, const char *);
static void load_profile_skins (SkinMenu *);

SkinMenu *
skin_menu_ref (SkinMenu *menu)
{
  if (menu != NULL)
    g_ref_count_inc (&menu->refs);
  return menu;
}

static void
skin_menu_free (SkinMenu *menu)
{
  if (menu == NULL)
    return;

  if (menu->owner != NULL)
    g_object_remove_weak_pointer (G_OBJECT (menu->owner), (gpointer *) &menu->owner);
  nuvashalauncher_skin_service_detach_ui (menu->service);
  g_clear_pointer (&menu->service, nuvashalauncher_skin_service_unref);
  g_clear_object (&menu->cancellable);
  g_clear_pointer (&menu->cape_ids, g_ptr_array_unref);
  g_clear_pointer (&menu->cape_urls, g_ptr_array_unref);
  g_clear_pointer (&menu->skin_urls, g_hash_table_unref);
  g_clear_pointer (&menu->deleted_skin_ids, g_hash_table_unref);
  g_clear_pointer (&menu->account, nuvashalauncher_account_free);
  g_clear_object (&menu->cape_list);
  g_clear_object (&menu->skins);
  g_clear_object (&menu->view);
  g_clear_object (&menu->image);
  g_clear_object (&menu->operation_status);
  g_free (menu);
}

void
skin_menu_unref (SkinMenu *menu)
{
  if (menu != NULL && g_ref_count_dec (&menu->refs))
    skin_menu_free (menu);
}

void
skin_menu_show_error (SkinMenu *menu, const GError *error)
{
  if (menu == NULL || nuvashalauncher_error_is_cancelled (error))
    return;
  if (!menu->closed && menu->operation_status != NULL)
    {
      nuvashalauncher_ui_error_label (menu->operation_status, error);
      return;
    }
  /* Automatic retries remain visible without repeatedly opening dialogs. */
  if (g_error_matches (error, NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR,
                        NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR_RATE_LIMITED))
    return;
  nuvashalauncher_ui_show_error (menu->closed ? NULL : GTK_WIDGET (menu->dialog),
                                _("Minecraft Services error"), error);
}

static void
on_skin_dialog_close_attempt (AdwDialog *dialog G_GNUC_UNUSED, gpointer user_data)
{
  SkinMenu *menu = user_data;

  menu->closed = TRUE;
}

static void
on_skin_dialog_closed (AdwDialog *dialog G_GNUC_UNUSED, gpointer user_data)
{
  SkinMenu *menu = user_data;

  /* Profile/cape requests belong to the dialog and can stop here. Skin
   * uploads belong to the detached service and continue in the background. */
  menu->closed = TRUE;
  nuvashalauncher_skin_service_detach_ui (menu->service);
  g_cancellable_cancel (menu->cancellable);
  skin_menu_unref (menu);
}

static void
on_skin_service_upload_succeeded (gpointer user_data)
{
  SkinMenu *menu = user_data;

  if (!menu->closed && menu->operation_status != NULL)
    nuvashalauncher_ui_clear_error_label (menu->operation_status);
  if (menu->owner != NULL && menu->account != NULL)
    g_hash_table_remove (menu->owner->profile_cache,
                         menu->account->uuid != NULL
                           ? menu->account->uuid : menu->account->id);
}

static void
on_skin_service_delete_succeeded (gpointer user_data)
{
  SkinMenu *menu = user_data;

  if (!menu->closed && menu->owner != NULL && menu->account != NULL)
    g_hash_table_remove (menu->owner->profile_cache,
                         menu->account->uuid != NULL
                           ? menu->account->uuid : menu->account->id);
}

static void
on_skin_service_error (const GError *error, gpointer user_data)
{
  skin_menu_show_error (user_data, error);
}

static const NuvashaLauncherSkinServiceCallbacks skin_service_callbacks = {
  .on_upload_succeeded = on_skin_service_upload_succeeded,
  .on_delete_succeeded = on_skin_service_delete_succeeded,
  .on_error = on_skin_service_error,
};

static AdwActionRow *
skin_row_factory (const char *title, const char *url, gpointer user_data)
{
  return skin_menu_row_new (user_data, title, url);
}


AdwActionRow *
skin_menu_row_new (SkinMenu *menu, const char *name, const char *url)
{
  g_autoptr (GtkBuilder) builder = gtk_builder_new_from_resource (
    "/com/github/NuvashaLauncher/NuvashaLauncher/ui/skin-row.ui");
  AdwActionRow *row = ADW_ACTION_ROW (g_object_ref (
    gtk_builder_get_object (builder, "row")));
  GtkImage *image = GTK_IMAGE (gtk_builder_get_object (builder, "avatar"));

  adw_preferences_row_set_use_markup (ADW_PREFERENCES_ROW (row), FALSE);
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row),
                                 name != NULL && *name != '\0' ? name : _("Skin"));
  gtk_image_set_from_icon_name (image, "image-x-generic-symbolic");
  gtk_image_set_pixel_size (image, AVATAR_SIZE);
  nuvashalauncher_users_set_avatar_icon (image);
  if (url != NULL)
    {
      g_autofree char *identity = skin_name_for_url (url);
      g_hash_table_add (menu->skin_urls, g_strdup (identity));
      g_object_set_data_full (G_OBJECT (row), "nuvashalauncher-skin-url", g_strdup (url), g_free);
      if (g_str_has_prefix (url, "file://"))
        {
          g_autoptr (GFile) file = g_file_new_for_uri (url);
          g_autofree char *path = g_file_get_path (file);
          if (path == NULL || !nuvashalauncher_users_set_local_avatar (image, path))
            nuvashalauncher_users_set_avatar_icon (image);
        }
      else
        {
          g_autofree char *cached = cached_skin_path (url);
          if (cached == NULL || !nuvashalauncher_users_set_local_avatar (image, cached))
            {
              if (menu->owner != NULL)
                nuvashalauncher_users_set_avatar (menu->owner, image, url);
              else
                nuvashalauncher_users_set_avatar_icon (image);
            }
        }
    }
  adw_action_row_add_prefix (row, GTK_WIDGET (image));
  return row;
}

static void
select_saved_skin (SkinMenu *menu)
{
  GtkListBoxRow *match = NULL;
  GtkWidget *child = NULL;
  const char *saved_url = menu->account != NULL ? menu->account->avatar_url : NULL;

  for (child = gtk_widget_get_first_child (GTK_WIDGET (menu->skins));
       child != NULL;
       child = gtk_widget_get_next_sibling (child))
    {
      const char *url = g_object_get_data (G_OBJECT (child), "nuvashalauncher-skin-url");

      if (saved_url != NULL && g_strcmp0 (saved_url, url) == 0)
        {
          match = GTK_LIST_BOX_ROW (child);
          break;
        }
    }

  if (match != NULL)
    {
      const char *url =
        g_object_get_data (G_OBJECT (match), "nuvashalauncher-skin-url");
      menu->current_skin_row = ADW_ACTION_ROW (match);
      gtk_list_box_select_row (menu->skins, match);
      if (url != NULL)
        load_view_texture (menu->view, url, FALSE);
    }
}

static void
append_profile_skins (SkinMenu *menu, const char *json)
{
  g_autoptr (JsonParser) parser = json_parser_new ();
  JsonNode *root;
  JsonArray *skins;

  int insert_index = 0;

  if (!json_parser_load_from_data (parser, json, -1, NULL))
    return;
  root = json_parser_get_root (parser);
  if (!JSON_NODE_HOLDS_OBJECT (root))
    return;
  root = json_object_get_member (json_node_get_object (root), "skins");
  if (root == NULL || !JSON_NODE_HOLDS_ARRAY (root))
    return;
  skins = json_node_get_array (root);
  for (guint i = 0; i < json_array_get_length (skins); i++)
    {
      JsonObject *skin = json_node_get_object (json_array_get_element (skins, i));
      const char *url = json_object_get_string_member_with_default (skin, "url", NULL);
      const char *alias = json_object_get_string_member_with_default (skin, "alias", NULL);
      if (url != NULL)
        {
          g_autofree char *fallback_name = NULL;
          g_autofree char *identity = skin_name_for_url (url);
          if (is_default_skin_alias (alias))
            {
              /* The bundled Steve/Alex entries are already in the local
               * library. Never remove the currently selected local/imported
               * row merely because the profile also advertises a default. */
              continue;
            }
          if (g_hash_table_contains (menu->skin_urls, identity))
            {
              if (menu->current_skin_row != NULL && alias != NULL && *alias != '\0')
                adw_preferences_row_set_title (
                  ADW_PREFERENCES_ROW (menu->current_skin_row), alias);
              continue;
            }
          if (alias == NULL || *alias == '\0')
            fallback_name = skin_name_for_url (url);
          {
            g_autoptr (AdwActionRow) row = skin_menu_row_new (
              menu, alias != NULL && *alias != '\0' ? alias : fallback_name,
              url);
            gtk_list_box_insert (menu->skins, GTK_WIDGET (row), insert_index++);
          }
        }
    }
}

static void
save_cape_choice (SkinMenu *menu)
{
  g_autoptr (NuvashaLauncherAccount) account = NULL;
  g_autoptr (GError) error = NULL;
  if (menu->owner == NULL || menu->account == NULL)
    return;
  account = nuvashalauncher_account_copy (menu->account);
  if (!nuvashalauncher_accounts_update (menu->owner->accounts, account, &error) && error != NULL)
    skin_menu_show_error (menu, error);
}

static void
clear_profile_capes (SkinMenu *menu)
{
  while (g_list_model_get_n_items (G_LIST_MODEL (menu->cape_list)) > 1)
    gtk_string_list_remove (menu->cape_list,
                            g_list_model_get_n_items (G_LIST_MODEL (menu->cape_list)) - 1);
  g_ptr_array_set_size (menu->cape_ids, 0);
  g_ptr_array_set_size (menu->cape_urls, 0);
  gtk_drop_down_set_selected (menu->capes, 0);
}

static void
apply_profile_json (SkinMenu *menu, const char *json)
{
  g_autoptr (JsonParser) parser = json_parser_new ();
  JsonNode *root;
  JsonNode *node;
  JsonArray *capes;

  if (!json_parser_load_from_data (parser, json, -1, NULL))
    return;
  root = json_parser_get_root (parser);
  if (!JSON_NODE_HOLDS_OBJECT (root))
    return;
  clear_profile_capes (menu);
  append_profile_skins (menu, json);

  node = json_object_get_member (json_node_get_object (root), "capes");
  if (node != NULL && JSON_NODE_HOLDS_ARRAY (node))
    {
      capes = json_node_get_array (node);
      menu->applying_profile = TRUE;
      for (guint i = 0; i < json_array_get_length (capes); i++)
        {
          JsonNode *item = json_array_get_element (capes, i);
          JsonObject *object;
          const char *id;
          const char *alias;
          const char *url;
          const char *state;

          if (!JSON_NODE_HOLDS_OBJECT (item))
            continue;
          object = json_node_get_object (item);
          id = json_object_get_string_member_with_default (object, "id", NULL);
          alias = json_object_get_string_member_with_default (object, "alias", id);
          url = json_object_get_string_member_with_default (object, "url", NULL);
          state = json_object_get_string_member_with_default (object, "state", NULL);
          if (id == NULL || *id == '\0')
            continue;
          g_ptr_array_add (menu->cape_ids, g_strdup (id));
          g_ptr_array_add (menu->cape_urls, g_strdup (url != NULL ? url : ""));
          gtk_string_list_append (menu->cape_list,
                                  alias != NULL && *alias != '\0' ? alias : id);
          if ((state != NULL && g_str_equal (state, "ACTIVE")) ||
              (menu->account->cape_id != NULL &&
               g_str_equal (menu->account->cape_id, id)))
            {
              gtk_drop_down_set_selected (menu->capes, menu->cape_ids->len);
              if (url != NULL && *url != '\0')
                load_view_texture (menu->view, url, TRUE);
            }
        }
      menu->applying_profile = FALSE;
    }
  select_saved_skin (menu);
  g_object_set_data (G_OBJECT (menu->dialog), "nuvashalauncher-capes-loaded",
                     GINT_TO_POINTER (1));
}

static void
on_capes_loaded (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                 gpointer user_data)
{
  SkinMenu *menu = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GBytes) bytes =
    g_task_propagate_pointer (G_TASK (result), &error);

  if (menu->closed)
    {
      if (menu->owner != NULL && menu->account != NULL && bytes != NULL && error == NULL)
        {
          gsize length = 0;
          const char *data = g_bytes_get_data (bytes, &length);
          g_hash_table_replace (menu->owner->profile_cache,
                                g_strdup (menu->account->uuid != NULL
                                            ? menu->account->uuid : menu->account->id),
                                g_strndup (data, length));
        }
      skin_menu_unref (menu);
      return;
    }

  if (bytes == NULL || error != NULL)
    {
      skin_menu_show_error (menu, error);
      goto done;
    }

  {
    gsize length = 0;
    const char *data = g_bytes_get_data (bytes, &length);
    g_autofree char *json = g_strndup (data, length);
    if (menu->owner != NULL && menu->account != NULL)
      g_hash_table_replace (menu->owner->profile_cache,
                            g_strdup (menu->account->uuid != NULL
                                        ? menu->account->uuid : menu->account->id),
                            g_strdup (json));
    apply_profile_json (menu, json);
  }

done:
  menu->applying_profile = FALSE;
  select_saved_skin (menu);
  g_object_set_data (G_OBJECT (menu->dialog), "nuvashalauncher-capes-loaded",
                     GINT_TO_POINTER (1));
  skin_menu_unref (menu);
}

static void
on_cape_selected (GObject *object, GParamSpec *pspec G_GNUC_UNUSED,
                  gpointer user_data)
{
  SkinMenu *menu = user_data;
  guint selected = gtk_drop_down_get_selected (GTK_DROP_DOWN (object));

  if (menu->applying_profile)
    return;

  if (selected == 0 || selected - 1 >= menu->cape_urls->len)
    {
      nuvashalauncher_skin_view_set_cape (menu->view, NULL);
      g_free (menu->account->cape_id);
      menu->account->cape_id = NULL;
      save_cape_choice (menu);
      nuvashalauncher_skin_service_set_cape (menu->service, NULL);
      return;
    }
  load_view_texture (menu->view,
                     g_ptr_array_index (menu->cape_urls, selected - 1), TRUE);
  g_free (menu->account->cape_id);
  menu->account->cape_id = g_strdup (g_ptr_array_index (menu->cape_ids, selected - 1));
  save_cape_choice (menu);
  nuvashalauncher_skin_service_set_cape (menu->service, menu->account->cape_id);
}

static void
on_model_toggled (GtkCheckButton *button, gpointer user_data)
{
  SkinMenu *menu = user_data;
  if (gtk_check_button_get_active (button) && !menu->applying_profile)
    nuvashalauncher_skin_view_set_slim (menu->view,
                            g_object_get_data (G_OBJECT (button), "nuvashalauncher-slim") != NULL);

  if (gtk_check_button_get_active (button) && !menu->applying_profile &&
      menu->account != NULL)
    {
      g_autoptr (GError) error = NULL;
      g_free (menu->account->skin_model);
      menu->account->skin_model = g_strdup (menu->slim_model == button ? "SLIM" : "CLASSIC");
      if (menu->owner != NULL &&
          !nuvashalauncher_accounts_update (menu->owner->accounts, menu->account, &error) &&
          error != NULL)
        skin_menu_show_error (menu, error);
      {
        GtkListBoxRow *row = gtk_list_box_get_selected_row (menu->skins);
        const char *url = row != NULL
          ? g_object_get_data (G_OBJECT (row), "nuvashalauncher-skin-url") : NULL;
        nuvashalauncher_skin_service_upload_skin (menu->service, url,
          menu->slim_model == button ? "SLIM" : "CLASSIC");
      }
    }
}

static void
load_profile_skins (SkinMenu *menu)
{
  SoupMessage *message;
  const char *key;
  const char *cached;

  if (menu->account == NULL || menu->account->access_token == NULL)
    return;
  key = menu->account->uuid != NULL ? menu->account->uuid : menu->account->id;
  cached = menu->owner != NULL
             ? g_hash_table_lookup (menu->owner->profile_cache, key)
             : NULL;
  if (cached != NULL)
    {
      apply_profile_json (menu, cached);
      return;
    }
  message = nuvashalauncher_minecraft_services_message (
    SOUP_METHOD_GET, "/minecraft/profile", menu->account->access_token);
  nuvashalauncher_task_scope_unref_when_done (
    nuvashalauncher_minecraft_services_send_async (message, menu->cancellable,
                                           on_capes_loaded, skin_menu_ref (menu)));
  g_object_unref (message);
}

AdwDialog *
nuvashalauncher_users_skin_menu_new (NuvashaLauncherUsersPopover *owner, GtkImage *image, NuvashaLauncherAccount *account)
{
  nuvashalauncher_skin_view_get_type ();
  AdwDialog *dialog = adw_dialog_new ();
  AdwHeaderBar *header = ADW_HEADER_BAR (adw_header_bar_new ());
  AdwToolbarView *toolbar = ADW_TOOLBAR_VIEW (adw_toolbar_view_new ());
  g_autoptr (GtkBuilder) content_builder = gtk_builder_new_from_resource (
    "/com/github/NuvashaLauncher/NuvashaLauncher/ui/skin-content.ui");
  GtkBox *root = GTK_BOX (gtk_builder_get_object (content_builder, "root"));
  GtkBox *left = GTK_BOX (gtk_builder_get_object (content_builder, "left"));
  GtkBox *right = GTK_BOX (gtk_builder_get_object (content_builder, "right"));
  GtkScrolledWindow *scroller = GTK_SCROLLED_WINDOW (gtk_builder_get_object (content_builder, "scroller"));
  GtkListBox *skins = GTK_LIST_BOX (gtk_builder_get_object (content_builder, "skins"));
  NuvashaLauncherSkinView *preview = NUVASHALAUNCHER_SKIN_VIEW (gtk_builder_get_object (content_builder, "preview"));
  GtkCheckButton *default_model = GTK_CHECK_BUTTON (gtk_builder_get_object (content_builder, "classic-model"));
  GtkCheckButton *slim_model = GTK_CHECK_BUTTON (gtk_builder_get_object (content_builder, "slim-model"));
  GtkStringList *cape_list = gtk_string_list_new ((const char *[]) { _("No cape"), NULL });
  GtkDropDown *capes = GTK_DROP_DOWN (gtk_builder_get_object (content_builder, "capes"));
  GtkButton *import = GTK_BUTTON (gtk_builder_get_object (content_builder, "import"));
  GtkButton *export = GTK_BUTTON (gtk_builder_get_object (content_builder, "export"));
  GtkButton *open_skins = GTK_BUTTON (gtk_builder_get_object (content_builder, "open-skins"));
  GtkButton *remove = GTK_BUTTON (gtk_builder_get_object (content_builder, "remove"));
  gtk_drop_down_set_model (capes, G_LIST_MODEL (cape_list));
  AdwBreakpointCondition *narrow_condition =
    adw_breakpoint_condition_new_length (ADW_BREAKPOINT_CONDITION_MAX_WIDTH,
                                         700, ADW_LENGTH_UNIT_PX);
  g_autoptr (AdwBreakpoint) narrow_breakpoint =
    adw_breakpoint_new (narrow_condition);
  GValue vertical = G_VALUE_INIT;
  SkinMenu *data = g_new0 (SkinMenu, 1);

  data->image = g_object_ref (image);
  g_ref_count_init (&data->refs);
  data->view = g_object_ref (preview);
  data->owner = owner;
  if (owner != NULL)
    g_object_add_weak_pointer (G_OBJECT (owner), (gpointer *) &data->owner);
  data->dialog = dialog;
  data->skins = g_object_ref (skins);
  data->cape_list = cape_list;
  data->cape_ids = g_ptr_array_new_with_free_func (g_free);
  data->cape_urls = g_ptr_array_new_with_free_func (g_free);
  data->skin_urls = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  data->deleted_skin_ids = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  data->capes = capes;
  data->account = account != NULL ? nuvashalauncher_account_copy (account) : NULL;
  data->service = nuvashalauncher_skin_service_new (data->account,
                                                    &skin_service_callbacks,
                                                    data);
  data->remove_button = remove;
  data->operation_status = GTK_LABEL (g_object_ref_sink (gtk_label_new (NULL)));
  gtk_label_set_wrap (data->operation_status, TRUE);
  gtk_label_set_selectable (data->operation_status, TRUE);
  gtk_widget_set_visible (GTK_WIDGET (data->operation_status), FALSE);
  gtk_box_append (right, GTK_WIDGET (data->operation_status));
  GtkWidget *preview_error = gtk_label_new (NULL);
  gtk_label_set_wrap (GTK_LABEL (preview_error), TRUE);
  gtk_widget_set_visible (preview_error, FALSE);
  gtk_box_append (right, preview_error);
  g_object_set_data_full (G_OBJECT (preview), "preview-error",
                          g_object_ref (preview_error), g_object_unref);
  data->default_model = default_model;
  data->slim_model = slim_model;
  data->cancellable = g_cancellable_new ();
  g_object_set_data_full (G_OBJECT (preview), "nuvashalauncher-deleted-skin-ids",
                          g_hash_table_ref (data->deleted_skin_ids),
                          (GDestroyNotify) g_hash_table_unref);
  g_object_set_data (G_OBJECT (slim_model), "nuvashalauncher-slim", GINT_TO_POINTER (1));
  g_signal_connect (import, "clicked", G_CALLBACK (skin_menu_on_import_clicked), data);
  g_signal_connect (export, "clicked", G_CALLBACK (skin_menu_on_export_clicked), data);
  g_signal_connect (open_skins, "clicked", G_CALLBACK (skin_menu_on_open_skins_clicked), data);
  g_signal_connect (remove, "clicked", G_CALLBACK (skin_menu_on_remove_clicked), data);
  g_signal_connect (skins, "row-selected", G_CALLBACK (skin_menu_on_skin_selected), data);
  g_signal_connect (default_model, "toggled", G_CALLBACK (on_model_toggled), data);
  g_signal_connect (slim_model, "toggled", G_CALLBACK (on_model_toggled), data);
  g_signal_connect (dialog, "close-attempt",
                    G_CALLBACK (on_skin_dialog_close_attempt), data);
  g_signal_connect (dialog, "closed",
                    G_CALLBACK (on_skin_dialog_closed), data);

  gtk_widget_set_size_request (GTK_WIDGET (left), 220, -1);
  gtk_widget_set_hexpand (GTK_WIDGET (right), TRUE);
  gtk_widget_set_vexpand (GTK_WIDGET (right), TRUE);
  gtk_widget_set_vexpand (GTK_WIDGET (scroller), TRUE);
  gtk_widget_set_hexpand (GTK_WIDGET (scroller), TRUE);
  gtk_widget_add_css_class (GTK_WIDGET (skins), "boxed-list");
  gtk_widget_add_css_class (GTK_WIDGET (skins), "nuvashalauncher-list-section");
  gtk_widget_set_halign (GTK_WIDGET (preview), GTK_ALIGN_FILL);
  gtk_widget_set_vexpand (GTK_WIDGET (preview), TRUE);
  gtk_widget_set_size_request (GTK_WIDGET (preview), 220, 300);
  gtk_check_button_set_group (slim_model, default_model);
  data->applying_profile = TRUE;
  {
    gboolean is_slim =
      account != NULL && account->skin_model != NULL &&
      g_ascii_strcasecmp (account->skin_model, "SLIM") == 0;

    gtk_check_button_set_active (default_model, !is_slim);
    gtk_check_button_set_active (slim_model, is_slim);
    nuvashalauncher_skin_view_set_slim (preview, is_slim);
  }
  data->applying_profile = FALSE;
  nuvashalauncher_ui_prepare_icon_button (GTK_WIDGET (import), _("Import skin…"));
  nuvashalauncher_ui_prepare_icon_button (GTK_WIDGET (export), _("Export skin…"));
  nuvashalauncher_ui_prepare_icon_button (GTK_WIDGET (open_skins), _("Open folder"));
  nuvashalauncher_ui_prepare_icon_button (GTK_WIDGET (remove), _("Delete"));
  gtk_widget_set_hexpand (GTK_WIDGET (export), FALSE);
  gtk_widget_set_hexpand (GTK_WIDGET (import), FALSE);
  gtk_widget_set_hexpand (GTK_WIDGET (remove), FALSE);
  gtk_widget_set_hexpand (GTK_WIDGET (open_skins), FALSE);
  gtk_widget_set_halign (GTK_WIDGET (remove), GTK_ALIGN_END);
  gtk_accessible_update_property (GTK_ACCESSIBLE (import),
                                  GTK_ACCESSIBLE_PROPERTY_LABEL,
                                  _("Import skin…"), -1);
  gtk_accessible_update_property (GTK_ACCESSIBLE (export),
                                  GTK_ACCESSIBLE_PROPERTY_LABEL,
                                  _("Export skin…"), -1);
  gtk_accessible_update_property (GTK_ACCESSIBLE (open_skins),
                                  GTK_ACCESSIBLE_PROPERTY_LABEL,
                                  _("Open folder"), -1);
  gtk_accessible_update_property (GTK_ACCESSIBLE (remove),
                                  GTK_ACCESSIBLE_PROPERTY_LABEL,
                                  _("Delete"), -1);
  gtk_widget_set_size_request (GTK_WIDGET (root), 420, 400);
  g_value_init (&vertical, GTK_TYPE_ORIENTATION);
  g_value_set_enum (&vertical, GTK_ORIENTATION_VERTICAL);
  adw_breakpoint_add_setter (narrow_breakpoint, G_OBJECT (root),
                             "orientation", &vertical);
  g_value_unset (&vertical);
  adw_dialog_set_title (dialog, _("Skin"));
  adw_dialog_set_content_width (dialog, 860);
  adw_dialog_set_content_height (dialog, 520);
  gtk_widget_set_size_request (GTK_WIDGET (dialog), 420, 400);
  adw_dialog_add_breakpoint (dialog, g_steal_pointer (&narrow_breakpoint));
  adw_header_bar_set_show_title (header, FALSE);
  adw_header_bar_set_show_back_button (header, FALSE);
  adw_toolbar_view_add_top_bar (toolbar, GTK_WIDGET (header));
  adw_toolbar_view_set_content (toolbar, GTK_WIDGET (root));
  adw_dialog_set_child (dialog, GTK_WIDGET (toolbar));
  append_local_skins (data->skins, data->skin_urls, data->deleted_skin_ids,
                      skin_row_factory, data);
  if (account != NULL && account->avatar_url != NULL && *account->avatar_url != '\0')
    {
      g_autofree char *avatar_skin_name =
        skin_name_for_url (account->avatar_url);

      if (!g_hash_table_contains (data->skin_urls, avatar_skin_name) &&
          !g_hash_table_contains (data->deleted_skin_ids, avatar_skin_name))
        {
          g_autoptr (AdwActionRow) row =
            skin_menu_row_new (data, avatar_skin_name, account->avatar_url);
          data->current_skin_row = row;
          gtk_list_box_insert (skins, GTK_WIDGET (row), 0);
        }
    }
  data->applying_profile = TRUE;
  select_saved_skin (data);
  data->applying_profile = FALSE;
  g_signal_connect (capes, "notify::selected", G_CALLBACK (on_cape_selected), data);
  load_profile_skins (data);
  return dialog;
}
