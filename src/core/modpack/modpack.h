/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* NuvashaLauncherModpack: the Modrinth modpack format (.mrpack).
 *
 * A .mrpack is a ZIP containing modrinth.index.json at its root. The manifest
 * lists installed files and dependencies;
 * Everything the pack installs is in the manifest's files array; the
 * zip itself only carries the overrides, the extra files a pack lays
 * over the instance.
 *
 * Security is decided here, not by whoever walks the file list: paths
 * are checked, archives are bounded and downloads have to come from the
 * hosts the format names. */

#ifndef NUVASHALAUNCHER_MODPACK_H
#define NUVASHALAUNCHER_MODPACK_H

#include <gio/gio.h>
#include <json-glib/json-glib.h>

#include "download/download.h"
#include "instance/instance-manager.h"
#include "modrinth/modrinth.h"

G_BEGIN_DECLS

#define NUVASHALAUNCHER_MODPACK_ERROR (nuvashalauncher_modpack_error_quark ())
#define NUVASHALAUNCHER_MODPACK_INVENTORY_FILE "modpack.json"
#define NUVASHALAUNCHER_MODPACK_PENDING_FILE ".nuvasha-modpack-pending"
#define NUVASHALAUNCHER_MODPACK_RECOVERY_FILE ".modpack-update-pending.json"

typedef enum {
  NUVASHALAUNCHER_MODPACK_ERROR_FORMAT,     /* the index is not what the format says */
  NUVASHALAUNCHER_MODPACK_ERROR_PATH,       /* a path would write outside the instance */
  NUVASHALAUNCHER_MODPACK_ERROR_ARCHIVE,    /* the .mrpack cannot be read as a zip */
  NUVASHALAUNCHER_MODPACK_ERROR_BOMB,       /* the archive is far larger than a pack */
  NUVASHALAUNCHER_MODPACK_ERROR_URL,        /* a download URL is not one nuvashalauncher accepts */
  NUVASHALAUNCHER_MODPACK_ERROR_HASH,       /* downloaded data failed verification */
  NUVASHALAUNCHER_MODPACK_ERROR_DOWNLOAD,   /* a file could not be downloaded */
  NUVASHALAUNCHER_MODPACK_ERROR_LOADER,     /* the Minecraft version or loader is unknown */
  NUVASHALAUNCHER_MODPACK_ERROR_IO,         /* the file system said no */
  NUVASHALAUNCHER_MODPACK_ERROR_CANCELLED,  /* the caller cancelled the install */
  NUVASHALAUNCHER_MODPACK_ERROR_SIZE_LIMIT /* a file exceeds the configured download budget */
} NuvashaLauncherModpackError;

GQuark nuvashalauncher_modpack_error_quark (void);

/* Archive limits used to detect decompression bombs. A pack names
 * every file it installs in the manifest and the overrides are the
 * config files, resource packs and pre-generated worlds on top of them:
 * the biggest packs on Modrinth unpack well past a gigabyte, so the cap
 * is generous. It is the *actual* inflated bytes that are counted while
 * the overrides are extracted, not what an entry announces, so a small
 * archive that claims to expand without end is still stopped. */
#define NUVASHALAUNCHER_MODPACK_MAX_ENTRIES     (65536)
#define NUVASHALAUNCHER_MODPACK_MAX_CONTENT_SIZE (32ULL * 1024 * 1024 * 1024)

/* Client-side availability of a file. */
typedef enum {
  NUVASHALAUNCHER_MODPACK_ENV_UNSPECIFIED, /* no environment restriction */
  NUVASHALAUNCHER_MODPACK_ENV_REQUIRED,
  NUVASHALAUNCHER_MODPACK_ENV_OPTIONAL,
  NUVASHALAUNCHER_MODPACK_ENV_UNSUPPORTED
} NuvashaLauncherModpackEnv;

/* One entry of the files array of the index. */
typedef struct
{
  char *path;              /* where in the instance it goes */
  char *sha1;
  char *sha512;
  goffset file_size;       /* the size the manifest announces, or 0 */
  NuvashaLauncherModpackEnv env_client;
  NuvashaLauncherModpackEnv env_server;
  GPtrArray *downloads;    /* char*, tried in the order given */
} NuvashaLauncherModpackFile;

void nuvashalauncher_modpack_file_free (NuvashaLauncherModpackFile *file);

G_DEFINE_AUTOPTR_CLEANUP_FUNC (NuvashaLauncherModpackFile, nuvashalauncher_modpack_file_free)

/* One entry in the dependency object: the required version for a name,
 * e.g. "minecraft" -> "1.20.1", "fabric-loader" -> "0.15.11". */
typedef struct
{
  char *name;
  char *version;
} NuvashaLauncherModpackDependency;

void nuvashalauncher_modpack_dependency_free (NuvashaLauncherModpackDependency *dependency);

G_DEFINE_AUTOPTR_CLEANUP_FUNC (NuvashaLauncherModpackDependency,
                               nuvashalauncher_modpack_dependency_free)

/* Parsed index data plus resolved dependency information. */
typedef struct
{
  guint format_version;
  char *game;              /* always "minecraft" to be one nuvashalauncher installs */
  char *version_id;
  char *name;
  char *summary;
  char *icon;               /* relative path inside the installed pack */
  GPtrArray *files;        /* NuvashaLauncherModpackFile* */
  GPtrArray *dependencies; /* NuvashaLauncherModpackDependency* */

  char *minecraft_version;
  NuvashaLauncherLoader loader;
  char *loader_version;

  /* The .mrpack this index was read from, for extracting the
   * overrides at install time. Set by nuvashalauncher_modpack_new_from_zip(). */
  char *archive_path;
} NuvashaLauncherModpack;

void nuvashalauncher_modpack_free (NuvashaLauncherModpack *modpack);

G_DEFINE_AUTOPTR_CLEANUP_FUNC (NuvashaLauncherModpack, nuvashalauncher_modpack_free)

/* The manifest out of the JSON bytes. A path that leaves the instance,
 * a file with one hash missing or a format version other than the one
 * the format has today is a pack nuvashalauncher refuses to install. */
NuvashaLauncherModpack *nuvashalauncher_modpack_new_from_json (const char *json,
                                       gssize length,
                                       GError **error);

/* The manifest out of the .mrpack on disk. Every entry of the archive
 * is checked before the manifest is even parsed: no symlink, no
 * hardlink, no path outside the instance, no bomb. */
NuvashaLauncherModpack *nuvashalauncher_modpack_new_from_zip (const char *zip_path, GError **error);

NuvashaLauncherTaskScope *nuvashalauncher_modpack_new_from_zip_async (const char *zip_path,
                                              GAsyncReadyCallback callback,
                                              gpointer user_data);

NuvashaLauncherModpack *nuvashalauncher_modpack_new_from_zip_finish (GAsyncResult *result,
                                             GError **error);

/* The Minecraft version and the loader the pack runs on, out of its
 * dependencies. A loader the pack does not name leaves the instance on
 * vanilla. */
gboolean nuvashalauncher_modpack_resolve (NuvashaLauncherModpack *modpack, GError **error);

/* The files the pack requires to run on the client, and the ones it
 * only offers. (transfer full) one array per call, borrowing the
 * NuvashaLauncherModpackFile* the pack owns, never NULL. */
GPtrArray *nuvashalauncher_modpack_required_client_files (NuvashaLauncherModpack *modpack);
GPtrArray *nuvashalauncher_modpack_optional_client_files (NuvashaLauncherModpack *modpack);

/* Both hashes of the manifest, out of the bytes on the disk. */
NuvashaLauncherTaskScope *nuvashalauncher_modpack_verify_file_async (const NuvashaLauncherModpackFile *file,
                                            const char *path,
                                            GAsyncReadyCallback callback,
                                            gpointer user_data);

gboolean nuvashalauncher_modpack_verify_file_finish (GAsyncResult *result, GError **error);

/* The check every path the pack writes is run through. */
gboolean nuvashalauncher_modpack_path_is_safe (const char *path);
gboolean nuvashalauncher_modpack_has_archive_suffix (const char *path);

goffset nuvashalauncher_modpack_get_file_limit (void);

/* The configured cap on unpacked bytes. Tests can override it, then reset
 * the override by passing zero. */
void nuvashalauncher_modpack_set_content_limit (guint64 bytes);
guint64 nuvashalauncher_modpack_get_content_limit (void);

/* The hosts the format permits the files to come from. */
gboolean nuvashalauncher_modpack_download_url_allowed (const char *url);
gboolean nuvashalauncher_modpack_redirect_allowed (const char *original,
                                                   const char *redirected);
gboolean nuvashalauncher_modpack_service_redirect_allowed (const char *original,
                                                           const char *redirected);

/* Progress reported between files during installation. */
typedef void (*NuvashaLauncherModpackProgressFunc) (guint files_done,
                                        guint files_total,
                                        const char *path,
                                        gpointer user_data);

/* Downloads the files of @modpack, checks their hashes, lays the
 * overrides over them and only then moves everything next to
 * @directory and registers the instance with @manager.
 *
 * @directory may be NULL: the manager's own default for @name is
 * taken. @optional_files borrows NuvashaLauncherModpackFile* out of @modpack for
 * the files the user picked, may be NULL.
 *
 * The install is built in a temporary directory next to the target.
 * Should anything fail, or the caller cancel, the directory is removed
 * and nothing touches an instance that was already there.
 *
 * Every download has to clear both hashes of the manifest. What the
 * user sees as "N of M files" goes to @progress. Both @callback and
 * @progress receive @user_data. */
NuvashaLauncherTaskScope *nuvashalauncher_modpack_install_async (NuvashaLauncherModpack *modpack,
                                         NuvashaLauncherInstanceManager *manager,
                                         const char *name,
                                         const char *directory,
                                         const GPtrArray *optional_files,
                                         NuvashaLauncherModpackProgressFunc progress,
                                         GAsyncReadyCallback callback,
                                         gpointer user_data);

/* (transfer full) the new instance, registered. NULL on error. */
NuvashaLauncherInstance *nuvashalauncher_modpack_install_finish (GAsyncResult *result,
                                           GError **error);

/* Managed pack metadata (<instance>/modpack.json), uniform for Modrinth and CurseForge. */
typedef struct {
  char *provider;          /* "Modrinth" or "CurseForge" */
  char *name;
  char *summary;
  char *project_id;
  char *version_id;        /* Modrinth version ID or CurseForge file ID */
  char *version_name;      /* display/version string */
  char *channel;           /* "release", "beta", "alpha" */
  gint64 published_usec;   /* serialized as UTC ISO-8601 "published_at" */
  char *archive_sha1;      /* Modrinth .mrpack SHA-1 */
  guint32 archive_murmur2; /* CurseForge .zip Murmur2 */
  GPtrArray *files;        /* sorted owned char* relative paths owned by the pack */
} NuvashaLauncherModpackMetadata;

void nuvashalauncher_modpack_metadata_free (NuvashaLauncherModpackMetadata *meta);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (NuvashaLauncherModpackMetadata, nuvashalauncher_modpack_metadata_free)

NuvashaLauncherModpackMetadata *nuvashalauncher_modpack_metadata_read (const char *directory);
gboolean nuvashalauncher_modpack_metadata_write (const char                           *directory,
                                                 const NuvashaLauncherModpackMetadata *meta,
                                                 GError                              **error);

void nuvashalauncher_modpack_identify_publication (NuvashaLauncherInstance *instance);
gboolean nuvashalauncher_modpack_link_publication (const char *directory, const char *archive_hash,
  const NuvashaLauncherCatalogVersion *version, GError **error);
NuvashaLauncherTaskScope *nuvashalauncher_modpack_stage_async (
  NuvashaLauncherModpack *modpack, const char *directory, const GPtrArray *optional_files,
  GAsyncReadyCallback callback, gpointer user_data);
GPtrArray *nuvashalauncher_modpack_list_collisions (const char *directory, const char *stage,
                                                    GCancellable *cancellable, GError **error);
gboolean nuvashalauncher_modpack_merge_instance (const char *directory, const char *stage,
                                                GCancellable *cancellable, GError **error);
gboolean nuvashalauncher_modpack_commit_update (NuvashaLauncherInstanceManager *manager,
  NuvashaLauncherInstance *instance, NuvashaLauncherModpack *pack,
  const char *directory, const char *stage, GError **error);
gboolean nuvashalauncher_modpack_recover_update (NuvashaLauncherInstance *instance,
                                                    gboolean *recovered, GError **error);
void nuvashalauncher_modpack_clear_recovery (NuvashaLauncherInstance *instance);

char *nuvashalauncher_modpack_create_temp_archive (GError **error);
char *nuvashalauncher_modpack_create_staging_dir (const char *tag, GError **error);
guint nuvashalauncher_modpack_cleanup_abandoned_staging_in_dir (const char *tmp_dir,
                                                                gint64      max_age_seconds);
guint nuvashalauncher_modpack_cleanup_abandoned_staging (gint64 max_age_seconds);
NuvashaLauncherTaskScope *nuvashalauncher_modpack_cleanup_abandoned_staging_async (
  gint64              max_age_seconds,
  GAsyncReadyCallback callback,
  gpointer            user_data);
gboolean nuvashalauncher_modpack_remove_archive (const char *path, GError **error);
gboolean nuvashalauncher_modpack_install_icon (NuvashaLauncherInstanceManager *manager,
                                   NuvashaLauncherInstance *instance,
                                   const char *source_path, GError **error);
gboolean nuvashalauncher_modpack_icon_is_regular (const char *path);

/* Writes @instance as a .mrpack at @path. The archive contains the
 * instance's manifest and its files under overrides/. Archive creation is
 * performed away from the GTK main loop. */
typedef void (*NuvashaLauncherModpackExportProgressFunc) (guint64 done, guint64 total,
                                               const char *detail,
                                               gpointer user_data);

NuvashaLauncherTaskScope *nuvashalauncher_modpack_export_async (NuvashaLauncherInstance *instance, const char *path,
                                        const char *pack_name, const char *summary,
                                        const char *version_id,
                                        gboolean include_transient,
                                        NuvashaLauncherModpackExportProgressFunc progress,
                                        gpointer progress_data,
                                        GAsyncReadyCallback callback,
                                        gpointer user_data);

gboolean nuvashalauncher_modpack_export_finish (GAsyncResult *result, GError **error);

G_END_DECLS

#endif /* NUVASHALAUNCHER_MODPACK_H */
