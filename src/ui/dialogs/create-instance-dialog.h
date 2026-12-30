/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* NuvashaLauncherCreateInstanceDialog: the single page dialog that creates a new
 * instance through NuvashaLauncherInstanceManager. */

#ifndef NUVASHALAUNCHER_CREATE_INSTANCE_DIALOG_H
#define NUVASHALAUNCHER_CREATE_INSTANCE_DIALOG_H

#include <adwaita.h>

#include "instance/instance-manager.h"
#include "util/settings.h"

G_BEGIN_DECLS

#define NUVASHALAUNCHER_TYPE_CREATE_INSTANCE_DIALOG (nuvashalauncher_create_instance_dialog_get_type ())

G_DECLARE_FINAL_TYPE (NuvashaLauncherCreateInstanceDialog, nuvashalauncher_create_instance_dialog,
                      NUVASHALAUNCHER, CREATE_INSTANCE_DIALOG, AdwDialog)

/* Returns a floating dialog, like every other GTK widget. Presenting it
 * takes ownership of that reference. The dialog keeps its own
 * references on @manager and @settings until it is destroyed. The
 * Minecraft versions are fetched when the dialog opens. */
NuvashaLauncherCreateInstanceDialog *nuvashalauncher_create_instance_dialog_new (NuvashaLauncherInstanceManager *manager,
                                                         NuvashaLauncherSettings        *settings);

/* Borrowed result, or NULL when the dialog was cancelled. */
NuvashaLauncherInstance *nuvashalauncher_create_instance_dialog_get_created (
  NuvashaLauncherCreateInstanceDialog *self);

G_END_DECLS

#endif /* NUVASHALAUNCHER_CREATE_INSTANCE_DIALOG_H */
