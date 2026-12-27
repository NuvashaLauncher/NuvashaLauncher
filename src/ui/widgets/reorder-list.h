/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_REORDER_LIST_H
#define NUVASHALAUNCHER_REORDER_LIST_H

#include <adwaita.h>

G_BEGIN_DECLS

GtkListView *nuvashalauncher_reorder_list_new (GtkFilterListModel *model,
                                               GtkWidget *page,
                                               GCallback setup,
                                               GCallback bind,
                                               GCallback unbind);
GtkBox *nuvashalauncher_reorder_row_new (GtkListItem *item,
                                         GCallback prepare,
                                         GCallback drop,
                                         gpointer row);
GtkBox *nuvashalauncher_reorder_row_append_menu (GtkBox *card, GtkWidget **popover);
char *nuvashalauncher_reorder_list_search_key (const char *name, const char *location);
GtkSearchEntry *nuvashalauncher_reorder_list_search_new (GtkWidget *page,
                                                         GCallback changed,
                                                         GCallback key_pressed);
gboolean nuvashalauncher_reorder_list_handle_key (GtkWidget *page,
                                                  GtkSearchEntry *entry,
                                                  AdwClamp *clamp,
                                                  guint keyval,
                                                  GdkModifierType state);

G_END_DECLS

#endif
