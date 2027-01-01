/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Account skin manager dialog controller (NuvashaLauncherSkinMenu GObject). */
#include "config.h"
#include "users-popover-skin-private.h"
#include "accounts/minecraft-services.h"
#include "util/i18n.h"
#include "widgets/ui-feedback.h"

typedef struct
{
  NuvashaLauncherSkinMenu *menu; /* borrowed; cleared on dialog close/free */
  GWeakRef owner_ref;            /* NuvashaLauncherUsersPopover */
  GWeakRef overlay_ref;          /* main window AdwToastOverlay */
  char *account_key;
  char *reset_account;
} SkinCallbackCtx;

G_DEFINE_FINAL_TYPE (NuvashaLauncherSkinMenu, nuvashalauncher_skin_menu, G_TYPE_OBJECT)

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
  g_free (ctx->reset_account);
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

static void
nuvashalauncher_skin_menu_finalize (GObject *object)
{
  NuvashaLauncherSkinMenu *menu = NUVASHALAUNCHER_SKIN_MENU (object);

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
  g_clear_object (&menu->service);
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

  G_OBJECT_CLASS (nuvashalauncher_skin_menu_parent_class)->finalize (object);
}

static void
nuvashalauncher_skin_menu_class_init (NuvashaLauncherSkinMenuClass *klass)
{
  G_OBJECT_CLASS (klass)->finalize = nuvashalauncher_skin_menu_finalize;
}

static void
nuvashalauncher_skin_menu_init (NuvashaLauncherSkinMenu *self G_GNUC_UNUSED)
{
}

void
skin_menu_show_error (NuvashaLauncherSkinMenu *menu, const GError *error)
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
  NuvashaLauncherSkinMenu *menu = user_data;

  menu->closed = TRUE;
}

static void
on_skin_dialog_closed (AdwDialog *dialog G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherSkinMenu *menu = user_data;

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

      /* Closing the dialog must not undo a reset still awaiting the service. */
      SkinCallbackCtx *ctx = menu->callback_ctx;
      if ((!ctx || !ctx->reset_account) && menu->skin_dirty && skin_changed && cur_url != NULL && *cur_url != '\0')
        nuvashalauncher_skin_service_upload_skin (menu->service, cur_url, cur_model);

      if (g_strcmp0 (menu->account->cape_id, menu->initial_cape_id) != 0)
        nuvashalauncher_skin_service_set_cape (menu->service, menu->account->cape_id);
    }

  if (menu->callback_ctx != NULL)
    {
      ((SkinCallbackCtx *) menu->callback_ctx)->menu = NULL;
      menu->callback_ctx = NULL;
    }
  g_clear_object (&menu->service);
  g_cancellable_cancel (menu->cancellable);
  g_clear_signal_handler (&menu->selection_handler, menu->skin_selection);
  if (menu->skins != NULL)
    gtk_list_view_set_model (menu->skins, NULL);
  g_object_unref (menu);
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
on_skin_service_upload_succeeded (NuvashaLauncherSkinService *service G_GNUC_UNUSED,
                                  gpointer                    user_data)
{
  SkinCallbackCtx *ctx = user_data;

  if (ctx == NULL)
    return;
  if (ctx->menu != NULL && !ctx->menu->closed && ctx->menu->operation_status != NULL)
    nuvashalauncher_ui_clear_error_label (ctx->menu->operation_status);
  skin_callback_ctx_invalidate_profile_cache (ctx);
}

static void
on_reset_response (AdwAlertDialog *dialog G_GNUC_UNUSED, const char *response,
                   NuvashaLauncherSkinMenu *menu)
{
  if (menu->closed || !g_str_equal (response, "reset"))
    return;
  SkinCallbackCtx *ctx = menu->callback_ctx;
  if (!ctx || ctx->reset_account || !menu->account)
    return;
  if (!nuvashalauncher_account_token_is_valid (menu->account, g_get_real_time () / G_USEC_PER_SEC))
    {
      gtk_label_set_text (menu->operation_status, _("Your saved sign-in is no longer valid. Sign in again."));
      gtk_widget_set_visible (GTK_WIDGET (menu->operation_status), TRUE);
      return;
    }
  ctx->reset_account = g_strdup (menu->account->id);
  nuvashalauncher_skin_service_delete_active_skin (menu->service, NULL);
}

static void
on_reset_clicked (GtkButton *button, NuvashaLauncherSkinMenu *menu)
{
  AdwAlertDialog *alert = nuvashalauncher_ui_action_dialog (
    _("Reset Online Skin?"), _("Your Minecraft account will use its default skin. Skins in your library will be kept."),
    "reset", _("Reset"), ADW_RESPONSE_DESTRUCTIVE);
  g_signal_connect_object (alert, "response", G_CALLBACK (on_reset_response), menu, 0);
  adw_dialog_present (ADW_DIALOG (alert), GTK_WIDGET (button));
}

static void
on_skin_service_delete_succeeded (NuvashaLauncherSkinService *service G_GNUC_UNUSED,
                                  gpointer                    user_data)
{
  SkinCallbackCtx *ctx = user_data;

  if (ctx == NULL)
    return;
  if (ctx->menu != NULL && !ctx->menu->closed)
    {
      ctx->menu->skin_dirty = FALSE;
      nuvashalauncher_ui_clear_error_label (ctx->menu->operation_status);
      g_clear_pointer (&ctx->menu->account->avatar_url, g_free);
      g_clear_pointer (&ctx->menu->account->skin_model, g_free);
      g_clear_pointer (&ctx->menu->initial_skin_url, g_free);
      gtk_single_selection_set_selected (ctx->menu->skin_selection, GTK_INVALID_LIST_POSITION);
    }
  skin_callback_ctx_invalidate_profile_cache (ctx);
  g_autofree char *id = g_steal_pointer (&ctx->reset_account);
  g_autoptr (NuvashaLauncherUsersPopover) owner = g_weak_ref_get (&ctx->owner_ref);
  if (!id || !owner || !owner->accounts)
    return;
  const NuvashaLauncherAccount *current = nuvashalauncher_accounts_find (owner->accounts, id);
  if (!current)
    return;
  NuvashaLauncherAccount appearance = *current;
  appearance.avatar_url = NULL;
  appearance.skin_model = NULL;
  g_autoptr (GError) error = NULL;
  if (!nuvashalauncher_accounts_update_appearance (owner->accounts, &appearance, &error))
    {
      g_autoptr (GtkWidget) overlay = skin_callback_ctx_get_overlay (ctx);
      if (ctx->menu && !ctx->menu->closed)
        skin_menu_show_error (ctx->menu, error);
      else if (overlay)
        nuvashalauncher_ui_error_toast (overlay, overlay, error);
    }
}

static void
on_skin_service_error (NuvashaLauncherSkinService *service G_GNUC_UNUSED,
                       const GError               *error,
                       gpointer                    user_data)
{
  SkinCallbackCtx *ctx = user_data;

  if (ctx == NULL || nuvashalauncher_error_is_cancelled (error))
    return;
  if (ctx->reset_account)
    {
      g_clear_pointer (&ctx->reset_account, g_free);
      if (ctx->menu && !ctx->menu->closed)
        {
          skin_menu_show_error (ctx->menu, error);
          return;
        }
    }
  if (g_error_matches (error, NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR,
                        NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR_RATE_LIMITED))
    return;

  g_autoptr (GtkWidget) overlay = skin_callback_ctx_get_overlay (ctx);
  if (overlay != NULL)
    nuvashalauncher_ui_error_toast (overlay, overlay, error);
}

static void
on_skin_items_changed (GListModel *model, guint position G_GNUC_UNUSED,
                       guint removed G_GNUC_UNUSED, guint added G_GNUC_UNUSED,
                       GtkWidget *empty)
{
  gtk_widget_set_visible (empty, g_list_model_get_n_items (model) == 0);
}

#define NUVASHALAUNCHER_TYPE_SKIN_CONTENT (nuvashalauncher_skin_content_get_type ())
G_DECLARE_FINAL_TYPE (NuvashaLauncherSkinContent, nuvashalauncher_skin_content,
                      NUVASHALAUNCHER, SKIN_CONTENT, GtkBox)

struct _NuvashaLauncherSkinContent
{
  GtkBox parent_instance;

  GtkBox *left;
  GtkBox *right;
  NuvashaLauncherSkinView *preview;
  GtkDropDown *capes;
  GtkCheckButton *classic_model;
  GtkCheckButton *slim_model;
  GtkWidget *empty_skins;
  GtkButton *add_skin;
  GtkScrolledWindow *scroller;
  GtkButton *import;
  GtkButton *open_skins;
  GtkButton *remove;
  GtkButton *reset;
  GtkLabel *operation_status;
  GtkLabel *preview_error;
};

G_DEFINE_FINAL_TYPE (NuvashaLauncherSkinContent, nuvashalauncher_skin_content, GTK_TYPE_BOX)

static void
nuvashalauncher_skin_content_dispose (GObject *object)
{
  gtk_widget_dispose_template (GTK_WIDGET (object), NUVASHALAUNCHER_TYPE_SKIN_CONTENT);
  G_OBJECT_CLASS (nuvashalauncher_skin_content_parent_class)->dispose (object);
}

static void
nuvashalauncher_skin_content_class_init (NuvashaLauncherSkinContentClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  g_type_ensure (NUVASHALAUNCHER_TYPE_SKIN_VIEW);
  object_class->dispose = nuvashalauncher_skin_content_dispose;

  gtk_widget_class_set_template_from_resource (
    widget_class, NUVASHALAUNCHER_RESOURCE_PATH "/ui/skin-content.ui");
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherSkinContent, left);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherSkinContent, right);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherSkinContent, preview);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherSkinContent, capes);
  gtk_widget_class_bind_template_child_full (
    widget_class, "classic-model", FALSE, G_STRUCT_OFFSET (NuvashaLauncherSkinContent, classic_model));
  gtk_widget_class_bind_template_child_full (
    widget_class, "slim-model", FALSE, G_STRUCT_OFFSET (NuvashaLauncherSkinContent, slim_model));
  gtk_widget_class_bind_template_child_full (
    widget_class, "empty-skins", FALSE, G_STRUCT_OFFSET (NuvashaLauncherSkinContent, empty_skins));
  gtk_widget_class_bind_template_child_full (
    widget_class, "add-skin", FALSE, G_STRUCT_OFFSET (NuvashaLauncherSkinContent, add_skin));
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherSkinContent, scroller);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherSkinContent, import);
  gtk_widget_class_bind_template_child_full (
    widget_class, "open-skins", FALSE, G_STRUCT_OFFSET (NuvashaLauncherSkinContent, open_skins));
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherSkinContent, remove);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherSkinContent, reset);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherSkinContent, operation_status);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherSkinContent, preview_error);
}

static void
nuvashalauncher_skin_content_init (NuvashaLauncherSkinContent *self)
{
  gtk_widget_init_template (GTK_WIDGET (self));
}

AdwDialog *
nuvashalauncher_users_skin_menu_new (NuvashaLauncherUsersPopover *owner,
                                     GtkImage                    *image,
                                     NuvashaLauncherAccount      *account)
{
  AdwDialog *dialog = adw_dialog_new ();
  AdwHeaderBar *header = ADW_HEADER_BAR (adw_header_bar_new ());
  AdwToolbarView *toolbar = ADW_TOOLBAR_VIEW (adw_toolbar_view_new ());
  NuvashaLauncherSkinContent *content =
    g_object_new (NUVASHALAUNCHER_TYPE_SKIN_CONTENT, NULL);
  GtkBox *left = content->left;
  GtkScrolledWindow *scroller = content->scroller;
  GtkWidget *empty = content->empty_skins;
  GtkButton *add = content->add_skin;
  GListStore *skin_store = g_list_store_new (NUVASHALAUNCHER_TYPE_SKIN_ITEM);
  GtkSingleSelection *skin_selection =
    gtk_single_selection_new (G_LIST_MODEL (g_object_ref (skin_store)));
  GtkListItemFactory *factory = gtk_signal_list_item_factory_new ();
  GtkListView *skins = NULL;
  NuvashaLauncherSkinView *preview = content->preview;
  GtkCheckButton *default_model = content->classic_model;
  GtkCheckButton *slim_model = content->slim_model;
  GtkStringList *cape_list = gtk_string_list_new ((const char *[]) { _("No cape"), NULL });
  GtkDropDown *capes = content->capes;
  GtkButton *import = content->import;
  GtkButton *open_skins = content->open_skins;
  GtkButton *remove = content->remove;
  gtk_drop_down_set_model (capes, G_LIST_MODEL (cape_list));
  NuvashaLauncherSkinMenu *data =
    g_object_new (NUVASHALAUNCHER_TYPE_SKIN_MENU, NULL);

  gtk_single_selection_set_autoselect (skin_selection, FALSE);
  gtk_single_selection_set_can_unselect (skin_selection, FALSE);
  g_signal_connect_object (factory, "setup", G_CALLBACK (skin_menu_row_factory_setup), data, 0);
  g_signal_connect_object (factory, "bind", G_CALLBACK (skin_menu_row_factory_bind), data, 0);
  g_signal_connect_object (factory, "unbind", G_CALLBACK (skin_menu_row_factory_unbind), data, 0);
  skins = GTK_LIST_VIEW (gtk_list_view_new (GTK_SELECTION_MODEL (g_object_ref (skin_selection)),
                                            factory));
  gtk_widget_set_hexpand (GTK_WIDGET (skins), TRUE);
  gtk_widget_set_vexpand (GTK_WIDGET (skins), TRUE);
  gtk_widget_add_css_class (GTK_WIDGET (skins), "nuvashalauncher-virtual-list");
  gtk_scrolled_window_set_child (scroller, GTK_WIDGET (skins));
  g_object_bind_property (empty, "visible", scroller, "visible",
                          G_BINDING_SYNC_CREATE | G_BINDING_INVERT_BOOLEAN);
  g_object_bind_property (empty, "visible", left, "visible",
                          G_BINDING_SYNC_CREATE | G_BINDING_INVERT_BOOLEAN);
  g_signal_connect_object (skin_store, "items-changed",
                           G_CALLBACK (on_skin_items_changed), empty, 0);

  data->image = g_object_ref (image);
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
    data->service = nuvashalauncher_skin_service_new (data->account);
    g_object_set_data_full (G_OBJECT (data->service), "callback-ctx",
                            ctx, skin_callback_ctx_free);
    g_signal_connect (data->service, "upload-succeeded",
                      G_CALLBACK (on_skin_service_upload_succeeded), ctx);
    g_signal_connect (data->service, "delete-succeeded",
                      G_CALLBACK (on_skin_service_delete_succeeded), ctx);
    g_signal_connect (data->service, "error",
                      G_CALLBACK (on_skin_service_error), ctx);
    nuvashalauncher_skin_service_set_classic_preparer (
      data->service, nuvashalauncher_skin_prepare_classic_upload);
  }
  data->remove_button = remove;
  gtk_widget_set_sensitive (GTK_WIDGET (remove), FALSE);
  data->operation_status = g_object_ref (content->operation_status);
  GtkLabel *preview_error = content->preview_error;
  g_object_bind_property (data->service, "busy", content, "sensitive",
                          G_BINDING_SYNC_CREATE | G_BINDING_INVERT_BOOLEAN);
  g_object_set_data_full (G_OBJECT (preview), "preview-error",
                          g_object_ref (preview_error), g_object_unref);
  data->default_model = default_model;
  data->slim_model = slim_model;
  data->cancellable = g_cancellable_new ();
  g_signal_connect_object (import, "clicked", G_CALLBACK (skin_menu_on_import_clicked), data, 0);
  g_signal_connect_object (add, "clicked", G_CALLBACK (skin_menu_on_import_clicked), data, 0);
  g_signal_connect_object (open_skins, "clicked", G_CALLBACK (skin_menu_on_open_skins_clicked), data, 0);
  gtk_widget_set_visible (GTK_WIDGET (content->reset), data->service != NULL &&
                          data->account != NULL && data->account->type == NUVASHALAUNCHER_ACCOUNT_MICROSOFT &&
                          data->account->access_token != NULL);
  g_signal_connect_object (content->reset, "clicked", G_CALLBACK (on_reset_clicked), data, 0);
  g_signal_connect_object (remove, "clicked", G_CALLBACK (skin_menu_on_remove_clicked), data, 0);
  data->selection_handler =
    g_signal_connect_object (data->skin_selection, "notify::selected-item",
                             G_CALLBACK (skin_menu_on_selection_changed), data, 0);
  g_signal_connect_object (default_model, "toggled", G_CALLBACK (skin_menu_on_model_toggled), data, 0);
  g_signal_connect_object (slim_model, "toggled", G_CALLBACK (skin_menu_on_model_toggled), data, 0);
  g_signal_connect_object (dialog, "close-attempt",
                           G_CALLBACK (on_skin_dialog_close_attempt), data, 0);
  g_signal_connect_object (dialog, "closed",
                           G_CALLBACK (on_skin_dialog_closed), data, 0);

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
  nuvashalauncher_ui_prepare_icon_button (GTK_WIDGET (open_skins), _("Open Folder"));
  nuvashalauncher_ui_prepare_icon_button (GTK_WIDGET (remove), _("Delete"));
  gtk_widget_set_hexpand (GTK_WIDGET (import), FALSE);
  gtk_widget_set_hexpand (GTK_WIDGET (remove), FALSE);
  gtk_widget_set_hexpand (GTK_WIDGET (open_skins), FALSE);
  gtk_widget_set_halign (GTK_WIDGET (remove), GTK_ALIGN_END);
  adw_dialog_set_title (dialog, _("Skin"));
  adw_dialog_set_content_width (dialog, 860);
  adw_dialog_set_content_height (dialog, 520);
  adw_header_bar_set_show_title (header, FALSE);
  adw_header_bar_set_show_back_button (header, FALSE);
  adw_toolbar_view_add_top_bar (toolbar, GTK_WIDGET (header));
  adw_toolbar_view_set_content (toolbar, GTK_WIDGET (content));
  adw_dialog_set_child (dialog, GTK_WIDGET (toolbar));
  append_local_skins (data);
  skin_menu_select_saved_skin (data);
  g_signal_connect_object (capes, "notify::selected", G_CALLBACK (skin_menu_on_cape_selected), data, 0);
  skin_menu_load_profile_skins (data);
  return dialog;
}
