/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "context.h"

#include "curseforge/curseforge.h"
#include "java/java.h"
#include "modpack/modpack.h"

struct _NuvashaLauncherContext
{
  GObject parent_instance;

  NuvashaLauncherSettings *settings;
  NuvashaLauncherAccounts *accounts;
  NuvashaLauncherInstanceManager *instances;
  NuvashaLauncherDownloads *downloads;
  NuvashaLauncherDownloadService *download_service;
  NuvashaLauncherJavaProbeCache *java_cache;
  gboolean owns_java_cache;
  NuvashaLauncherSkinActivityTracker *skin_tracker;
  NuvashaLauncherCurseforgeClient *curseforge_client;
  NuvashaLauncherModrinthClient *modrinth_client;
};

G_DEFINE_FINAL_TYPE (NuvashaLauncherContext, nuvashalauncher_context, G_TYPE_OBJECT)

static void
nuvashalauncher_context_dispose (GObject *object)
{
  NuvashaLauncherContext *self = NUVASHALAUNCHER_CONTEXT (object);

  g_clear_object (&self->instances);
  g_clear_object (&self->accounts);
  g_clear_object (&self->settings);
  g_clear_object (&self->downloads);
  g_clear_object (&self->skin_tracker);
  g_clear_object (&self->curseforge_client);
  g_clear_object (&self->modrinth_client);
  if (self->owns_java_cache)
    g_clear_pointer (&self->java_cache, nuvashalauncher_java_probe_cache_free);
  else
    self->java_cache = NULL;
  self->download_service = NULL;

  G_OBJECT_CLASS (nuvashalauncher_context_parent_class)->dispose (object);
}

static void
nuvashalauncher_context_class_init (NuvashaLauncherContextClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);

  object_class->dispose = nuvashalauncher_context_dispose;
}

static void
nuvashalauncher_context_init (NuvashaLauncherContext *self G_GNUC_UNUSED)
{
}

NuvashaLauncherContext *
nuvashalauncher_context_new (void)
{
  NuvashaLauncherContext *self = g_object_new (NUVASHALAUNCHER_TYPE_CONTEXT, NULL);

  nuvashalauncher_settings_set_curseforge_api_key_listener (
    nuvashalauncher_curseforge_set_api_key);
  self->settings = nuvashalauncher_settings_new ();
  self->accounts = nuvashalauncher_accounts_new ();
  self->instances = nuvashalauncher_instance_manager_new (NULL);
  nuvashalauncher_instance_manager_set_recovery_hooks (
    self->instances,
    nuvashalauncher_modpack_recover_update,
    nuvashalauncher_modpack_clear_recovery);
  self->downloads = g_object_ref (nuvashalauncher_downloads_get_default ());
  nuvashalauncher_downloads_set_own_redirect_validator (
    self->downloads, nuvashalauncher_modpack_service_redirect_allowed);
  self->download_service = nuvashalauncher_downloads_get_service ();
  nuvashalauncher_download_set_cache_settings (self->download_service, self->settings);
  self->java_cache = nuvashalauncher_java_probe_cache_get_default ();
  self->owns_java_cache = FALSE;
  self->skin_tracker = g_object_ref (nuvashalauncher_skin_activity_tracker_get_default ());
  self->curseforge_client = g_object_ref (nuvashalauncher_curseforge_client_get_default ());
  self->modrinth_client = g_object_ref (nuvashalauncher_modrinth_client_get_default ());

  return self;
}

NuvashaLauncherContext *
nuvashalauncher_context_new_with_paths (const char *instances_dir)
{
  NuvashaLauncherContext *self = g_object_new (NUVASHALAUNCHER_TYPE_CONTEXT, NULL);

  self->settings = nuvashalauncher_settings_new ();
  self->accounts = nuvashalauncher_accounts_new ();
  self->instances = nuvashalauncher_instance_manager_new (instances_dir);
  nuvashalauncher_instance_manager_set_recovery_hooks (
    self->instances,
    nuvashalauncher_modpack_recover_update,
    nuvashalauncher_modpack_clear_recovery);
  self->downloads = nuvashalauncher_downloads_new ();
  nuvashalauncher_downloads_set_own_redirect_validator (
    self->downloads, nuvashalauncher_modpack_service_redirect_allowed);
  self->download_service = nuvashalauncher_downloads_get_own_service (self->downloads);
  nuvashalauncher_download_set_cache_settings (self->download_service, self->settings);
  self->java_cache = nuvashalauncher_java_probe_cache_new ();
  self->owns_java_cache = TRUE;
  self->skin_tracker = nuvashalauncher_skin_activity_tracker_new ();
  self->curseforge_client = nuvashalauncher_curseforge_client_new ();
  self->modrinth_client = nuvashalauncher_modrinth_client_new (self->download_service);

  return self;
}

void
nuvashalauncher_context_set_instances (NuvashaLauncherContext         *self,
                                       NuvashaLauncherInstanceManager *instances)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_CONTEXT (self));
  g_return_if_fail (instances == NULL || NUVASHALAUNCHER_IS_INSTANCE_MANAGER (instances));

  g_set_object (&self->instances, instances);
}

NuvashaLauncherSettings *
nuvashalauncher_context_get_settings (NuvashaLauncherContext *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_CONTEXT (self), NULL);
  return self->settings;
}

NuvashaLauncherAccounts *
nuvashalauncher_context_get_accounts (NuvashaLauncherContext *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_CONTEXT (self), NULL);
  return self->accounts;
}

NuvashaLauncherInstanceManager *
nuvashalauncher_context_get_instances (NuvashaLauncherContext *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_CONTEXT (self), NULL);
  return self->instances;
}

NuvashaLauncherDownloads *
nuvashalauncher_context_get_downloads (NuvashaLauncherContext *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_CONTEXT (self), NULL);
  return self->downloads;
}

NuvashaLauncherDownloadService *
nuvashalauncher_context_get_download_service (NuvashaLauncherContext *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_CONTEXT (self), NULL);
  return self->download_service;
}

NuvashaLauncherJavaProbeCache *
nuvashalauncher_context_get_java_cache (NuvashaLauncherContext *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_CONTEXT (self), NULL);
  return self->java_cache;
}

NuvashaLauncherSkinActivityTracker *
nuvashalauncher_context_get_skin_tracker (NuvashaLauncherContext *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_CONTEXT (self), NULL);
  return self->skin_tracker;
}

NuvashaLauncherCurseforgeClient *
nuvashalauncher_context_get_curseforge_client (NuvashaLauncherContext *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_CONTEXT (self), NULL);
  return self->curseforge_client;
}

NuvashaLauncherModrinthClient *
nuvashalauncher_context_get_modrinth_client (NuvashaLauncherContext *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_CONTEXT (self), NULL);
  return self->modrinth_client;
}
