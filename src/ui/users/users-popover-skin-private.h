/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_USERS_POPOVER_SKIN_PRIVATE_H
#define NUVASHALAUNCHER_USERS_POPOVER_SKIN_PRIVATE_H

#include "users-popover-private.h"
#include "accounts/skin-service.h"

G_BEGIN_DECLS

#define NUVASHALAUNCHER_TYPE_SKIN_ITEM (nuvashalauncher_skin_item_get_type ())
G_DECLARE_FINAL_TYPE (NuvashaLauncherSkinItem, nuvashalauncher_skin_item,
                      NUVASHALAUNCHER, SKIN_ITEM, GObject)

NuvashaLauncherSkinItem *nuvashalauncher_skin_item_new (const char *title,
                                                        const char *url);
const char *nuvashalauncher_skin_item_get_title (NuvashaLauncherSkinItem *self);
void nuvashalauncher_skin_item_set_title (NuvashaLauncherSkinItem *self,
                                          const char              *title);
const char *nuvashalauncher_skin_item_get_url (NuvashaLauncherSkinItem *self);
void nuvashalauncher_skin_item_set_url (NuvashaLauncherSkinItem *self,
                                        const char              *url);

#define NUVASHALAUNCHER_TYPE_SKIN_MENU (nuvashalauncher_skin_menu_get_type ())
G_DECLARE_FINAL_TYPE (NuvashaLauncherSkinMenu, nuvashalauncher_skin_menu,
                      NUVASHALAUNCHER, SKIN_MENU, GObject)

struct _NuvashaLauncherSkinMenu
{
  GObject parent_instance;
  NuvashaLauncherUsersPopover *owner;
  NuvashaLauncherSkinService *service;
  GtkImage *image;
  NuvashaLauncherSkinView *view;
  AdwDialog *dialog;
  GtkListView *skins;
  GListStore *skin_store;
  GtkSingleSelection *skin_selection;
  gulong selection_handler;
  GtkDropDown *capes;
  GtkStringList *cape_list;
  GPtrArray *cape_ids;
  GPtrArray *cape_urls;
  GHashTable *skin_urls;
  GtkButton *remove_button;
  GtkLabel *operation_status;
  GtkCheckButton *default_model;
  GtkCheckButton *slim_model;
  gboolean applying_profile;
  gboolean closed;
  GCancellable *cancellable;
  GHashTable *deleted_skin_ids;
  NuvashaLauncherAccount *account;
  gpointer callback_ctx; /* borrowed SkinCallbackCtx*, owned by service */
  char *initial_skin_url;
  char *initial_skin_model;
  char *initial_cape_id;
  gboolean cape_dirty;
  gboolean skin_dirty;
};

/* users-popover-skin.c */
void skin_menu_show_error (NuvashaLauncherSkinMenu *menu, const GError *error);

/* users-popover-skin-profile.c */
void skin_menu_load_avatar (NuvashaLauncherSkinMenu *menu,
                            GtkImage                *image,
                            const char              *url);
void skin_menu_row_factory_setup    (GtkSignalListItemFactory *factory,
                                     GtkListItem              *list_item,
                                     gpointer                  user_data);
void skin_menu_row_factory_bind     (GtkSignalListItemFactory *factory,
                                     GtkListItem              *list_item,
                                     gpointer                  user_data);
void skin_menu_row_factory_unbind   (GtkSignalListItemFactory *factory,
                                     GtkListItem              *list_item,
                                     gpointer                  user_data);
void skin_menu_row_factory_teardown (GtkSignalListItemFactory *factory,
                                     GtkListItem              *list_item,
                                     gpointer                  user_data);
NuvashaLauncherSkinItem *skin_menu_add_item (NuvashaLauncherSkinMenu *menu,
                                             const char              *name,
                                             const char              *url,
                                             gint                     insert_index);
NuvashaLauncherSkinItem *skin_menu_get_selected_item (NuvashaLauncherSkinMenu *menu);
void skin_menu_on_local_skin_found (const char *title,
                                    const char *url,
                                    gpointer    user_data);
void skin_menu_select_saved_skin   (NuvashaLauncherSkinMenu *menu);
void skin_menu_load_profile_skins  (NuvashaLauncherSkinMenu *menu);
void skin_menu_on_cape_selected    (GObject                 *object,
                                    GParamSpec              *pspec,
                                    gpointer                 user_data);
void skin_menu_on_model_toggled    (GtkCheckButton          *button,
                                    gpointer                 user_data);

/* users-popover-skin-actions.c */
void skin_menu_on_import_clicked     (GtkButton  *button, gpointer user_data);
void skin_menu_on_remove_clicked     (GtkButton  *button, gpointer user_data);
void skin_menu_on_open_skins_clicked (GtkButton  *button, gpointer user_data);
void skin_menu_on_selection_changed  (GObject    *selection,
                                      GParamSpec *pspec,
                                      gpointer    user_data);

G_END_DECLS

#endif /* NUVASHALAUNCHER_USERS_POPOVER_SKIN_PRIVATE_H */
