/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Skin list model, virtualized row factory, and Minecraft profile/cape syncing. */
#include "users-popover-skin-private.h"
#include "accounts/minecraft-services.h"
#include "util/i18n.h"
#include "util/json.h"
#include "util/settings.h"
#include "widgets/ui-feedback.h"

struct _NuvashaLauncherSkinItem
{
  GObject parent_instance;
  char *title;
  char *url;
};

G_DEFINE_FINAL_TYPE (NuvashaLauncherSkinItem, nuvashalauncher_skin_item, G_TYPE_OBJECT)

static void
nuvashalauncher_skin_item_finalize (GObject *object)
{
  NuvashaLauncherSkinItem *self = NUVASHALAUNCHER_SKIN_ITEM (object);

  g_clear_pointer (&self->title, g_free);
  g_clear_pointer (&self->url, g_free);
  G_OBJECT_CLASS (nuvashalauncher_skin_item_parent_class)->finalize (object);
}

static void
nuvashalauncher_skin_item_class_init (NuvashaLauncherSkinItemClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);

  object_class->finalize = nuvashalauncher_skin_item_finalize;
}

static void
nuvashalauncher_skin_item_init (NuvashaLauncherSkinItem *self G_GNUC_UNUSED)
{
}

static NuvashaLauncherSkinItem *
nuvashalauncher_skin_item_new (const char *title, const char *url)
{
  NuvashaLauncherSkinItem *self =
    g_object_new (NUVASHALAUNCHER_TYPE_SKIN_ITEM, NULL);

  self->title = g_strdup (title != NULL && *title != '\0' ? title : _("Skin"));
  self->url = g_strdup (url);
  return self;
}

const char *
nuvashalauncher_skin_item_get_title (NuvashaLauncherSkinItem *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_SKIN_ITEM (self), NULL);
  return self->title;
}

const char *
nuvashalauncher_skin_item_get_url (NuvashaLauncherSkinItem *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_SKIN_ITEM (self), NULL);
  return self->url;
}

void
nuvashalauncher_skin_item_set_url (NuvashaLauncherSkinItem *self,
                                   const char              *url)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_SKIN_ITEM (self));
  if (g_strcmp0 (self->url, url) == 0)
    return;
  g_free (self->url);
  self->url = g_strdup (url);
}

typedef struct
{
  GtkBox *card;
  GtkImage *avatar;
  GtkLabel *title;
  GtkImage *check;
} SkinRowWidgets;

void
skin_menu_load_avatar (NuvashaLauncherSkinMenu *menu, GtkImage *image, const char *url)
{
  users_load_avatar (menu->closed ? NULL : menu->owner, image, url);
}

void
skin_menu_row_factory_setup (GtkSignalListItemFactory *factory G_GNUC_UNUSED,
                             GtkListItem              *list_item,
                             gpointer                  user_data G_GNUC_UNUSED)
{
  SkinRowWidgets *rw = g_new0 (SkinRowWidgets, 1);

  rw->card = GTK_BOX (gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12));
  gtk_widget_add_css_class (GTK_WIDGET (rw->card), "card");
  gtk_widget_add_css_class (GTK_WIDGET (rw->card), "activatable");
  gtk_widget_add_css_class (GTK_WIDGET (rw->card), "nuvashalauncher-virtual-row");
  gtk_widget_set_hexpand (GTK_WIDGET (rw->card), TRUE);

  rw->avatar = GTK_IMAGE (gtk_image_new ());
  gtk_image_set_pixel_size (rw->avatar, AVATAR_SIZE);
  gtk_widget_set_size_request (GTK_WIDGET (rw->avatar), AVATAR_SIZE, AVATAR_SIZE);
  gtk_widget_set_valign (GTK_WIDGET (rw->avatar), GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (GTK_WIDGET (rw->avatar), "nuvashalauncher-content-icon");
  gtk_widget_set_overflow (GTK_WIDGET (rw->avatar), GTK_OVERFLOW_HIDDEN);
  gtk_box_append (rw->card, GTK_WIDGET (rw->avatar));

  rw->title = GTK_LABEL (gtk_label_new (NULL));
  gtk_label_set_xalign (rw->title, 0.0f);
  gtk_widget_set_hexpand (GTK_WIDGET (rw->title), TRUE);
  gtk_widget_set_valign (GTK_WIDGET (rw->title), GTK_ALIGN_CENTER);
  gtk_label_set_ellipsize (rw->title, PANGO_ELLIPSIZE_END);
  gtk_widget_add_css_class (GTK_WIDGET (rw->title), "heading");
  gtk_box_append (rw->card, GTK_WIDGET (rw->title));

  rw->check = GTK_IMAGE (gtk_image_new_from_icon_name ("object-select-symbolic"));
  gtk_widget_add_css_class (GTK_WIDGET (rw->check), "accent");
  gtk_widget_set_valign (GTK_WIDGET (rw->check), GTK_ALIGN_CENTER);
  gtk_box_append (rw->card, GTK_WIDGET (rw->check));

  g_object_bind_property (list_item, "selected",
                          rw->check, "visible",
                          G_BINDING_SYNC_CREATE);

  gtk_list_item_set_child (list_item, GTK_WIDGET (rw->card));
  gtk_list_item_set_selectable (list_item, TRUE);
  gtk_list_item_set_activatable (list_item, FALSE);
  g_object_set_data_full (G_OBJECT (list_item), "nuvashalauncher-skin-rw",
                          rw, g_free);
}

void
skin_menu_row_factory_bind (GtkSignalListItemFactory *factory G_GNUC_UNUSED,
                            GtkListItem              *list_item,
                            gpointer                  user_data)
{
  SkinRowWidgets *rw =
    g_object_get_data (G_OBJECT (list_item), "nuvashalauncher-skin-rw");
  NuvashaLauncherSkinItem *item = gtk_list_item_get_item (list_item);
  const char *title;
  const char *url;

  if (rw == NULL || item == NULL)
    return;

  title = nuvashalauncher_skin_item_get_title (item);
  url = nuvashalauncher_skin_item_get_url (item);
  gtk_label_set_text (rw->title, title != NULL ? title : "");
  skin_menu_load_avatar (user_data, rw->avatar, url);
}

void
skin_menu_row_factory_unbind (GtkSignalListItemFactory *factory G_GNUC_UNUSED,
                              GtkListItem              *list_item,
                              gpointer                  user_data G_GNUC_UNUSED)
{
  SkinRowWidgets *rw =
    g_object_get_data (G_OBJECT (list_item), "nuvashalauncher-skin-rw");
  if (rw == NULL)
    return;

  nuvashalauncher_users_set_avatar_icon (rw->avatar);
}

void
skin_menu_add_item (NuvashaLauncherSkinMenu *menu, const char *name, const char *url,
                    gint insert_index)
{
  g_autoptr (NuvashaLauncherSkinItem) item =
    nuvashalauncher_skin_item_new (name, url);
  guint count;

  g_hash_table_add (menu->skin_urls, skin_name_for_url (url));
  count = g_list_model_get_n_items (G_LIST_MODEL (menu->skin_store));
  if (insert_index < 0 || (guint) insert_index >= count)
    g_list_store_append (menu->skin_store, item);
  else
    g_list_store_insert (menu->skin_store, (guint) insert_index, item);
}

NuvashaLauncherSkinItem *
skin_menu_get_selected_item (NuvashaLauncherSkinMenu *menu)
{
  if (menu == NULL || menu->skin_selection == NULL)
    return NULL;
  return NUVASHALAUNCHER_SKIN_ITEM (
    gtk_single_selection_get_selected_item (menu->skin_selection));
}

void
skin_menu_select_saved_skin (NuvashaLauncherSkinMenu *menu)
{
  const char *url = menu->account != NULL ? menu->account->avatar_url : NULL;
  GListModel *model = G_LIST_MODEL (menu->skin_store);
  gboolean local;
  guint position = 0;

  if (menu->skin_dirty || url == NULL)
    return;
  local = g_str_has_prefix (url, "file://");
  if (!local && !g_str_has_prefix (url, "http://") && !g_str_has_prefix (url, "https://"))
    return;
  if (local)
    {
      g_autoptr (GFile) file = g_file_new_for_uri (url);
      g_autofree char *path = g_file_get_path (file);
      if (path == NULL || !g_file_test (path, G_FILE_TEST_IS_REGULAR))
        return;
    }

  for (; position < g_list_model_get_n_items (model); position++)
    {
      g_autoptr (NuvashaLauncherSkinItem) item = g_list_model_get_item (model, position);
      if (g_strcmp0 (url, nuvashalauncher_skin_item_get_url (item)) == 0)
        break;
    }
  if (position == g_list_model_get_n_items (model))
    {
      g_autofree char *title = skin_name_for_url (url);
      skin_menu_add_item (menu, title, url, (gint) position);
    }

  menu->applying_profile = TRUE;
  gtk_single_selection_set_selected (menu->skin_selection, position);
  menu->applying_profile = FALSE;
}

static void
apply_active_profile_skin (NuvashaLauncherSkinMenu *menu, JsonObject *profile)
{
  JsonArray *array = nuvashalauncher_json_object_get_array (profile, "skins");
  if (!menu->account || menu->skin_dirty || !array)
    return;
  if (menu->account->avatar_url != NULL &&
      g_str_has_prefix (menu->account->avatar_url, "file://"))
    return;

  for (guint i = 0; i < json_array_get_length (array); i++)
    {
      JsonObject *skin = nuvashalauncher_json_object_of (json_array_get_element (array, i));
      if (!skin)
        continue;
      const char *state = json_object_get_string_member_with_default (skin, "state", "ACTIVE");
      const char *alias = json_object_get_string_member_with_default (skin, "alias", NULL);
      const char *url = json_object_get_string_member_with_default (skin, "url", "");
      const char *variant = json_object_get_string_member_with_default (skin, "variant", NULL);

      if (!g_str_equal (state, "ACTIVE") ||
          (!g_str_has_prefix (url, "https://") && !g_str_has_prefix (url, "http://")) ||
          is_default_skin_alias (alias))
        continue;

      NuvashaLauncherSkinItem *previous = skin_menu_get_selected_item (menu);
      const char *previous_url = previous != NULL
        ? nuvashalauncher_skin_item_get_url (previous) : NULL;
      guint position;
      if (previous_url != NULL && g_strcmp0 (previous_url, url) != 0 &&
          g_list_store_find (menu->skin_store, previous, &position))
        {
          g_autofree char *identity = skin_name_for_url (previous_url);
          g_hash_table_remove (menu->skin_urls, identity);
          menu->applying_profile = TRUE;
          g_list_store_remove (menu->skin_store, position);
          menu->applying_profile = FALSE;
        }
      g_free (menu->account->avatar_url);
      menu->account->avatar_url = g_strdup (url);
      g_free (menu->initial_skin_url);
      menu->initial_skin_url = g_strdup (url);
      if (variant != NULL)
        {
          gboolean slim = g_ascii_strcasecmp (variant, "SLIM") == 0;
          g_free (menu->account->skin_model);
          menu->account->skin_model = g_strdup (slim ? "SLIM" : "CLASSIC");
          g_free (menu->initial_skin_model);
          menu->initial_skin_model = g_strdup (menu->account->skin_model);
          menu->applying_profile = TRUE;
          gtk_check_button_set_active (slim ? menu->slim_model : menu->default_model, TRUE);
          nuvashalauncher_skin_view_set_slim (menu->view, slim);
          menu->applying_profile = FALSE;
        }
      skin_menu_select_saved_skin (menu);
      break;
    }
}

static void
save_cape_choice (NuvashaLauncherSkinMenu *menu)
{
  g_autoptr (GError) error = NULL;
  if (menu->owner == NULL || menu->account == NULL)
    return;
  if (!nuvashalauncher_accounts_update_appearance (menu->owner->accounts, menu->account, &error) && error != NULL)
    skin_menu_show_error (menu, error);
}

static void
clear_profile_capes (NuvashaLauncherSkinMenu *menu)
{
  while (g_list_model_get_n_items (G_LIST_MODEL (menu->cape_list)) > 1)
    gtk_string_list_remove (menu->cape_list,
                            g_list_model_get_n_items (G_LIST_MODEL (menu->cape_list)) - 1);
  g_ptr_array_set_size (menu->cape_ids, 0);
  g_ptr_array_set_size (menu->cape_urls, 0);
  gtk_drop_down_set_selected (menu->capes, 0);
}

static gboolean
set_cape_details (NuvashaLauncherSkinMenu *menu, const char *id, const char *alias, const char *url)
{
  gboolean changed = g_set_str (&menu->account->cape_id, id);
  changed |= g_set_str (&menu->account->cape_alias, alias);
  changed |= g_set_str (&menu->account->cape_url, url);
  return changed;
}

static void
apply_profile_capes (NuvashaLauncherSkinMenu *menu, JsonArray *capes)
{
  const char *active_cape_id = NULL;
  const char *active_cape_alias = NULL;
  const char *active_cape_url = NULL;
  guint selected_cape_idx = 0;

  menu->applying_profile = TRUE;
  for (guint i = 0; i < json_array_get_length (capes); i++)
    {
      JsonObject *object = nuvashalauncher_json_object_of (json_array_get_element (capes, i));
      const char *id = nuvashalauncher_json_nonempty_string (object, "id");
      if (id == NULL)
        continue;

      const char *alias = nuvashalauncher_json_nonempty_string (object, "alias");
      const char *url = nuvashalauncher_json_nonempty_string (object, "url");
      const char *state = nuvashalauncher_json_object_get_string (object, "state");
      gboolean active = g_strcmp0 (state, "ACTIVE") == 0;
      g_ptr_array_add (menu->cape_ids, g_strdup (id));
      g_ptr_array_add (menu->cape_urls, g_strdup (url != NULL ? url : ""));
      gtk_string_list_append (menu->cape_list,
                              alias && !g_str_equal (alias, id) ? alias : _("Cape"));
      if (active)
        {
          active_cape_id = id;
          active_cape_alias = alias != NULL ? alias : id;
          active_cape_url = url;
        }
      /* Keep a user edit made during the fetch. Otherwise show the same
       * active cape that is saved to the account below. */
      if (menu->cape_dirty ? g_strcmp0 (menu->account->cape_id, id) == 0 : active)
        selected_cape_idx = menu->cape_ids->len;
    }
  gtk_drop_down_set_selected (menu->capes, selected_cape_idx);
  if (!menu->cape_dirty)
    load_view_texture (menu->view, active_cape_url, TRUE);
  g_set_str (&menu->initial_cape_id, active_cape_id);
  if (!menu->cape_dirty && menu->account != NULL &&
      set_cape_details (menu, active_cape_id, active_cape_alias, active_cape_url))
    save_cape_choice (menu);
  menu->applying_profile = FALSE;
}

static void
apply_profile_json (NuvashaLauncherSkinMenu *menu, const char *json)
{
  g_autoptr (JsonNode) node = nuvashalauncher_json_parse_root (json, -1, NULL);
  JsonObject *root = nuvashalauncher_json_object_of (node);
  if (root == NULL)
    return;
  menu->applying_profile = TRUE;
  clear_profile_capes (menu);
  menu->applying_profile = FALSE;
  apply_active_profile_skin (menu, root);

  JsonArray *capes = nuvashalauncher_json_object_get_array (root, "capes");
  if (capes != NULL)
    apply_profile_capes (menu, capes);
}

static void
on_capes_loaded (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                 gpointer user_data)
{
  g_autoptr (NuvashaLauncherSkinMenu) menu = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GBytes) bytes =
    nuvashalauncher_minecraft_services_send_finish (result, &error);

  if (bytes != NULL && error == NULL)
    {
      gsize length = 0;
      const char *data = g_bytes_get_data (bytes, &length);
      g_autofree char *json = g_strndup (data, length);
      if (menu->owner != NULL && menu->account != NULL)
        {
          gint64 *fetched = g_new (gint64, 1);
          *fetched = g_get_monotonic_time ();
          const char *key = menu->account->uuid != NULL ? menu->account->uuid : menu->account->id;
          g_hash_table_replace (menu->owner->profile_cache, g_strdup (key), g_strdup (json));
          g_hash_table_replace (menu->owner->profile_times, g_strdup (key), fetched);
        }
      if (!menu->closed && !menu->cape_dirty && !menu->skin_dirty)
        apply_profile_json (menu, json);
    }
  else if (error != NULL)
    g_debug ("Profile refresh failed: %s", error->message);

  if (menu->closed)
    return;
  menu->applying_profile = FALSE;
}

void
skin_menu_on_cape_selected (GObject *object, GParamSpec *pspec G_GNUC_UNUSED,
                            gpointer user_data)
{
  NuvashaLauncherSkinMenu *menu = user_data;
  guint selected = gtk_drop_down_get_selected (GTK_DROP_DOWN (object));

  if (menu->applying_profile)
    return;

  if (menu->account == NULL)
    return;

  menu->cape_dirty = TRUE;
  if (selected == 0 || selected - 1 >= menu->cape_urls->len)
    {
      load_view_texture (menu->view, NULL, TRUE);
      set_cape_details (menu, NULL, NULL, NULL);
      save_cape_choice (menu);
      return;
    }
  const char *cape_url = g_ptr_array_index (menu->cape_urls, selected - 1);
  const char *cape_id = g_ptr_array_index (menu->cape_ids, selected - 1);
  const char *cape_alias = gtk_string_list_get_string (menu->cape_list, selected);
  load_view_texture (menu->view, cape_url, TRUE);
  set_cape_details (menu, cape_id, cape_alias, cape_url);
  save_cape_choice (menu);
}

void
skin_menu_on_model_toggled (GtkCheckButton *button, gpointer user_data)
{
  NuvashaLauncherSkinMenu *menu = user_data;

  if (!gtk_check_button_get_active (button) || menu->applying_profile)
    return;

  nuvashalauncher_skin_view_set_slim (menu->view, menu->slim_model == button);
  if (menu->account != NULL)
    {
      g_autoptr (GError) error = NULL;
      menu->skin_dirty = TRUE;
      g_free (menu->account->skin_model);
      menu->account->skin_model = g_strdup (menu->slim_model == button ? "SLIM" : "CLASSIC");
      if (menu->owner != NULL &&
          !nuvashalauncher_accounts_update_appearance (menu->owner->accounts, menu->account, &error) &&
          error != NULL)
        skin_menu_show_error (menu, error);
    }
}

void
skin_menu_load_profile_skins (NuvashaLauncherSkinMenu *menu)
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
      gint64 *fetched = g_hash_table_lookup (menu->owner->profile_times, key);
      g_autoptr (GSettings) settings = nuvashalauncher_settings_open_gsettings ();
      guint ttl = settings ? g_settings_get_uint (settings, "cache-expiration")
                           : NUVASHALAUNCHER_SETTINGS_DEFAULT_CACHE_EXPIRATION;
      if (fetched != NULL && g_get_monotonic_time () - *fetched < (gint64) ttl * G_USEC_PER_SEC)
        return;
    }
  else if (menu->account->cape_id != NULL && *menu->account->cape_id != '\0')
    {
      const char *label = menu->account->cape_alias != NULL && *menu->account->cape_alias != '\0' &&
                            g_strcmp0 (menu->account->cape_alias, menu->account->cape_id) != 0
                            ? menu->account->cape_alias
                            : _("Cape");
      const char *url = menu->account->cape_url != NULL ? menu->account->cape_url : "";
      menu->applying_profile = TRUE;
      clear_profile_capes (menu);
      g_ptr_array_add (menu->cape_ids, g_strdup (menu->account->cape_id));
      g_ptr_array_add (menu->cape_urls, g_strdup (url));
      gtk_string_list_append (menu->cape_list, label);
      gtk_drop_down_set_selected (menu->capes, 1);
      if (*url != '\0')
        load_view_texture (menu->view, url, TRUE);
      menu->applying_profile = FALSE;
    }
  message = nuvashalauncher_minecraft_services_message (
    SOUP_METHOD_GET, "/minecraft/profile", menu->account->access_token);
  nuvashalauncher_task_scope_unref_when_done (
    nuvashalauncher_minecraft_services_send_async (message, menu->cancellable,
                                                   on_capes_loaded,
                                                   g_object_ref (menu)));
  g_object_unref (message);
}
