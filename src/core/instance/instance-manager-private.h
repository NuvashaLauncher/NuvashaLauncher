/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_INSTANCE_MANAGER_PRIVATE_H
#define NUVASHALAUNCHER_INSTANCE_MANAGER_PRIVATE_H

#include "instance-manager.h"

void instance_manager_seed_icons (NuvashaLauncherInstanceManager *self);
GPtrArray *instance_manager_icon_paths (NuvashaLauncherInstanceManager *self);
char *instance_manager_assign_icon (NuvashaLauncherInstanceManager *self,
                                    NuvashaLauncherInstance *instance);

struct _NuvashaLauncherInstanceManager
{
  GObject parent_instance;

  GListStore *instances;
  char *data_dir;
  char *metadata_path;
  char *instances_dir;
  GFileMonitor *instances_monitor;
  guint directory_check_source;

  gboolean deferred_save;
  guint save_debounce_source;
  gboolean save_in_flight;
  gboolean save_dirty;
  guint64 save_generation;
  gboolean flush_requested;
  gboolean save_failed;
  GMutex save_io_mutex;

  guint dir_check_debounce_source;
  gboolean dir_check_in_flight;
  gboolean dir_check_again;

  gboolean external_registry_unsupported;
  GPtrArray *preserved_external_dirs;

  NuvashaLauncherInstanceRecoveryFunc recovery_func;
  NuvashaLauncherInstanceRecoveryClearFunc recovery_clear_func;
};

extern guint nuvashalauncher_instance_manager_signals[NUVASHALAUNCHER_INSTANCE_MANAGER_N_SIGNALS];

gboolean instance_manager_check_registered (NuvashaLauncherInstanceManager *self,
                                            NuvashaLauncherInstance *instance,
                                            guint *position, GError **error);
char *instance_directory (NuvashaLauncherInstance *instance);
char *instance_name (NuvashaLauncherInstance *instance);
char *instance_name_key (const char *name);
gboolean instance_name_is_usable (const char *name);
const char *instance_name_forbidden_character (const char *name);
gboolean instance_name_is_taken (NuvashaLauncherInstanceManager *self,
                                 NuvashaLauncherInstance *except,
                                 const char *name);
char *unique_instance_name (NuvashaLauncherInstanceManager *self, const char *name);
char *unused_instance_directory (NuvashaLauncherInstanceManager *self, const char *name);
char *default_instance_directory (NuvashaLauncherInstanceManager *self, const char *name);
gboolean check_instance_directory (NuvashaLauncherInstanceManager *self,
                                   const char *directory,
                                   NuvashaLauncherInstance *moved,
                                   char **canonical, GError **error);
gboolean instance_directory_is_used (NuvashaLauncherInstanceManager *self,
                                     NuvashaLauncherInstance *except,
                                     const char *directory);
gboolean remove_instance_and_save (NuvashaLauncherInstanceManager *self,
                                   NuvashaLauncherInstance *instance, GError **error);
void check_instance_directories_async (NuvashaLauncherInstanceManager *self);
gboolean instance_manager_flush_sync (NuvashaLauncherInstanceManager *self,
                                      GError **error);
void instance_manager_dispose_saves (NuvashaLauncherInstanceManager *self);

#endif
