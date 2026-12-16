/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_WORLDS_PAGE_PRIVATE_H
#define NUVASHALAUNCHER_WORLDS_PAGE_PRIVATE_H

#include "worlds-page.h"
#include "pages/content/content-page.h"

G_BEGIN_DECLS

typedef struct {
  char *folder_name;
  char *path;
  char *level_dat_path;
  char *icon_path;
  char *name;
  char *search_key;
  gint32 game_type;
  gint64 last_played;
  gint64 seed;
  gboolean has_seed;
} WorldEntry;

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
  GtkWidget *right_actions;
  GtkWidget *folder_button;
  GtkWidget *refresh_button;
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
  GPtrArray *pending_reorder_updates;
};

/* worlds-page.c */
void worlds_page_world_entry_free (WorldEntry *w);
void worlds_page_show_toast (NuvashaLauncherWorldsPage *self, const char *msg);
gboolean worlds_page_can_modify (NuvashaLauncherWorldsPage *self);
void worlds_page_open_datapacks (NuvashaLauncherWorldsPage *self, WorldEntry *w);

/* worlds-page-import.c */
const char *worlds_page_game_type_label (gint32 game_type);
gint worlds_page_compare_worlds (gconstpointer a, gconstpointer b);
WorldEntry *worlds_page_read_world_entry (const char *saves_dir, const char *folder_name);
void worlds_page_on_add_world_clicked (GtkButton *button, gpointer user_data);

/* worlds-page-actions.c */
char *worlds_page_unique_folder_in (const char *parent, const char *base_name);
void worlds_page_join_world (NuvashaLauncherWorldsPage *self, WorldEntry *w);
void worlds_page_rename_world (NuvashaLauncherWorldsPage *self, WorldEntry *w);
void worlds_page_duplicate_world (NuvashaLauncherWorldsPage *self, WorldEntry *w);
void worlds_page_copy_seed (NuvashaLauncherWorldsPage *self, WorldEntry *w);
void worlds_page_delete_world (NuvashaLauncherWorldsPage *self, WorldEntry *w);
void worlds_page_on_open_folder_clicked (GtkButton *button, gpointer user_data);

/* worlds-page-rows.c */
GtkListView *worlds_page_create_list_view (NuvashaLauncherWorldsPage *self);
void worlds_page_clear_items (NuvashaLauncherWorldsPage *self);
void worlds_page_filter_rows (NuvashaLauncherWorldsPage *self);
void worlds_page_rebuild_rows (NuvashaLauncherWorldsPage *self);

G_END_DECLS

#endif /* NUVASHALAUNCHER_WORLDS_PAGE_PRIVATE_H */
