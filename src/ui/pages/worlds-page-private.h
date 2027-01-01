/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_WORLDS_PAGE_PRIVATE_H
#define NUVASHALAUNCHER_WORLDS_PAGE_PRIVATE_H

#include "worlds-page.h"
#include "pages/content/content-page.h"

#include "minecraft/saved-games.h"

typedef NuvashaLauncherWorldEntry WorldEntry;

struct _NuvashaLauncherWorldsPage {
  GtkBox parent_instance;

  NuvashaLauncherInstance *instance;
  NuvashaLauncher *launcher;
  char *saves_dir;

  AdwToastOverlay *toasts;
  AdwNavigationView *nav_view;
  NuvashaLauncherContentPage *datapacks_page;
  GtkWidget *back_button;
  GtkBox *bar;
  GtkWidget *add_button;
  GtkWidget *empty_add_button;
  GtkScrolledWindow *scroller;
  AdwViewStack *stack;
  GtkListView *list_view;
  GListStore *store;
  GtkCustomFilter *filter;
  GtkFilterListModel *filter_model;
  char *search_needle;
  GtkSearchEntry *search_bar;
  AdwHeaderBar *header_bar;
  AdwClamp *header_search_clamp;
  GPtrArray *worlds;
  GCancellable *reload_cancellable;
  gboolean first_map_done;
  gboolean reorder_in_flight;
  GStrv pending_reorder_updates;
};

/* worlds-page.c */
void worlds_page_show_toast (NuvashaLauncherWorldsPage *self, const char *msg);
void worlds_page_on_change_done (GObject *source, GAsyncResult *result, gpointer user_data);
gboolean worlds_page_can_modify (NuvashaLauncherWorldsPage *self);
void worlds_page_open_datapacks (NuvashaLauncherWorldsPage *self, WorldEntry *w);

/* worlds-page-import.c */
const char *worlds_page_game_type_label (gint32 game_type);
gint worlds_page_compare_worlds (gconstpointer a, gconstpointer b);
void worlds_page_on_add_world_clicked (GtkButton *button, gpointer user_data);

/* worlds-page-actions.c */
void worlds_page_join_world (NuvashaLauncherWorldsPage *self, WorldEntry *w);
void worlds_page_rename_world (NuvashaLauncherWorldsPage *self, WorldEntry *w);
void worlds_page_duplicate_world (NuvashaLauncherWorldsPage *self, WorldEntry *w);
void worlds_page_copy_seed (NuvashaLauncherWorldsPage *self, WorldEntry *w);
void worlds_page_delete_world (NuvashaLauncherWorldsPage *self, WorldEntry *w);

char *worlds_page_order_path (NuvashaLauncherWorldsPage *self);

/* worlds-page-rows.c */
GtkListView *worlds_page_create_list_view (NuvashaLauncherWorldsPage *self);
void worlds_page_clear_items (NuvashaLauncherWorldsPage *self);
void worlds_page_filter_rows (NuvashaLauncherWorldsPage *self);
void worlds_page_rebuild_rows (NuvashaLauncherWorldsPage *self);

#endif /* NUVASHALAUNCHER_WORLDS_PAGE_PRIVATE_H */
