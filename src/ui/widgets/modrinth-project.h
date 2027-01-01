/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_MODRINTH_PROJECT_H
#define NUVASHALAUNCHER_MODRINTH_PROJECT_H

#include <adwaita.h>
#include "modrinth/modrinth.h"

G_BEGIN_DECLS

void nuvashalauncher_modrinth_project_present (GtkWidget *parent,
                                             const NuvashaLauncherCatalogProject *project);

void nuvashalauncher_render_release_notes (GtkBox *box, const char *body, gboolean markdown);

G_END_DECLS

#endif /* NUVASHALAUNCHER_MODRINTH_PROJECT_H */
