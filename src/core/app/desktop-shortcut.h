/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Creates Freedesktop .desktop shortcuts for launching an instance,
 * optionally directly into a specific world or server, or offline. */

#ifndef NUVASHALAUNCHER_DESKTOP_SHORTCUT_H
#define NUVASHALAUNCHER_DESKTOP_SHORTCUT_H

#include "instance/instance.h"
#include <gio/gio.h>

G_BEGIN_DECLS

#define NUVASHALAUNCHER_PORTAL_BUS_NAME "org.freedesktop.portal.Desktop"
#define NUVASHALAUNCHER_PORTAL_OBJECT_PATH "/org/freedesktop/portal/desktop"

/* Build the .desktop file contents for @instance. Caller frees. */
char *nuvashalauncher_desktop_shortcut_format (NuvashaLauncherInstance *instance,
                                               const char              *shortcut_name,
                                               const char              *target_world,
                                               const char              *target_server,
                                               const char              *offline_username);

/* Build the .desktop entry payload for the XDG DynamicLauncher portal (Flatpak). */
char *nuvashalauncher_desktop_shortcut_format_for_portal (NuvashaLauncherInstance *instance,
                                                          const char              *shortcut_name,
                                                          const char              *target_world,
                                                          const char              *target_server,
                                                          const char              *offline_username);

/* Write a .desktop shortcut file for @instance in the user's application menu.
 * Returns TRUE on success; when @out_path is non-NULL it receives the written path. */
gboolean nuvashalauncher_desktop_shortcut_create (NuvashaLauncherInstance *instance,
                                                  const char              *shortcut_name,
                                                  const char              *target_world,
                                                  const char              *target_server,
                                                  const char              *offline_username,
                                                  char                   **out_path,
                                                  GError                 **error);

/* Asynchronous shortcut creation. Uses the XDG DynamicLauncher portal inside
 * Flatpak and offloads native .desktop writes to a worker thread. */
void     nuvashalauncher_desktop_shortcut_create_async (NuvashaLauncherInstance *instance,
                                                        const char              *shortcut_name,
                                                        const char              *target_world,
                                                        const char              *target_server,
                                                        const char              *offline_username,
                                                        GCancellable            *cancellable,
                                                        GAsyncReadyCallback      callback,
                                                        gpointer                 user_data);

gboolean nuvashalauncher_desktop_shortcut_create_finish (GAsyncResult  *result,
                                                         char         **out_path,
                                                         GError       **error);

/* Remove all Nuvasha .desktop shortcuts in the user's application menu that
 * target @instance_id. Returns the number of shortcuts removed. */
guint nuvashalauncher_desktop_shortcut_remove_for_instance (const char *instance_id);

G_END_DECLS

#endif /* NUVASHALAUNCHER_DESKTOP_SHORTCUT_H */
