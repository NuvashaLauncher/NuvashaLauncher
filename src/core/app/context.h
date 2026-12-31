/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* NuvashaLauncherContext: owns core launcher services (settings, accounts,
 * instance manager, and downloads) for GUI and CLI. */

#ifndef NUVASHALAUNCHER_CONTEXT_H
#define NUVASHALAUNCHER_CONTEXT_H

#include "accounts/accounts.h"
#include "download/download.h"
#include "download/downloads.h"
#include "instance/instance-manager.h"
#include "util/settings.h"

#include <glib-object.h>

G_BEGIN_DECLS

#define NUVASHALAUNCHER_TYPE_CONTEXT (nuvashalauncher_context_get_type ())
G_DECLARE_FINAL_TYPE (NuvashaLauncherContext, nuvashalauncher_context,
                      NUVASHALAUNCHER, CONTEXT, GObject)

/* Creates a context wired to the standard user paths and default shared
 * download service. */
NuvashaLauncherContext *nuvashalauncher_context_new (void);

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

G_END_DECLS

#endif /* NUVASHALAUNCHER_CONTEXT_H */
