/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_SERVERS_PAGE_PRIVATE_H
#define NUVASHALAUNCHER_SERVERS_PAGE_PRIVATE_H

#include "servers-page.h"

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
  AdwViewStack *stack;
  AdwPreferencesGroup *group;
  GtkFixed *drag_layer;
  GtkSearchEntry *search_bar;
  AdwHeaderBar *header_bar;
  AdwClamp *header_search_clamp;
  GPtrArray *rows;
  GPtrArray *servers;
  GHashTable *icon_cache;
  GCancellable *ping_cancellable;
};

/* servers-page.c */
void servers_page_entry_refresh_search_key (ServerEntry *s);
void servers_page_entry_free (ServerEntry *s);
gboolean servers_page_save_dat (NuvashaLauncherServersPage *self, GError **error);
void servers_page_persist_and_reload (NuvashaLauncherServersPage *self);

/* servers-page-dialogs.c */
void servers_page_on_join_clicked (GtkButton *button, gpointer user_data);
void servers_page_present_dialog (NuvashaLauncherServersPage *self,
                                  gboolean is_edit, guint edit_index);
void servers_page_on_edit_clicked (GtkButton *button, gpointer user_data);
void servers_page_on_delete_clicked (GtkButton *button, gpointer user_data);

/* servers-page-rows.c */
void servers_page_apply_icon (NuvashaLauncherServersPage *self,
                              GtkWidget *icon,
                              const char *icon_b64);
void servers_page_update_row_status (GtkWidget *row, const ServerEntry *s);
void servers_page_filter_rows (NuvashaLauncherServersPage *self);
void servers_page_rebuild_rows (NuvashaLauncherServersPage *self);

G_END_DECLS

#endif /* NUVASHALAUNCHER_SERVERS_PAGE_PRIVATE_H */
