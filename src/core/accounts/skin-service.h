/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_SKIN_SERVICE_H
#define NUVASHALAUNCHER_SKIN_SERVICE_H

#include "accounts.h"
#include <gio/gio.h>

G_BEGIN_DECLS

#define NUVASHALAUNCHER_TYPE_SKIN_SERVICE (nuvashalauncher_skin_service_get_type ())
G_DECLARE_FINAL_TYPE (NuvashaLauncherSkinService, nuvashalauncher_skin_service,
                      NUVASHALAUNCHER, SKIN_SERVICE, GObject)

typedef GBytes *(*NuvashaLauncherSkinClassicPreparer) (GBytes *skin);

NuvashaLauncherSkinService *nuvashalauncher_skin_service_new (
  const NuvashaLauncherAccount *account);

gboolean nuvashalauncher_skin_service_get_busy (NuvashaLauncherSkinService *self);

void nuvashalauncher_skin_service_set_classic_preparer (
  NuvashaLauncherSkinService         *self,
  NuvashaLauncherSkinClassicPreparer  preparer);

void nuvashalauncher_skin_service_upload_skin (NuvashaLauncherSkinService *self,
                                               const char                 *url,
                                               const char                 *variant);

void nuvashalauncher_skin_service_set_cape (NuvashaLauncherSkinService *self,
                                            const char                 *cape_id);

void nuvashalauncher_skin_service_delete_active_skin (NuvashaLauncherSkinService *self,
                                                      GCancellable               *cancellable);

gboolean nuvashalauncher_skin_service_background_work_active (void);

typedef void (*NuvashaLauncherSkinIdleWatch) (gpointer user_data);
void nuvashalauncher_skin_service_add_idle_watch    (NuvashaLauncherSkinIdleWatch func,
                                                     gpointer                     user_data);
void nuvashalauncher_skin_service_remove_idle_watch (NuvashaLauncherSkinIdleWatch func,
                                                     gpointer                     user_data);

G_END_DECLS

#endif /* NUVASHALAUNCHER_SKIN_SERVICE_H */
