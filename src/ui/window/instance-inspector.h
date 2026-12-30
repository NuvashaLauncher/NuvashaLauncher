/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_INSTANCE_INSPECTOR_H
#define NUVASHALAUNCHER_INSTANCE_INSPECTOR_H

#include <adwaita.h>

#include "instance/instance.h"

G_BEGIN_DECLS

#define NUVASHALAUNCHER_TYPE_INSTANCE_INSPECTOR (nuvashalauncher_instance_inspector_get_type ())

G_DECLARE_FINAL_TYPE (NuvashaLauncherInstanceInspector,
                      nuvashalauncher_instance_inspector,
                      NUVASHALAUNCHER, INSTANCE_INSPECTOR,
                      GtkBox)

NuvashaLauncherInstanceInspector *nuvashalauncher_instance_inspector_new (void);

void nuvashalauncher_instance_inspector_set_instance (NuvashaLauncherInstanceInspector *self,
                                                      NuvashaLauncherInstance          *instance);

void nuvashalauncher_instance_inspector_refresh (NuvashaLauncherInstanceInspector *self,
                                            NuvashaLauncherInstance          *instance);

NuvashaLauncherInstance *nuvashalauncher_instance_inspector_get_instance (
  NuvashaLauncherInstanceInspector *self);

G_END_DECLS

#endif /* NUVASHALAUNCHER_INSTANCE_INSPECTOR_H */
