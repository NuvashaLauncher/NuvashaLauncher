/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_USERS_POPOVER_SKIN_PRIVATE_H
#define NUVASHALAUNCHER_USERS_POPOVER_SKIN_PRIVATE_H

#include "users-popover-private.h"
#include "skin-service.h"

G_BEGIN_DECLS

typedef struct _SkinMenu
{
  grefcount refs;
  NuvashaLauncherUsersPopover *owner;
  NuvashaLauncherSkinService *service;
  GtkImage *image;
  NuvashaLauncherSkinView *view;
  AdwDialog *dialog;
  GtkListBox *skins;
  GtkDropDown *capes;
  GtkStringList *cape_list;
  GPtrArray *cape_ids;
  GPtrArray *cape_urls;
  GHashTable *skin_urls;
  AdwActionRow *current_skin_row;
  GtkButton *remove_button;
  GtkLabel *operation_status;
  GtkCheckButton *default_model;
  GtkCheckButton *slim_model;
  gboolean applying_profile;
  gboolean closed;
  GCancellable *cancellable;
  GHashTable *deleted_skin_ids;
  NuvashaLauncherAccount *account;
} SkinMenu;

/* users-popover-skin.c */
SkinMenu *skin_menu_ref (SkinMenu *menu);
void skin_menu_unref (SkinMenu *menu);
void skin_menu_show_error (SkinMenu *menu, const GError *error);
AdwActionRow *skin_menu_row_new (SkinMenu *menu, const char *name, const char *url);

/* users-popover-skin-actions.c */
void skin_menu_on_import_clicked (GtkButton *button, gpointer user_data);
void skin_menu_on_remove_clicked (GtkButton *button, gpointer user_data);
void skin_menu_on_open_skins_clicked (GtkButton *button, gpointer user_data);
void skin_menu_on_export_clicked (GtkButton *button, gpointer user_data);
void skin_menu_on_skin_selected (GtkListBox *list, GtkListBoxRow *row, gpointer user_data);

G_END_DECLS

#endif /* NUVASHALAUNCHER_USERS_POPOVER_SKIN_PRIVATE_H */
