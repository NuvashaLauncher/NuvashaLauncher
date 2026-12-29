/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_APPLICATION_H
#define NUVASHALAUNCHER_APPLICATION_H

#include <adwaita.h>

G_BEGIN_DECLS

#define NUVASHALAUNCHER_TYPE_APPLICATION (nuvashalauncher_application_get_type ())

G_DECLARE_FINAL_TYPE (NuvashaLauncherApplication,
                      nuvashalauncher_application,
                      NUVASHALAUNCHER, APPLICATION,
                      AdwApplication)

NuvashaLauncherApplication *nuvashalauncher_application_new (void);
gboolean nuvashalauncher_application_notify_if_inactive (GApplication *app,
                                                         const char   *id,
                                                         const char   *title,
                                                         const char   *body);

G_END_DECLS

#endif /* NUVASHALAUNCHER_APPLICATION_H */
