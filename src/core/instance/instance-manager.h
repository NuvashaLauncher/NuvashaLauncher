/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* NuvashaLauncherInstanceManager: owns the instance list, storing each
 * instance's metadata in <instance>/instance.json and external paths in
 * <data dir>/external-instances.json.
 *
 * The object exposes a GListStore so that a UI can bind to it later.
 * No widgets are created here. */

#ifndef NUVASHALAUNCHER_INSTANCE_MANAGER_H
#define NUVASHALAUNCHER_INSTANCE_MANAGER_H

#include "instance.h"
#include "util/task.h"

G_BEGIN_DECLS

#define NUVASHALAUNCHER_TYPE_INSTANCE_MANAGER (nuvashalauncher_instance_manager_get_type ())

G_DECLARE_FINAL_TYPE (NuvashaLauncherInstanceManager, nuvashalauncher_instance_manager,
                      NUVASHALAUNCHER, INSTANCE_MANAGER, GObject)

#define NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR (nuvashalauncher_instance_manager_error_quark ())

typedef enum {
  NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_NOT_FOUND,        /* unknown instance */
  NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_INVALID_PATH,     /* unusable directory */
  NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_DIRECTORY_IN_USE, /* directory used by another instance */
  NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_MOVE_CLEANUP, /* new folder active, source remains */
  NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_IO                /* file could not be read or written */
} NuvashaLauncherInstanceManagerError;

enum {
  NUVASHALAUNCHER_INSTANCE_MANAGER_SIGNAL_SAVES_IDLE,
  NUVASHALAUNCHER_INSTANCE_MANAGER_N_SIGNALS
};

GQuark nuvashalauncher_instance_manager_error_quark (void);

typedef gboolean (*NuvashaLauncherInstanceRecoveryFunc) (
  NuvashaLauncherInstance  *instance,
  gboolean                 *recovered,
  GError                  **error);
typedef void (*NuvashaLauncherInstanceRecoveryClearFunc) (
  NuvashaLauncherInstance *instance);

/* Optional recovery hooks invoked when loading instances (used by modpack
 * update recovery without coupling instance-manager to modpack). */
void nuvashalauncher_instance_manager_set_recovery_hooks (
  NuvashaLauncherInstanceManager           *self,
  NuvashaLauncherInstanceRecoveryFunc       recover_func,
  NuvashaLauncherInstanceRecoveryClearFunc  clear_func);

/* @data_dir is the directory holding external-instances.json and the "instances"
 * subdirectory; NULL means g_get_user_data_dir()/nuvashalauncher. Nothing is read
 * yet: call nuvashalauncher_instance_manager_load() to fill the list. */
NuvashaLauncherInstanceManager *nuvashalauncher_instance_manager_new (const char *data_dir);

/* Discovers instances/<dir>/instance.json and any directories listed in
 * external-instances.json. Unreadable metadata files are quarantined with a
 * .corrupt suffix so healthy instances continue loading. */
gboolean nuvashalauncher_instance_manager_load (NuvashaLauncherInstanceManager *self,
                                    GError **error);

const char *nuvashalauncher_instance_manager_recovery_offer (GAsyncResult *result);
void nuvashalauncher_instance_manager_load_review_async (NuvashaLauncherInstanceManager *self,
                                                         GAsyncReadyCallback callback, gpointer user_data);
void nuvashalauncher_instance_manager_load_async (NuvashaLauncherInstanceManager *self,
                                                  GCancellable                   *cancellable,
                                                  GAsyncReadyCallback             callback,
                                                  gpointer                        user_data);
gboolean nuvashalauncher_instance_manager_load_finish (NuvashaLauncherInstanceManager  *self,
                                                       GAsyncResult                    *result,
                                                       GError                         **error);

/* Writes each instance's instance.json (and external-instances.json if needed)
 * atomically so a failed or interrupted save cannot corrupt them. */
gboolean nuvashalauncher_instance_manager_reconnect (NuvashaLauncherInstanceManager *self,
                                                    NuvashaLauncherInstance *instance,
                                                    const char *directory,
                                                    GError **error);
gboolean nuvashalauncher_instance_manager_save (NuvashaLauncherInstanceManager *self,
                                    GError **error);
gboolean nuvashalauncher_instance_manager_flush_sync (NuvashaLauncherInstanceManager *self,
                                                      GError **error);

/* When enabled, saves are validated synchronously and flushed off-thread
 * on a short debounce timer instead of blocking the main thread. */
void nuvashalauncher_instance_manager_set_deferred_save (NuvashaLauncherInstanceManager *self,
                                                         gboolean                        deferred);
gboolean nuvashalauncher_instance_manager_has_pending_saves (NuvashaLauncherInstanceManager *self);
/* Bypass the debounce timer. Completion is reported through saves-idle. */
void nuvashalauncher_instance_manager_request_flush (NuvashaLauncherInstanceManager *self);

/* Owned by the manager, do not unref: it is a GListStore of
 * NuvashaLauncherInstance. */
gboolean nuvashalauncher_instance_manager_save_order (NuvashaLauncherInstanceManager *self, GError **error);
GListStore *nuvashalauncher_instance_manager_get_instances (NuvashaLauncherInstanceManager *self);

 /* The directory a new instance of @name would land in when the caller
  * names none: <data dir>/instances/<unique name>. If @name is already in
  * use, the next available numeric suffix is used. (transfer full) */
char *nuvashalauncher_instance_manager_default_directory (NuvashaLauncherInstanceManager *self,
                                              const char *name);

/* The registered instance with this id, or NULL. Borrowed from the
 * store. */
NuvashaLauncherInstance *nuvashalauncher_instance_manager_get_by_id (NuvashaLauncherInstanceManager *self,
                                             const char *id);

/* The registered instance matching @key by exact ID or display name.
 * Fails with NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_NOT_FOUND if none
 * matches or if multiple instances share the display name. Borrowed. */
NuvashaLauncherInstance *nuvashalauncher_instance_manager_find (NuvashaLauncherInstanceManager *self,
                                                                 const char *key,
                                                                 GError **error);

 /* Creates an instance and registers it. @directory is the directory the
  * user picked; NULL derives it from the unique name under
  * <data dir>/instances/<name>. If the requested name is already in use,
  * a numeric suffix is added. The directory must be
 * absolute, must not contain ".." and must neither be, contain nor lie
 * inside the directory of another instance. Returns the new instance
 * (transfer full). */
NuvashaLauncherInstance *nuvashalauncher_instance_manager_create (NuvashaLauncherInstanceManager *self,
                                          const char *name,
                                          const char *directory,
                                          const char *minecraft_version,
                                          NuvashaLauncherLoader loader,
                                          const char *loader_version,
                                          GError **error);

/* Changes the display name and saves. Other fields can be edited by
 * setting the properties of the NuvashaLauncherInstance and calling
 * nuvashalauncher_instance_manager_save(). */
gboolean nuvashalauncher_instance_manager_rename (NuvashaLauncherInstanceManager *self,
                                      NuvashaLauncherInstance *instance,
                                      const char *new_name,
                                      GError **error);

/* Atomically updates one validated string property and persists it. */
gboolean nuvashalauncher_instance_manager_set_string (NuvashaLauncherInstanceManager *self,
                                          NuvashaLauncherInstance *instance,
                                          const char *property,
                                          const char *value,
                                          GError **error);

gboolean nuvashalauncher_instance_manager_set_memory_mib (NuvashaLauncherInstanceManager *self,
                                              NuvashaLauncherInstance *instance,
                                              guint memory_mib,
                                              GError **error);
gboolean nuvashalauncher_instance_manager_set_min_memory_mib (NuvashaLauncherInstanceManager *self,
                                                              NuvashaLauncherInstance *instance,
                                                              guint min_memory_mib,
                                                              GError **error);
gboolean nuvashalauncher_instance_manager_set_permgen_mib (NuvashaLauncherInstanceManager *self,
                                                           NuvashaLauncherInstance *instance,
                                                           guint permgen_mib,
                                                           GError **error);
gboolean nuvashalauncher_instance_manager_set_window_settings (NuvashaLauncherInstanceManager *self,
                                                               NuvashaLauncherInstance *instance,
                                                               guint game_width,
                                                               guint game_height,
                                                               gint game_fullscreen,
                                                               GError **error);
gboolean nuvashalauncher_instance_manager_set_performance_settings (NuvashaLauncherInstanceManager *self,
                                                                    NuvashaLauncherInstance *instance,
                                                                    gint use_dedicated_gpu,
                                                                    gint use_gamemode,
                                                                    gint use_mangohud,
                                                                    GError **error);
/* Records that @instance started running or finished a session, and saves. */
gboolean nuvashalauncher_instance_manager_record_launch (NuvashaLauncherInstanceManager *self,
                                                NuvashaLauncherInstance *instance,
                                                GError **error);
gboolean nuvashalauncher_instance_manager_finish_session (NuvashaLauncherInstanceManager *self,
                                                 NuvashaLauncherInstance *instance,
                                                 guint64 seconds,
                                                 gboolean crashed,
                                                 GError **error);
gboolean nuvashalauncher_instance_manager_set_loader (NuvashaLauncherInstanceManager *self,
                                          NuvashaLauncherInstance *instance,
                                          NuvashaLauncherLoader loader,
                                          const char *version,
                                          GError **error);

/* Validate the full destination path before moving any files. */
gboolean nuvashalauncher_instance_manager_check_new_directory (NuvashaLauncherInstanceManager *self,
                                                   NuvashaLauncherInstance *instance,
                                                   const char *directory,
                                                   char **canonical,
                                                   GError **error);

/* Move the instance folder into an existing @parent, keeping its basename.
 * Never merge with a folder already present there. */
NuvashaLauncherTaskScope *nuvashalauncher_instance_manager_move_into_async (NuvashaLauncherInstanceManager *self,
                                                            NuvashaLauncherInstance *instance,
                                                            const char *parent,
                                                            GAsyncReadyCallback callback,
                                                            gpointer user_data);

gboolean nuvashalauncher_instance_manager_move_into_finish (NuvashaLauncherInstanceManager *self,
                                                        GAsyncResult *result,
                                                        GError **error);

typedef enum {
  NUVASHALAUNCHER_DUPLICATE_SAVES         = 1 << 0,
  NUVASHALAUNCHER_DUPLICATE_SCREENSHOTS   = 1 << 1,
  NUVASHALAUNCHER_DUPLICATE_MODS          = 1 << 2,
  NUVASHALAUNCHER_DUPLICATE_RESOURCEPACKS = 1 << 3,
  NUVASHALAUNCHER_DUPLICATE_SHADERPACKS   = 1 << 4,
  NUVASHALAUNCHER_DUPLICATE_CONFIGS       = 1 << 5,
  NUVASHALAUNCHER_DUPLICATE_LOGS          = 1 << 6,
  NUVASHALAUNCHER_DUPLICATE_STATS         = 1 << 7,
  NUVASHALAUNCHER_DUPLICATE_ALL           = 0xFF
} NuvashaLauncherDuplicateFlags;

NuvashaLauncherTaskScope *nuvashalauncher_instance_manager_duplicate_with_options_async (
                                                     NuvashaLauncherInstanceManager *self,
                                                     NuvashaLauncherInstance *source,
                                                     const char *new_name,
                                                     NuvashaLauncherDuplicateFlags flags,
                                                     GAsyncReadyCallback callback,
                                                     gpointer user_data);

NuvashaLauncherInstance *nuvashalauncher_instance_manager_duplicate_finish (NuvashaLauncherInstanceManager *self,
                                                    GAsyncResult *result,
                                                    GError **error);

/* Removes the instance. The directory is only removed when
 * @delete_directory is TRUE; the metadata is removed after the
 * directory went away, so a failed deletion keeps the instance
 * registered. */
NuvashaLauncherTaskScope *nuvashalauncher_instance_manager_delete_async (NuvashaLauncherInstanceManager *self,
                                                  NuvashaLauncherInstance *instance,
                                                  gboolean delete_directory,
                                                  GAsyncReadyCallback callback,
                                                  gpointer user_data);

gboolean nuvashalauncher_instance_manager_delete_finish (NuvashaLauncherInstanceManager *self,
                                             GAsyncResult *result,
                                             GError **error);

G_END_DECLS

#endif /* NUVASHALAUNCHER_INSTANCE_MANAGER_H */
