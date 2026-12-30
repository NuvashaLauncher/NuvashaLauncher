/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_USERS_POPOVER_PRIVATE_H
#define NUVASHALAUNCHER_USERS_POPOVER_PRIVATE_H

#include "users-popover.h"
#include "skin-view.h"
#include <libsoup/soup.h>

/* A skin is 64x64 and the face is 8x8 in the middle row, displayed at row height. */
#define AVATAR_SIZE 40

struct _NuvashaLauncherUsersPopover
{
  GtkPopover parent_instance;
  NuvashaLauncherAccounts *accounts;
  GtkListBox *list_box;
  GtkScrolledWindow *list_scroller;
  GtkButton *microsoft_button;
  GtkButton *offline_button;
  GtkLabel *error_label;
  GtkImage *avatar_image;
  GtkLabel *name_label;
  GtkBox *button_content;
  gboolean compact;
  GCancellable *avatars;
  GHashTable *avatar_cache;
  GHashTable *profile_cache; /* account UUID -> last fetched profile JSON */
  GWeakRef toast_overlay;    /* main window AdwToastOverlay */
  guint account_selection;
};

void nuvashalauncher_users_set_avatar (NuvashaLauncherUsersPopover *, GtkImage *, const char *);
GdkTexture *face_texture (GdkTexture *skin);
void nuvashalauncher_users_set_avatar_icon (GtkImage *);
gboolean nuvashalauncher_users_set_local_avatar (GtkImage *, const char *);
/* TRUE when NUVASHALAUNCHER_TEST_NO_NETWORK is set, so tests never reach
 * the network for avatars and skin previews. */
gboolean nuvashalauncher_users_network_disabled (void);
/* Shows the head of @account in @image: instantly from the skin on disk
 * when it is there, and fetched once (then kept on disk) when it is not.
 * The default icon stays only when the account has no skin at all. */
void nuvashalauncher_users_show_account_head (NuvashaLauncherUsersPopover *owner,
                                              GtkImage                    *image,
                                              const NuvashaLauncherAccount *account);
AdwDialog *nuvashalauncher_users_skin_menu_new (NuvashaLauncherUsersPopover *, GtkImage *, NuvashaLauncherAccount *);

void load_view_texture (NuvashaLauncherSkinView *, const char *, gboolean);

typedef void (*NuvashaLauncherSkinEntryCallback) (const char *title,
                                                  const char *url,
                                                  gpointer    user_data);

char *skin_directory_path (void);
char *skin_name_for_url (const char *);
char *skin_display_name (const char *);
char *unique_skin_filename (const char *, const char *);
char *cached_cape_path (const char *);
void cache_cape_bytes_async (const char *path, GBytes *bytes);
gboolean is_default_skin_alias (const char *);
void append_local_skins (GObject                         *owner,
                         GCancellable                    *cancellable,
                         GHashTable                      *skin_urls,
                         GHashTable                      *deleted_skin_ids,
                         NuvashaLauncherSkinEntryCallback on_entry,
                         gpointer                         user_data,
                         GDestroyNotify                   user_data_destroy);

#endif
