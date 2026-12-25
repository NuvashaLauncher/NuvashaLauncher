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

typedef enum {
  NUVASHALAUNCHER_SHORTCUT_APP_MENU = 1 << 0,
  NUVASHALAUNCHER_SHORTCUT_DESKTOP  = 1 << 1
} NuvashaLauncherShortcutTarget;

/* Build the .desktop file contents for @instance. Caller frees. */
char *nuvashalauncher_desktop_shortcut_format (NuvashaLauncherInstance *instance,
                                               const char              *shortcut_name,
                                               const char              *target_world,
                                               const char              *target_server,
                                               const char              *offline_username);

/* Write one or more .desktop shortcut files for @instance according to @targets.
 * Returns TRUE on success; when @out_path is non-NULL it receives the last written path. */
gboolean nuvashalauncher_desktop_shortcut_create (NuvashaLauncherInstance      *instance,
                                                  const char                   *shortcut_name,
                                                  const char                   *target_world,
                                                  const char                   *target_server,
                                                  const char                   *offline_username,
                                                  NuvashaLauncherShortcutTarget targets,
                                                  char                        **out_path,
                                                  GError                      **error);

G_END_DECLS

#endif /* NUVASHALAUNCHER_DESKTOP_SHORTCUT_H */
