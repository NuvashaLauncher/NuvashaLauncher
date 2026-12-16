/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_SERVERS_PAGE_PRIVATE_H
#define NUVASHALAUNCHER_SERVERS_PAGE_PRIVATE_H

#include "servers-page.h"
#include "widgets/texture-lru.h"
#include "minecraft/nbt.h"

G_BEGIN_DECLS

typedef struct {
  char *name;
  char *ip;
  char *icon_b64;
  char *search_key;
  gint8 accept_textures; /* 0=ask, 1=always, 2=never */
  gboolean has_accept_textures;
  gint8 hidden;
  gboolean has_hidden;
  gboolean ping_done;
  gboolean ping_in_flight;
  gboolean online;
  gint64 players_online;
  gint64 players_max;
  gint64 ping_ms;
} ServerEntry;

struct _NuvashaLauncherServersPage {
  GtkBox parent_instance;

  NuvashaLauncherInstance *instance;
  NuvashaLauncher *launcher;
  char *servers_dat_path;

  AdwToastOverlay *toasts;
  GtkBox *bar;
  GtkWidget *add_button;
  GtkWidget *refresh_button;
  GtkWidget *empty_add_button;
  GtkScrolledWindow *scroller;
  AdwViewStack *stack;
  GtkListView *list_view;
  GListStore *store;
  GtkCustomFilter *filter;
  GtkFilterListModel *filter_model;
  char *search_needle;
  GdkTexture *fallback_texture;
  GtkSearchEntry *search_bar;
  AdwHeaderBar *header_bar;
  AdwClamp *header_search_clamp;
  GPtrArray *servers;
  NuvashaLauncherAppTextureCache icon_cache;
  GCancellable *load_cancellable;
  GCancellable *ping_cancellable;
  guint pings_in_flight;
  guint save_timer;
  gboolean save_in_flight;
  gboolean save_pending;
  gboolean first_map_done;
  NuvashaLauncherNbtTag *dispose_save_root;
};

/* servers-page.c */
void servers_page_entry_refresh_search_key (ServerEntry *s);
void servers_page_entry_free (ServerEntry *s);
void servers_page_save_dat_async (NuvashaLauncherServersPage *self);
void servers_page_schedule_save (NuvashaLauncherServersPage *self);
void servers_page_persist_and_reload (NuvashaLauncherServersPage *self);

/* servers-page-dialogs.c */
void servers_page_join_server (NuvashaLauncherServersPage *self, guint index);
void servers_page_present_dialog (NuvashaLauncherServersPage *self,
                                  gboolean is_edit, guint edit_index);
void servers_page_delete_server (NuvashaLauncherServersPage *self, guint index);

/* servers-page-rows.c */
GtkListView *servers_page_create_list_view (NuvashaLauncherServersPage *self);
void servers_page_clear_items (NuvashaLauncherServersPage *self);
void servers_page_notify_item_changed (NuvashaLauncherServersPage *self,
                                     guint index);
void servers_page_filter_rows (NuvashaLauncherServersPage *self);
void servers_page_rebuild_rows (NuvashaLauncherServersPage *self);

G_END_DECLS

#endif /* NUVASHALAUNCHER_SERVERS_PAGE_PRIVATE_H */
