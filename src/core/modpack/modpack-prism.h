/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Import PrismLauncher / MultiMC instance archives (.zip containing
 * mmc-pack.json, optional instance.cfg, patches/, libraries/, and
 * minecraft/ or .minecraft/ game files). */

#ifndef NUVASHALAUNCHER_MODPACK_PRISM_H
#define NUVASHALAUNCHER_MODPACK_PRISM_H

#include <gio/gio.h>

#include "instance/instance-manager.h"

G_BEGIN_DECLS

/* TRUE when @zip_path is a ZIP archive containing a Prism/MultiMC
 * mmc-pack.json manifest (at root or inside a single top-level folder). */
gboolean nuvashalauncher_modpack_is_prism_zip (const char *zip_path);

/* Imports a Prism/MultiMC instance archive into @manager under
 * @instances_root. Returns the newly created instance or NULL on error.
 * (transfer full) */
NuvashaLauncherInstance *nuvashalauncher_modpack_import_prism_zip (NuvashaLauncherInstanceManager *manager,
                                                                   const char                     *zip_path,
                                                                   const char                     *instances_root,
                                                                   GError                        **error);

G_END_DECLS

#endif /* NUVASHALAUNCHER_MODPACK_PRISM_H */
