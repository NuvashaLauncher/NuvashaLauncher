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

struct _NuvashaLauncherSkinItem
{
  GObject parent_instance;
  char *title;
  char *url;
};

G_DEFINE_TYPE (NuvashaLauncherSkinItem, nuvashalauncher_skin_item, G_TYPE_OBJECT)

enum
{
  SKIN_ITEM_PROP_0,
  SKIN_ITEM_PROP_TITLE,
  SKIN_ITEM_N_PROPS
};

static GParamSpec *skin_item_props[SKIN_ITEM_N_PROPS];

static void
nuvashalauncher_skin_item_finalize (GObject *object)
{
  NuvashaLauncherSkinItem *self = NUVASHALAUNCHER_SKIN_ITEM (object);

  g_clear_pointer (&self->title, g_free);
  g_clear_pointer (&self->url, g_free);
  G_OBJECT_CLASS (nuvashalauncher_skin_item_parent_class)->finalize (object);
}

static void
nuvashalauncher_skin_item_get_property (GObject    *object,
                                        guint       prop_id,
                                        GValue     *value,
                                        GParamSpec *pspec)
{
  NuvashaLauncherSkinItem *self = NUVASHALAUNCHER_SKIN_ITEM (object);

  switch (prop_id)
    {
    case SKIN_ITEM_PROP_TITLE:
      g_value_set_string (value, self->title);
      break;
    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
      break;
    }
}

static void
nuvashalauncher_skin_item_set_property (GObject      *object,
                                        guint         prop_id,
                                        const GValue *value,
                                        GParamSpec   *pspec)
{
  NuvashaLauncherSkinItem *self = NUVASHALAUNCHER_SKIN_ITEM (object);

  switch (prop_id)
    {
    case SKIN_ITEM_PROP_TITLE:
      nuvashalauncher_skin_item_set_title (self, g_value_get_string (value));
      break;
    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
      break;
    }
}

static void
nuvashalauncher_skin_item_class_init (NuvashaLauncherSkinItemClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);

  object_class->finalize = nuvashalauncher_skin_item_finalize;
  object_class->get_property = nuvashalauncher_skin_item_get_property;
  object_class->set_property = nuvashalauncher_skin_item_set_property;

  skin_item_props[SKIN_ITEM_PROP_TITLE] =
    g_param_spec_string ("title", NULL, NULL, NULL,
                         G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY |
                         G_PARAM_STATIC_STRINGS);
  g_object_class_install_properties (object_class, SKIN_ITEM_N_PROPS,
                                     skin_item_props);
}

static void
nuvashalauncher_skin_item_init (NuvashaLauncherSkinItem *self G_GNUC_UNUSED)
{
}

NuvashaLauncherSkinItem *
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

void
nuvashalauncher_skin_item_set_title (NuvashaLauncherSkinItem *self,
                                     const char              *title)
{
  const char *resolved;

  g_return_if_fail (NUVASHALAUNCHER_IS_SKIN_ITEM (self));
  resolved = title != NULL && *title != '\0' ? title : _("Skin");
  if (g_strcmp0 (self->title, resolved) == 0)
    return;
  g_free (self->title);
  self->title = g_strdup (resolved);
  g_object_notify_by_pspec (G_OBJECT (self),
                            skin_item_props[SKIN_ITEM_PROP_TITLE]);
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

static void apply_profile_json (SkinMenu *, const char *);
static void load_profile_skins (SkinMenu *);

typedef struct
{
  SkinMenu *menu;       /* borrowed; cleared on dialog close/free */
  GWeakRef owner_ref;   /* NuvashaLauncherUsersPopover */
  GWeakRef overlay_ref; /* main window AdwToastOverlay */
  char *account_key;
} SkinCallbackCtx;

static void
skin_callback_ctx_free (gpointer data)
{
  SkinCallbackCtx *ctx = data;

  if (ctx == NULL)
    return;
  if (ctx->menu != NULL)
    ctx->menu->callback_ctx = NULL;
  g_weak_ref_clear (&ctx->owner_ref);
  g_weak_ref_clear (&ctx->overlay_ref);
  g_free (ctx->account_key);
  g_free (ctx);
}

static GtkWidget *
skin_callback_ctx_get_overlay (SkinCallbackCtx *ctx)
{
  GtkWidget *overlay;

  if (ctx == NULL)
    return NULL;
  overlay = g_weak_ref_get (&ctx->overlay_ref);
  if (overlay != NULL)
    return overlay;

  g_autoptr (NuvashaLauncherUsersPopover) owner = g_weak_ref_get (&ctx->owner_ref);
  if (owner == NULL)
    return NULL;
  return g_weak_ref_get (&owner->toast_overlay);
}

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
  if (menu->callback_ctx != NULL)
    {
      ((SkinCallbackCtx *) menu->callback_ctx)->menu = NULL;
      menu->callback_ctx = NULL;
    }
  g_clear_pointer (&menu->initial_skin_url, g_free);
  g_clear_pointer (&menu->initial_skin_model, g_free);
  g_clear_pointer (&menu->initial_cape_id, g_free);
  g_clear_pointer (&menu->service, nuvashalauncher_skin_service_unref);
  g_clear_signal_handler (&menu->selection_handler, menu->skin_selection);
  g_clear_object (&menu->cancellable);
  g_clear_pointer (&menu->cape_ids, g_ptr_array_unref);
  g_clear_pointer (&menu->cape_urls, g_ptr_array_unref);
  g_clear_pointer (&menu->skin_urls, g_hash_table_unref);
  g_clear_pointer (&menu->deleted_skin_ids, g_hash_table_unref);
  g_clear_pointer (&menu->account, nuvashalauncher_account_free);
  g_clear_object (&menu->skin_selection);
  g_clear_object (&menu->skin_store);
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
  if (menu->closed)
    {
      g_autoptr (GtkWidget) overlay =
        skin_callback_ctx_get_overlay (menu->callback_ctx);
      if (overlay != NULL)
        nuvashalauncher_ui_error_toast (overlay, overlay, error);
      return;
    }
  nuvashalauncher_ui_show_error (GTK_WIDGET (menu->dialog),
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

  /* Profile/cape requests belong to the dialog and can stop here. Skin and
   * cape uploads are queued on close and continue in the background. */
  menu->closed = TRUE;
  if (menu->service != NULL && menu->account != NULL)
    {
      NuvashaLauncherSkinItem *item = skin_menu_get_selected_item (menu);
      const char *cur_url = item != NULL
        ? nuvashalauncher_skin_item_get_url (item)
        : menu->account->avatar_url;
      const char *cur_model = menu->account->skin_model != NULL
        ? menu->account->skin_model : "CLASSIC";
      const char *init_model = menu->initial_skin_model != NULL
        ? menu->initial_skin_model : "CLASSIC";
      gboolean skin_changed =
        g_strcmp0 (cur_url, menu->initial_skin_url) != 0 ||
        g_ascii_strcasecmp (cur_model, init_model) != 0;

      if (skin_changed && cur_url != NULL && *cur_url != '\0')
        nuvashalauncher_skin_service_upload_skin (menu->service, cur_url, cur_model);

      if (g_strcmp0 (menu->account->cape_id, menu->initial_cape_id) != 0)
        nuvashalauncher_skin_service_set_cape (menu->service, menu->account->cape_id);
    }

  if (menu->callback_ctx != NULL)
    {
      ((SkinCallbackCtx *) menu->callback_ctx)->menu = NULL;
      menu->callback_ctx = NULL;
    }
  g_clear_pointer (&menu->service, nuvashalauncher_skin_service_unref);
  g_cancellable_cancel (menu->cancellable);
  g_clear_signal_handler (&menu->selection_handler, menu->skin_selection);
  if (menu->skins != NULL)
    gtk_list_view_set_model (menu->skins, NULL);
  skin_menu_unref (menu);
}

static void
skin_callback_ctx_invalidate_profile_cache (SkinCallbackCtx *ctx)
{
  if (ctx == NULL || ctx->account_key == NULL)
    return;

  g_autoptr (NuvashaLauncherUsersPopover) owner = g_weak_ref_get (&ctx->owner_ref);
  if (owner != NULL && owner->profile_cache != NULL)
    g_hash_table_remove (owner->profile_cache, ctx->account_key);
}

static void
on_skin_service_upload_succeeded (gpointer user_data)
{
  SkinCallbackCtx *ctx = user_data;

  if (ctx == NULL)
    return;
  if (ctx->menu != NULL && !ctx->menu->closed && ctx->menu->operation_status != NULL)
    nuvashalauncher_ui_clear_error_label (ctx->menu->operation_status);
  skin_callback_ctx_invalidate_profile_cache (ctx);
}

static void
on_skin_service_delete_succeeded (gpointer user_data)
{
  SkinCallbackCtx *ctx = user_data;

  if (ctx == NULL)
    return;
  skin_callback_ctx_invalidate_profile_cache (ctx);
}

static void
on_skin_service_error (const GError *error, gpointer user_data)
{
  SkinCallbackCtx *ctx = user_data;

  if (ctx == NULL || nuvashalauncher_error_is_cancelled (error))
    return;
  if (g_error_matches (error, NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR,
                        NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR_RATE_LIMITED))
    return;

  g_autoptr (GtkWidget) overlay = skin_callback_ctx_get_overlay (ctx);
  if (overlay != NULL)
    nuvashalauncher_ui_error_toast (overlay, overlay, error);
}

static const NuvashaLauncherSkinServiceCallbacks skin_service_callbacks = {
  .on_upload_succeeded = on_skin_service_upload_succeeded,
  .on_delete_succeeded = on_skin_service_delete_succeeded,
  .on_error = on_skin_service_error,
};

typedef struct
{
  SkinMenu *menu;
  GtkBox *card;
  GtkImage *avatar;
  GtkLabel *title;
  GtkImage *check;
  NuvashaLauncherSkinItem *item;
  gulong title_handler;
} SkinRowWidgets;

static void
skin_row_widgets_free (gpointer ptr)
{
  SkinRowWidgets *rw = ptr;

  if (rw == NULL)
    return;
  g_clear_signal_handler (&rw->title_handler, rw->item);
  g_clear_object (&rw->item);
  g_free (rw);
}

static void
on_skin_item_title_changed (NuvashaLauncherSkinItem *item,
                            GParamSpec              *pspec G_GNUC_UNUSED,
                            gpointer                 user_data)
{
  SkinRowWidgets *rw = user_data;
  const char *title = nuvashalauncher_skin_item_get_title (item);

  gtk_label_set_text (rw->title, title != NULL ? title : "");
}

void
skin_menu_load_avatar (SkinMenu *menu, GtkImage *image, const char *url)
{
  g_object_set_data_full (G_OBJECT (image), "nuvashalauncher-avatar-url",
                          g_strdup (url != NULL ? url : ""), g_free);
  nuvashalauncher_users_set_avatar_icon (image);

  if (url == NULL || *url == '\0')
    return;

  if (g_str_has_prefix (url, "file://"))
    {
      g_autoptr (GFile) file = g_file_new_for_uri (url);
      g_autofree char *path = g_file_get_path (file);
      if (path == NULL || !nuvashalauncher_users_set_local_avatar (image, path))
        nuvashalauncher_users_set_avatar_icon (image);
    }
  else if (menu != NULL && !menu->closed && menu->owner != NULL)
    nuvashalauncher_users_set_avatar (menu->owner, image, url);
}

static void
skin_row_factory_setup (GtkSignalListItemFactory *factory G_GNUC_UNUSED,
                        GtkListItem              *list_item,
                        gpointer                  user_data)
{
  SkinMenu *menu = user_data;
  SkinRowWidgets *rw = g_new0 (SkinRowWidgets, 1);

  rw->menu = menu;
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
                          rw, skin_row_widgets_free);
}

static void
skin_row_factory_bind (GtkSignalListItemFactory *factory G_GNUC_UNUSED,
                       GtkListItem              *list_item,
                       gpointer                  user_data G_GNUC_UNUSED)
{
  SkinRowWidgets *rw =
    g_object_get_data (G_OBJECT (list_item), "nuvashalauncher-skin-rw");
  NuvashaLauncherSkinItem *item = gtk_list_item_get_item (list_item);
  const char *title;
  const char *url;

  if (rw == NULL || item == NULL)
    return;

  rw->item = g_object_ref (item);
  title = nuvashalauncher_skin_item_get_title (item);
  url = nuvashalauncher_skin_item_get_url (item);
  gtk_label_set_text (rw->title, title != NULL ? title : "");
  rw->title_handler =
    g_signal_connect (item, "notify::title",
                      G_CALLBACK (on_skin_item_title_changed), rw);
  skin_menu_load_avatar (rw->menu, rw->avatar, url);
}

static void
skin_row_factory_unbind (GtkSignalListItemFactory *factory G_GNUC_UNUSED,
                         GtkListItem              *list_item,
                         gpointer                  user_data G_GNUC_UNUSED)
{
  SkinRowWidgets *rw =
    g_object_get_data (G_OBJECT (list_item), "nuvashalauncher-skin-rw");
  if (rw == NULL)
    return;

  g_clear_signal_handler (&rw->title_handler, rw->item);
  g_object_set_data_full (G_OBJECT (rw->avatar), "nuvashalauncher-avatar-url",
                          g_strdup (""), g_free);
  nuvashalauncher_users_set_avatar_icon (rw->avatar);
  g_clear_object (&rw->item);
}

static void
skin_row_factory_teardown (GtkSignalListItemFactory *factory G_GNUC_UNUSED,
                           GtkListItem              *list_item,
                           gpointer                  user_data G_GNUC_UNUSED)
{
  SkinRowWidgets *rw =
    g_object_get_data (G_OBJECT (list_item), "nuvashalauncher-skin-rw");
  if (rw != NULL)
    {
      g_clear_signal_handler (&rw->title_handler, rw->item);
      g_clear_object (&rw->item);
    }
  g_object_set_data (G_OBJECT (list_item), "nuvashalauncher-skin-rw", NULL);
}

NuvashaLauncherSkinItem *
skin_menu_add_item (SkinMenu *menu, const char *name, const char *url,
                    gint insert_index)
{
  g_autoptr (NuvashaLauncherSkinItem) item =
    nuvashalauncher_skin_item_new (name, url);
  guint count;

  if (url != NULL)
    {
      g_autofree char *identity = skin_name_for_url (url);
      g_hash_table_add (menu->skin_urls, g_strdup (identity));
    }

  count = g_list_model_get_n_items (G_LIST_MODEL (menu->skin_store));
  if (insert_index < 0 || (guint) insert_index >= count)
    g_list_store_append (menu->skin_store, item);
  else
    g_list_store_insert (menu->skin_store, (guint) insert_index, item);

  return item;
}

NuvashaLauncherSkinItem *
skin_menu_get_selected_item (SkinMenu *menu)
{
  if (menu == NULL || menu->skin_selection == NULL)
    return NULL;
  return NUVASHALAUNCHER_SKIN_ITEM (
    gtk_single_selection_get_selected_item (menu->skin_selection));
}

static void
on_local_skin_found (const char *title, const char *url, gpointer user_data)
{
  SkinMenu *menu = user_data;

  if (menu == NULL || menu->closed || menu->skin_store == NULL)
    return;
  skin_menu_add_item (menu, title, url, -1);
}

static void
select_saved_skin (SkinMenu *menu)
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
apply_active_profile_skin (SkinMenu *menu, JsonObject *profile)
{
  JsonNode *skins = json_object_get_member (profile, "skins");
  JsonArray *array;

  if (menu->account == NULL || menu->skin_dirty || skins == NULL ||
      !JSON_NODE_HOLDS_ARRAY (skins))
    return;
  if (menu->account->avatar_url != NULL &&
      g_str_has_prefix (menu->account->avatar_url, "file://"))
    return;

  array = json_node_get_array (skins);
  for (guint i = 0; i < json_array_get_length (array); i++)
    {
      JsonNode *node = json_array_get_element (array, i);
      if (!JSON_NODE_HOLDS_OBJECT (node))
        continue;

      JsonObject *skin = json_node_get_object (node);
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
      select_saved_skin (menu);
      break;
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
  menu->applying_profile = TRUE;
  clear_profile_capes (menu);
  menu->applying_profile = FALSE;
  apply_active_profile_skin (menu, json_node_get_object (root));

  node = json_object_get_member (json_node_get_object (root), "capes");
  if (node != NULL && JSON_NODE_HOLDS_ARRAY (node))
    {
      const char *active_cape_id = NULL;
      guint selected_cape_idx = 0;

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
          if (state != NULL && g_str_equal (state, "ACTIVE"))
            active_cape_id = id;
          if (!menu->cape_dirty &&
              ((state != NULL && g_str_equal (state, "ACTIVE")) ||
               (menu->account != NULL && menu->account->cape_id != NULL &&
                g_str_equal (menu->account->cape_id, id))))
            {
              selected_cape_idx = menu->cape_ids->len;
              if (url != NULL && *url != '\0')
                load_view_texture (menu->view, url, TRUE);
            }
          else if (menu->cape_dirty && menu->account != NULL &&
                   menu->account->cape_id != NULL &&
                   g_str_equal (menu->account->cape_id, id))
            {
              selected_cape_idx = menu->cape_ids->len;
            }
        }
      if (selected_cape_idx > 0)
        gtk_drop_down_set_selected (menu->capes, selected_cape_idx);
      g_free (menu->initial_cape_id);
      menu->initial_cape_id = g_strdup (active_cape_id);
      if (!menu->cape_dirty && menu->account != NULL &&
          g_strcmp0 (menu->account->cape_id, active_cape_id) != 0)
        {
          g_free (menu->account->cape_id);
          menu->account->cape_id = g_strdup (active_cape_id);
          save_cape_choice (menu);
        }
      menu->applying_profile = FALSE;
    }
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

  menu->cape_dirty = TRUE;
  if (selected == 0 || selected - 1 >= menu->cape_urls->len)
    {
      nuvashalauncher_skin_view_set_cape (menu->view, NULL);
      g_free (menu->account->cape_id);
      menu->account->cape_id = NULL;
      save_cape_choice (menu);
      return;
    }
  load_view_texture (menu->view,
                     g_ptr_array_index (menu->cape_urls, selected - 1), TRUE);
  g_free (menu->account->cape_id);
  menu->account->cape_id = g_strdup (g_ptr_array_index (menu->cape_ids, selected - 1));
  save_cape_choice (menu);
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
      menu->skin_dirty = TRUE;
      g_free (menu->account->skin_model);
      menu->account->skin_model = g_strdup (menu->slim_model == button ? "SLIM" : "CLASSIC");
      if (menu->owner != NULL &&
          !nuvashalauncher_accounts_update (menu->owner->accounts, menu->account, &error) &&
          error != NULL)
        skin_menu_show_error (menu, error);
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

static void
on_skin_items_changed (GListModel *model, guint position G_GNUC_UNUSED,
                       guint removed G_GNUC_UNUSED, guint added G_GNUC_UNUSED,
                       GtkWidget *empty)
{
  gtk_widget_set_visible (empty, g_list_model_get_n_items (model) == 0);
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
  GtkWidget *empty = GTK_WIDGET (gtk_builder_get_object (content_builder, "empty-skins"));
  GtkButton *add = GTK_BUTTON (gtk_builder_get_object (content_builder, "add-skin"));
  GListStore *skin_store = g_list_store_new (NUVASHALAUNCHER_TYPE_SKIN_ITEM);
  GtkSingleSelection *skin_selection =
    gtk_single_selection_new (G_LIST_MODEL (g_object_ref (skin_store)));
  GtkListItemFactory *factory = gtk_signal_list_item_factory_new ();
  GtkListView *skins = NULL;
  NuvashaLauncherSkinView *preview = NUVASHALAUNCHER_SKIN_VIEW (gtk_builder_get_object (content_builder, "preview"));
  GtkCheckButton *default_model = GTK_CHECK_BUTTON (gtk_builder_get_object (content_builder, "classic-model"));
  GtkCheckButton *slim_model = GTK_CHECK_BUTTON (gtk_builder_get_object (content_builder, "slim-model"));
  GtkStringList *cape_list = gtk_string_list_new ((const char *[]) { _("No cape"), NULL });
  GtkDropDown *capes = GTK_DROP_DOWN (gtk_builder_get_object (content_builder, "capes"));
  GtkButton *import = GTK_BUTTON (gtk_builder_get_object (content_builder, "import"));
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

  gtk_single_selection_set_autoselect (skin_selection, FALSE);
  gtk_single_selection_set_can_unselect (skin_selection, FALSE);
  g_signal_connect (factory, "setup", G_CALLBACK (skin_row_factory_setup), data);
  g_signal_connect (factory, "bind", G_CALLBACK (skin_row_factory_bind), data);
  g_signal_connect (factory, "unbind", G_CALLBACK (skin_row_factory_unbind), data);
  g_signal_connect (factory, "teardown", G_CALLBACK (skin_row_factory_teardown), data);
  skins = GTK_LIST_VIEW (gtk_list_view_new (GTK_SELECTION_MODEL (g_object_ref (skin_selection)),
                                            factory));
  gtk_widget_set_hexpand (GTK_WIDGET (skins), TRUE);
  gtk_widget_set_vexpand (GTK_WIDGET (skins), TRUE);
  gtk_widget_add_css_class (GTK_WIDGET (skins), "nuvashalauncher-virtual-list");
  gtk_scrolled_window_set_child (scroller, GTK_WIDGET (skins));
  g_object_bind_property (empty, "visible", scroller, "visible",
                          G_BINDING_SYNC_CREATE | G_BINDING_INVERT_BOOLEAN);
  g_signal_connect_object (skin_store, "items-changed",
                           G_CALLBACK (on_skin_items_changed), empty, 0);

  data->image = g_object_ref (image);
  g_ref_count_init (&data->refs);
  data->view = g_object_ref (preview);
  data->owner = owner;
  if (owner != NULL)
    g_object_add_weak_pointer (G_OBJECT (owner), (gpointer *) &data->owner);
  data->dialog = dialog;
  data->skin_store = skin_store;
  data->skin_selection = skin_selection;
  data->skins = g_object_ref (skins);
  data->cape_list = cape_list;
  data->cape_ids = g_ptr_array_new_with_free_func (g_free);
  data->cape_urls = g_ptr_array_new_with_free_func (g_free);
  data->skin_urls = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  data->deleted_skin_ids = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  data->capes = capes;
  data->account = account != NULL ? nuvashalauncher_account_copy (account) : NULL;
  if (data->account != NULL)
    {
      data->initial_skin_url = g_strdup (data->account->avatar_url);
      data->initial_skin_model = g_strdup (data->account->skin_model);
      data->initial_cape_id = g_strdup (data->account->cape_id);
    }
  {
    SkinCallbackCtx *ctx = g_new0 (SkinCallbackCtx, 1);
    g_autoptr (GtkWidget) overlay = owner != NULL
      ? g_weak_ref_get (&owner->toast_overlay)
      : NULL;

    if (overlay == NULL && owner != NULL)
      {
        GtkWidget *found =
          gtk_widget_get_ancestor (GTK_WIDGET (owner), ADW_TYPE_TOAST_OVERLAY);
        if (found != NULL)
          overlay = g_object_ref (found);
      }

    ctx->menu = data;
    g_weak_ref_init (&ctx->owner_ref, owner);
    g_weak_ref_init (&ctx->overlay_ref, overlay);
    if (data->account != NULL)
      ctx->account_key = g_strdup (data->account->uuid != NULL
                                     ? data->account->uuid : data->account->id);
    data->callback_ctx = ctx;
    data->service = nuvashalauncher_skin_service_new (data->account,
                                                      &skin_service_callbacks,
                                                      ctx,
                                                      skin_callback_ctx_free);
  }
  data->remove_button = remove;
  gtk_widget_set_sensitive (GTK_WIDGET (remove), FALSE);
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
  g_object_set_data (G_OBJECT (slim_model), "nuvashalauncher-slim", GINT_TO_POINTER (1));
  g_signal_connect (import, "clicked", G_CALLBACK (skin_menu_on_import_clicked), data);
  g_signal_connect (add, "clicked", G_CALLBACK (skin_menu_on_import_clicked), data);
  g_signal_connect (open_skins, "clicked", G_CALLBACK (skin_menu_on_open_skins_clicked), data);
  g_signal_connect (remove, "clicked", G_CALLBACK (skin_menu_on_remove_clicked), data);
  data->selection_handler =
    g_signal_connect (data->skin_selection, "notify::selected-item",
                      G_CALLBACK (skin_menu_on_selection_changed), data);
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
  nuvashalauncher_ui_prepare_icon_button (GTK_WIDGET (open_skins), _("Open folder"));
  nuvashalauncher_ui_prepare_icon_button (GTK_WIDGET (remove), _("Delete"));
  gtk_widget_set_hexpand (GTK_WIDGET (import), FALSE);
  gtk_widget_set_hexpand (GTK_WIDGET (remove), FALSE);
  gtk_widget_set_hexpand (GTK_WIDGET (open_skins), FALSE);
  gtk_widget_set_halign (GTK_WIDGET (remove), GTK_ALIGN_END);
  gtk_accessible_update_property (GTK_ACCESSIBLE (import),
                                  GTK_ACCESSIBLE_PROPERTY_LABEL,
                                  _("Import skin…"), -1);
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
  append_local_skins (G_OBJECT (data->skins), data->cancellable,
                      data->skin_urls, data->deleted_skin_ids,
                      on_local_skin_found, skin_menu_ref (data),
                      (GDestroyNotify) skin_menu_unref);
  select_saved_skin (data);
  g_signal_connect (capes, "notify::selected", G_CALLBACK (on_cape_selected), data);
  load_profile_skins (data);
  return dialog;
}
