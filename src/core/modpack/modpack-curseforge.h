/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* CurseForge modpack (.zip containing manifest.json + overrides/) parser. */

#ifndef NUVASHALAUNCHER_MODPACK_CURSEFORGE_H
#define NUVASHALAUNCHER_MODPACK_CURSEFORGE_H

#include <gio/gio.h>

#include "content/content-index.h"
#include "curseforge/curseforge.h"
#include "instance/instance.h"
#include "modpack/modpack.h"
#include "util/task.h"

G_BEGIN_DECLS

/* Only missing download URLs count as blocked by the author. */
gboolean nuvashalauncher_cf_modpack_can_download (const NuvashaLauncherCurseforgeFile *file, guint *blocked_count);
const char *nuvashalauncher_cf_modpack_folder (GHashTable *classes, guint mod_id);
GPtrArray *nuvashalauncher_cf_modpack_paths (GPtrArray *files, GHashTable *classes, GPtrArray *overrides);
void nuvashalauncher_cf_modpack_sync_indexes (const char *directory, GPtrArray *files,
                                              GHashTable *classes, GPtrArray *removed);

/* Index only completed CLI downloads and append their relative paths to tracked. */
void nuvashalauncher_cf_modpack_index_downloads (const char *directory, GPtrArray *files,
                                                 GHashTable *classes, GPtrArray *tracked);

typedef struct {
  guint project_id;
  guint file_id;
  gboolean required;
} NuvashaLauncherCfModpackFile;

typedef struct {
  char *name;
  char *version;
  char *author;
  char *minecraft_version;
  NuvashaLauncherLoader loader;
  char *loader_version;
  guint recommended_ram;
  char *overrides_dir; /* usually "overrides" */
  GPtrArray *files;    /* NuvashaLauncherCfModpackFile* */
} NuvashaLauncherCfModpack;

void nuvashalauncher_cf_modpack_free (NuvashaLauncherCfModpack *pack);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (NuvashaLauncherCfModpack, nuvashalauncher_cf_modpack_free)

gboolean nuvashalauncher_modpack_is_curseforge_zip (const char *zip_path);

NuvashaLauncherCfModpack *nuvashalauncher_cf_modpack_parse_manifest (const char *json,
                                                                     gssize      length,
                                                                     GError    **error);

NuvashaLauncherCfModpack *nuvashalauncher_cf_modpack_read_zip (const char *zip_path,
                                                               GError    **error);

gboolean nuvashalauncher_cf_modpack_extract_overrides (const char *zip_path,
                                                       const char *overrides_dir,
                                                       const char *dest_dir,
                                                       GError    **error);

gboolean nuvashalauncher_cf_modpack_extract_overrides_collect (const char  *zip_path,
                                                               const char  *overrides_dir,
                                                               const char  *dest_dir,
                                                               GPtrArray  **out_files,
                                                               GError     **error);

/* Exports an instance as a CurseForge-compatible .zip (manifest.json +
 * overrides/), referencing CurseForge-indexed mods by projectID/fileID
 * and bundling all other files under overrides/. */
typedef struct {
  const char *name;
  const char *directory;
  const char *mc_version;
  NuvashaLauncherLoader loader;
  const char *loader_version;
  guint memory_mib;
  const char *pack_version;
  const char *author;
  NuvashaLauncherModpackExportProgressFunc progress;
  gpointer progress_data;
} NuvashaLauncherCfExportParams;

gboolean nuvashalauncher_cf_modpack_export_zip_params (const NuvashaLauncherCfExportParams *params,
                                                       const char                          *dest_zip_path,
                                                       GCancellable                        *cancellable,
                                                       GError                             **error);

NuvashaLauncherTaskScope *nuvashalauncher_cf_modpack_export_async (
  NuvashaLauncherInstance                  *instance,
  const char                               *dest_zip_path,
  const char                               *pack_name,
  const char                               *pack_version,
  const char                               *author,
  NuvashaLauncherModpackExportProgressFunc  progress,
  gpointer                                  progress_data,
  GAsyncReadyCallback                       callback,
  gpointer                                  user_data);

gboolean nuvashalauncher_cf_modpack_export_finish (GAsyncResult *result, GError **error);

G_END_DECLS

#endif /* NUVASHALAUNCHER_MODPACK_CURSEFORGE_H */
