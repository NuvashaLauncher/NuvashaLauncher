/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Prism/MMC-style per-instance patches (patches/ JSON files) and
 * instance-local libraries (libraries/ JARs) for custom mod loaders
 * such as Cleanroom, Legacy Fabric, Ornithe, Babric, and LiteLoader. */

#ifndef NUVASHALAUNCHER_LOADER_PATCHES_H
#define NUVASHALAUNCHER_LOADER_PATCHES_H

#include <gio/gio.h>

#include "minecraft/minecraft-versions.h"

G_BEGIN_DECLS

#define NUVASHALAUNCHER_MMC_PACK_FILE "mmc-pack.json"
#define NUVASHALAUNCHER_PATCHES_SUBDIR "patches"
#define NUVASHALAUNCHER_LOCAL_LIBRARIES_SUBDIR "libraries"

typedef struct {
  char *path;
  char *uid;
  char *name;
  char *version;
} NuvashaLauncherPatchInfo;

void nuvashalauncher_patch_info_free (NuvashaLauncherPatchInfo *info);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (NuvashaLauncherPatchInfo, nuvashalauncher_patch_info_free)

/* Lists patch files in <instance_dir>/patches/ ordered by mmc-pack.json
 * (when present) and then alphabetically. Returns a GPtrArray of
 * NuvashaLauncherPatchInfo*. (transfer full) */
GPtrArray *nuvashalauncher_loader_patches_list (const char *instance_dir);

/* Parses a single Prism/MMC patch JSON (or Mojang version JSON) into a
 * NuvashaLauncherVersionDescription that can be merged onto a base version.
 * @instance_dir is used to resolve local libraries (MMC-hint: "local") under
 * <instance_dir>/libraries/. */
NuvashaLauncherVersionDescription *nuvashalauncher_loader_patch_parse_json (const char *json,
                                                                            gssize      length,
                                                                            const char *instance_dir,
                                                                            GError    **error);

/* Loads and merges all patches in <instance_dir>/patches/ onto @base in order.
 * If no patches exist, returns a new reference to @base. (transfer full) */
NuvashaLauncherVersionDescription *nuvashalauncher_loader_patches_apply (NuvashaLauncherVersionDescription *base,
                                                                         const char                        *instance_dir,
                                                                         GError                           **error);

G_END_DECLS

#endif /* NUVASHALAUNCHER_LOADER_PATCHES_H */
