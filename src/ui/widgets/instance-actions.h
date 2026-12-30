/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#pragma once

#include <adwaita.h>
#include "instance/instance-manager.h"
#include "launcher/launcher.h"

G_BEGIN_DECLS

void nuvashalauncher_ui_open_instance_folder (AdwToastOverlay *overlay,
                                             NuvashaLauncherInstance *instance);
void nuvashalauncher_ui_duplicate_instance (AdwToastOverlay *overlay,
                                           NuvashaLauncherInstanceManager *manager,
                                           NuvashaLauncherInstance *instance);
void nuvashalauncher_ui_delete_instance (AdwToastOverlay *overlay,
                                        NuvashaLauncherInstanceManager *manager,
                                        NuvashaLauncher *launcher);

G_END_DECLS
