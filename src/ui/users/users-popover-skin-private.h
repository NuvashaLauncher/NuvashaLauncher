/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_USERS_POPOVER_SKIN_PRIVATE_H
#define NUVASHALAUNCHER_USERS_POPOVER_SKIN_PRIVATE_H

#include "users-popover-private.h"
#include "skin-service.h"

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

typedef struct _SkinMenu
{
  grefcount refs;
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
  NuvashaLauncherSkinItem *current_skin_item;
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
} SkinMenu;

/* users-popover-skin.c */
SkinMenu *skin_menu_ref (SkinMenu *menu);
void skin_menu_unref (SkinMenu *menu);
void skin_menu_show_error (SkinMenu *menu, const GError *error);
void skin_menu_load_avatar (SkinMenu   *menu,
                            GtkImage   *image,
                            const char *url);
NuvashaLauncherSkinItem *skin_menu_add_item (SkinMenu   *menu,
                                              const char *name,
                                              const char *url,
                                              gint        insert_index);
NuvashaLauncherSkinItem *skin_menu_get_selected_item (SkinMenu *menu);

/* users-popover-skin-actions.c */
void skin_menu_on_import_clicked (GtkButton *button, gpointer user_data);
void skin_menu_on_remove_clicked (GtkButton *button, gpointer user_data);
void skin_menu_on_open_skins_clicked (GtkButton *button, gpointer user_data);
void skin_menu_on_selection_changed (GObject    *selection,
                                     GParamSpec *pspec,
                                     gpointer    user_data);

G_END_DECLS

#endif /* NUVASHALAUNCHER_USERS_POPOVER_SKIN_PRIVATE_H */
