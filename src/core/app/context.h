/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* NuvashaLauncherContext: unified dependency-injection container that owns
 * core launcher services (settings, accounts, instance manager, downloads,
 * Java probe cache, and skin activity tracker) for GUI, CLI, and tests. */

#ifndef NUVASHALAUNCHER_CONTEXT_H
#define NUVASHALAUNCHER_CONTEXT_H

#include "accounts/accounts.h"
#include "accounts/skin-service.h"
#include "curseforge/curseforge.h"
#include "download/download.h"
#include "download/downloads.h"
#include "instance/instance-manager.h"
#include "modrinth/modrinth.h"
#include "util/settings.h"

#include <glib-object.h>

G_BEGIN_DECLS

typedef struct _NuvashaLauncherJavaProbeCache NuvashaLauncherJavaProbeCache;

#define NUVASHALAUNCHER_TYPE_CONTEXT (nuvashalauncher_context_get_type ())
G_DECLARE_FINAL_TYPE (NuvashaLauncherContext, nuvashalauncher_context,
                      NUVASHALAUNCHER, CONTEXT, GObject)

/* Creates a context wired to the standard user paths and default shared
 * download/cache/skin services. */
NuvashaLauncherContext *nuvashalauncher_context_new (void);

/* Creates an isolated context backed by @instances_dir with dedicated Java
 * probe cache and skin activity tracker instances. Intended for tests and
 * isolated CLI workflows. */
NuvashaLauncherContext *nuvashalauncher_context_new_with_paths (
  const char *instances_dir);

/* Replaces the instance manager owned by @self (e.g. when the application
 * pre-creates an instance manager before constructing the main window). */
void nuvashalauncher_context_set_instances (
  NuvashaLauncherContext         *self,
  NuvashaLauncherInstanceManager *instances);

NuvashaLauncherSettings *nuvashalauncher_context_get_settings (
  NuvashaLauncherContext *self);
NuvashaLauncherAccounts *nuvashalauncher_context_get_accounts (
  NuvashaLauncherContext *self);
NuvashaLauncherInstanceManager *nuvashalauncher_context_get_instances (
  NuvashaLauncherContext *self);
NuvashaLauncherDownloads *nuvashalauncher_context_get_downloads (
  NuvashaLauncherContext *self);
NuvashaLauncherDownloadService *nuvashalauncher_context_get_download_service (
  NuvashaLauncherContext *self);
NuvashaLauncherJavaProbeCache *nuvashalauncher_context_get_java_cache (
  NuvashaLauncherContext *self);
NuvashaLauncherSkinActivityTracker *nuvashalauncher_context_get_skin_tracker (
  NuvashaLauncherContext *self);
NuvashaLauncherCurseforgeClient *nuvashalauncher_context_get_curseforge_client (
  NuvashaLauncherContext *self);
NuvashaLauncherModrinthClient *nuvashalauncher_context_get_modrinth_client (
  NuvashaLauncherContext *self);

G_END_DECLS

#endif /* NUVASHALAUNCHER_CONTEXT_H */
