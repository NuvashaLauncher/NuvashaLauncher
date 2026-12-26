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
  g_clear_pointer (&self->java_cache, nuvashalauncher_java_probe_cache_free);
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

static void
on_curseforge_api_key_notify (NuvashaLauncherSettings *settings,
                              GParamSpec              *pspec G_GNUC_UNUSED,
                              gpointer                 user_data G_GNUC_UNUSED)
{
  const char *key = nuvashalauncher_settings_get_curseforge_api_key (settings);
  nuvashalauncher_curseforge_set_api_key (key);
}

static NuvashaLauncherContext *
context_new_with_downloads (const char *instances_dir, NuvashaLauncherDownloads *downloads)
{
  NuvashaLauncherContext *self = g_object_new (NUVASHALAUNCHER_TYPE_CONTEXT, NULL);
  self->settings = nuvashalauncher_settings_new ();
  self->accounts = nuvashalauncher_accounts_new ();
  self->instances = nuvashalauncher_instance_manager_new (instances_dir);
  nuvashalauncher_instance_manager_set_recovery_hooks (
    self->instances,
    nuvashalauncher_modpack_recover_update,
    nuvashalauncher_modpack_clear_recovery);
  self->downloads = downloads;
  nuvashalauncher_downloads_set_own_redirect_validator (
    self->downloads, nuvashalauncher_modpack_service_redirect_allowed);
  self->download_service = nuvashalauncher_downloads_get_own_service (self->downloads);
  nuvashalauncher_download_set_cache_settings (self->download_service, self->settings);
  return self;
}

NuvashaLauncherContext *
nuvashalauncher_context_new (void)
{
  NuvashaLauncherContext *self = context_new_with_downloads (
    NULL, g_object_ref (nuvashalauncher_downloads_get_default ()));

  nuvashalauncher_curseforge_set_api_key (
    nuvashalauncher_settings_get_curseforge_api_key (self->settings));
  g_signal_connect_object (self->settings, "notify::curseforge-api-key",
                           G_CALLBACK (on_curseforge_api_key_notify), self, 0);
  return self;
}

NuvashaLauncherContext *
nuvashalauncher_context_new_with_paths (const char *instances_dir)
{
  NuvashaLauncherContext *self = context_new_with_downloads (
    instances_dir, nuvashalauncher_downloads_new ());
  self->java_cache = nuvashalauncher_java_probe_cache_new ();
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
  return self->java_cache != NULL ? self->java_cache
    : nuvashalauncher_java_probe_cache_get_default ();
}

NuvashaLauncherSkinActivityTracker *
nuvashalauncher_context_get_skin_tracker (NuvashaLauncherContext *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_CONTEXT (self), NULL);
  return self->skin_tracker != NULL ? self->skin_tracker
    : nuvashalauncher_skin_activity_tracker_get_default ();
}

NuvashaLauncherCurseforgeClient *
nuvashalauncher_context_get_curseforge_client (NuvashaLauncherContext *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_CONTEXT (self), NULL);
  return self->curseforge_client != NULL ? self->curseforge_client
    : nuvashalauncher_curseforge_client_get_default ();
}

NuvashaLauncherModrinthClient *
nuvashalauncher_context_get_modrinth_client (NuvashaLauncherContext *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_CONTEXT (self), NULL);
  return self->modrinth_client != NULL ? self->modrinth_client
    : nuvashalauncher_modrinth_client_get_default ();
}
