/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* NuvashaLauncherUsersPopover: account selector shown in the window header.
 * It follows NuvashaLauncherAccounts and rebuilds when the account list or active
 * account changes.
 *
 * An offline account is a name and nothing else, so it says "Offline"
 * wherever it is shown and has no avatar. A Microsoft account carries the
 * name and the UUID the services gave, and its skin is fetched and shown
 * as the avatar when there is one.
 *
 * Adding a Microsoft account opens the device-code sign-in dialog. Adding an
 * offline account opens a dialog that asks for a name and checks it is
 * one the game accepts. */

#ifndef NUVASHALAUNCHER_USERS_POPOVER_H
#define NUVASHALAUNCHER_USERS_POPOVER_H

#include <adwaita.h>

#include "accounts/accounts.h"

G_BEGIN_DECLS

#define NUVASHALAUNCHER_TYPE_USERS_POPOVER (nuvashalauncher_users_popover_get_type ())

G_DECLARE_FINAL_TYPE (NuvashaLauncherUsersPopover, nuvashalauncher_users_popover, NUVASHALAUNCHER, USERS_POPOVER,
                      GtkPopover)

/* The popover of @accounts, and it takes its own reference on them. */
NuvashaLauncherUsersPopover *nuvashalauncher_users_popover_new (NuvashaLauncherAccounts *accounts);

/* Return header-button content for the active account. The caller owns it. */
GtkWidget *nuvashalauncher_users_popover_get_button_content (NuvashaLauncherUsersPopover *self);

/* Associates the window toast overlay used for background skin/cape errors. */
void nuvashalauncher_users_popover_set_toast_overlay (NuvashaLauncherUsersPopover *self,
                                                      GtkWidget                   *overlay);

/* Hides the username text beside the header avatar on compact windows. */
void nuvashalauncher_users_popover_set_compact (NuvashaLauncherUsersPopover *self,
                                                gboolean                     compact);

/* Drops in-memory decoded avatar textures (leaving cached skins on disk). */
void nuvashalauncher_users_avatar_cache_clear (void);

G_END_DECLS

#endif /* NUVASHALAUNCHER_USERS_POPOVER_H */
