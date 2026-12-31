/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_DOWNLOAD_MODPACK_DIALOG_H
#define NUVASHALAUNCHER_DOWNLOAD_MODPACK_DIALOG_H

#include <adwaita.h>

#include "instance/instance-manager.h"

G_BEGIN_DECLS

#define NUVASHALAUNCHER_TYPE_DOWNLOAD_MODPACK_DIALOG \
  (nuvashalauncher_download_modpack_dialog_get_type ())

G_DECLARE_FINAL_TYPE (NuvashaLauncherDownloadModpackDialog,
                      nuvashalauncher_download_modpack_dialog, NUVASHALAUNCHER,
                      DOWNLOAD_MODPACK_DIALOG, AdwDialog)

/* The dialog is handed the manager; it keeps its own reference so that
 * an install that outlives the closing of the window is still talking
 * to a live manager. */
NuvashaLauncherDownloadModpackDialog *nuvashalauncher_download_modpack_dialog_new (
    NuvashaLauncherInstanceManager *manager);

void nuvashalauncher_download_modpack_dialog_import_file (
    NuvashaLauncherInstanceManager *manager, const char *path);

void nuvashalauncher_download_modpack_import_curseforge_zip (
    NuvashaLauncherInstanceManager *manager, const char *zip_path);

G_END_DECLS

#endif /* NUVASHALAUNCHER_DOWNLOAD_MODPACK_DIALOG_H */
