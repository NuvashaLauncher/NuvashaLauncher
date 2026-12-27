/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* NuvashaLauncherCurseforge: CurseForge Core API v1 client for mods, resource
 * packs, shader packs, datapacks, modpacks, and Murmur2 fingerprinting. */

#ifndef NUVASHALAUNCHER_CURSEFORGE_H
#define NUVASHALAUNCHER_CURSEFORGE_H

#include <gio/gio.h>
#include <json-glib/json-glib.h>

#include "content/content-catalog.h"
#include "util/task.h"

G_BEGIN_DECLS

#define NUVASHALAUNCHER_CURSEFORGE_URL "https://api.curseforge.com/v1"
#define NUVASHALAUNCHER_CURSEFORGE_API_KEY_HEADER "x-api-key"
#define NUVASHALAUNCHER_CURSEFORGE_GAME_ID 432
#define NUVASHALAUNCHER_CURSEFORGE_MAX_RESULTS 10000

#define NUVASHALAUNCHER_CURSEFORGE_ERROR (nuvashalauncher_curseforge_error_quark ())

typedef enum {
  NUVASHALAUNCHER_CURSEFORGE_ERROR_NETWORK,
  NUVASHALAUNCHER_CURSEFORGE_ERROR_HTTP,
  NUVASHALAUNCHER_CURSEFORGE_ERROR_RATE_LIMIT,
  NUVASHALAUNCHER_CURSEFORGE_ERROR_PARSE,
  NUVASHALAUNCHER_CURSEFORGE_ERROR_NOT_FOUND,
  NUVASHALAUNCHER_CURSEFORGE_ERROR_NO_API_KEY
} NuvashaLauncherCurseforgeError;

GQuark nuvashalauncher_curseforge_error_quark (void);

/* ---------------------------------------------------------- *
 * Client object & API key / base URL configuration
 * ---------------------------------------------------------- */

#define NUVASHALAUNCHER_TYPE_CURSEFORGE_CLIENT (nuvashalauncher_curseforge_client_get_type ())
G_DECLARE_FINAL_TYPE (NuvashaLauncherCurseforgeClient, nuvashalauncher_curseforge_client,
                      NUVASHALAUNCHER, CURSEFORGE_CLIENT, GObject)

NuvashaLauncherCurseforgeClient *nuvashalauncher_curseforge_client_new (void);
NuvashaLauncherCurseforgeClient *nuvashalauncher_curseforge_client_get_default (void);

void        nuvashalauncher_curseforge_client_set_api_key (
  NuvashaLauncherCurseforgeClient *self, const char *api_key);
const char *nuvashalauncher_curseforge_client_get_api_key (
  NuvashaLauncherCurseforgeClient *self);
gboolean    nuvashalauncher_curseforge_client_has_api_key (
  NuvashaLauncherCurseforgeClient *self);
void        nuvashalauncher_curseforge_client_set_base_url (
  NuvashaLauncherCurseforgeClient *self, const char *base_url);
const char *nuvashalauncher_curseforge_client_get_base_url (
  NuvashaLauncherCurseforgeClient *self);
void        nuvashalauncher_curseforge_client_clear_cache (
  NuvashaLauncherCurseforgeClient *self);

void        nuvashalauncher_curseforge_set_api_key (const char *api_key);
gboolean    nuvashalauncher_curseforge_has_api_key (void);

/* Override base URL for tests; NULL resets to NUVASHALAUNCHER_CURSEFORGE_URL. */
void        nuvashalauncher_curseforge_set_base_url (const char *base_url);
const char *nuvashalauncher_curseforge_get_base_url (void);

/* ---------------------------------------------------------- *
 * Type & loader mapping
 * ---------------------------------------------------------- */

guint    nuvashalauncher_curseforge_class_id_for_type (NuvashaLauncherContentType type);
enum {
  CF_LOADER_FORGE = 1,
  CF_LOADER_FABRIC = 4,
  CF_LOADER_QUILT = 5,
  CF_LOADER_NEOFORGE = 6,
};

guint    nuvashalauncher_curseforge_loader_type_from_string (const char *loader);
gboolean nuvashalauncher_curseforge_mc_version_is_legacy (const char *mc_version);

/* ---------------------------------------------------------- *
 * Murmur2 fingerprinting (seed 1, whitespace stripped)
 * ---------------------------------------------------------- */

guint32 nuvashalauncher_curseforge_fingerprint_bytes (const guint8 *data, gsize length);
gboolean nuvashalauncher_curseforge_fingerprint_file (const char *path,
                                                      guint32    *out_fingerprint,
                                                      GError    **error);

/* ---------------------------------------------------------- *
 * Data models
 * ---------------------------------------------------------- */

typedef struct {
  guint id;
  char *name;
  char *slug;
} NuvashaLauncherCurseforgeCategory;

void nuvashalauncher_curseforge_category_free (NuvashaLauncherCurseforgeCategory *cat);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (NuvashaLauncherCurseforgeCategory, nuvashalauncher_curseforge_category_free)

typedef struct {
  guint mod_id;
  guint relation_type; /* 1=Embedded, 2=Optional, 3=Required, 4=Tool, 5=Incompatible, 6=Include */
} NuvashaLauncherCurseforgeDependency;

typedef struct {
  guint file_id;
  guint mod_id;
  char *display_name;
  char *file_name;
  char *download_url; /* NULL when third-party distribution is disabled */
  char *sha1;
  char *date_published;
  gint64 published_usec;
  gboolean has_published_usec;
  guint64 downloads;
  guint64 file_length;
  guint32 murmur2;
  guint release_type; /* 1=Release, 2=Beta, 3=Alpha */
  GPtrArray *game_versions; /* char* */
  GPtrArray *dependencies;  /* NuvashaLauncherCurseforgeDependency* */
} NuvashaLauncherCurseforgeFile;

void nuvashalauncher_curseforge_file_free (NuvashaLauncherCurseforgeFile *file);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (NuvashaLauncherCurseforgeFile, nuvashalauncher_curseforge_file_free)

typedef struct {
  guint mod_id;
  guint class_id;
  char *slug;
  char *name;
  char *summary;
  char *author;
  char *icon_url;
  char *website_url;
  char *source_url;
  char *issues_url;
  char *wiki_url;
  guint64 downloads;
  GPtrArray *categories; /* char* */
} NuvashaLauncherCurseforgeProject;

void nuvashalauncher_curseforge_project_free (NuvashaLauncherCurseforgeProject *project);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (NuvashaLauncherCurseforgeProject, nuvashalauncher_curseforge_project_free)

/* Converts a CurseForge project into NuvashaLauncherCatalogProject shape so
 * the shared browser model and UI rows can display it directly. */
NuvashaLauncherCatalogProject *nuvashalauncher_curseforge_project_to_modrinth (
  const NuvashaLauncherCurseforgeProject *project);

/* Converts a CurseForge file into NuvashaLauncherCatalogVersion shape so
 * the shared version picker and install pipeline can handle it directly. */
NuvashaLauncherCatalogVersion *nuvashalauncher_curseforge_file_to_modrinth_version (
  const NuvashaLauncherCurseforgeFile *file);

typedef struct {
  GPtrArray *projects; /* NuvashaLauncherCurseforgeProject* */
  guint64 total_count;
  guint index;
  guint page_size;
} NuvashaLauncherCurseforgeSearchResult;

void nuvashalauncher_curseforge_search_result_free (NuvashaLauncherCurseforgeSearchResult *res);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (NuvashaLauncherCurseforgeSearchResult, nuvashalauncher_curseforge_search_result_free)

typedef struct {
  guint32 fingerprint;
  guint mod_id;
  NuvashaLauncherCurseforgeFile *file;
} NuvashaLauncherCurseforgeFingerprintMatch;

void nuvashalauncher_curseforge_fingerprint_match_free (NuvashaLauncherCurseforgeFingerprintMatch *m);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (NuvashaLauncherCurseforgeFingerprintMatch, nuvashalauncher_curseforge_fingerprint_match_free)

/* ---------------------------------------------------------- *
 * Fixture-testable JSON parsers & HTML sanitization
 * ---------------------------------------------------------- */

NuvashaLauncherCurseforgeSearchResult *nuvashalauncher_curseforge_parse_search (
  const char *json, gssize length, GError **error);

/* Parses /v1/mods/{id}/files or /v1/mods/files. When @mc_version and @loader
 * are non-NULL, applies CurseForge compatibility filtering (including < 1.14
 * Forge untagged-loader fallback). */
GPtrArray *nuvashalauncher_curseforge_parse_files (const char *json,
                                                   gssize      length,
                                                   const char *mc_version,
                                                   const char *loader,
                                                   GError    **error);

GPtrArray *nuvashalauncher_curseforge_parse_categories (const char *json,
                                                        gssize      length,
                                                        guint       class_id,
                                                        GError    **error);

/* Returns GPtrArray of NuvashaLauncherCurseforgeFingerprintMatch*. */
GPtrArray *nuvashalauncher_curseforge_parse_fingerprints (const char *json,
                                                          gssize      length,
                                                          GError    **error);

/* Strips unsafe tags (script, style, iframe, object) from CurseForge HTML. */
char *nuvashalauncher_curseforge_sanitize_html (const char *html);
/* Collect unique project IDs in file order and map resolved IDs to class IDs. */
GArray *nuvashalauncher_curseforge_mod_ids (GPtrArray *files);
GHashTable *nuvashalauncher_curseforge_mod_classes (GPtrArray *projects);

/* Maps a CurseForge classId (6=mods, 12=resourcepacks, 6552=shaderpacks, etc.)
 * to its target instance subfolder and content type. Unknown IDs default to mods. */
const char *nuvashalauncher_curseforge_folder_for_class_id (guint class_id);
NuvashaLauncherContentType nuvashalauncher_curseforge_content_type_for_class_id (guint class_id);

/* ---------------------------------------------------------- *
 * Async HTTP requests
 * ---------------------------------------------------------- */

typedef struct {
  NuvashaLauncherContentType type;
  const char *query;
  const char *minecraft_version;
  const char *loader;
  GPtrArray  *loaders;      /* const char* loader names, optional (overrides @loader when non-NULL) */
  GPtrArray  *category_ids; /* const char* numeric IDs, optional */
  guint       sort_field;   /* 1=Featured, 2=Popularity, 3=LastUpdated, 6=TotalDownloads */
  guint       index;
  guint       page_size;
} NuvashaLauncherCurseforgeSearchQuery;

NuvashaLauncherTaskScope *nuvashalauncher_curseforge_search_async (
  const NuvashaLauncherCurseforgeSearchQuery *query,
  GAsyncReadyCallback                         callback,
  gpointer                                    user_data);

NuvashaLauncherCurseforgeSearchResult *nuvashalauncher_curseforge_search_finish (
  GAsyncResult *result, GError **error);

NuvashaLauncherTaskScope *nuvashalauncher_curseforge_files_async (
  guint               mod_id,
  const char         *minecraft_version,
  const char         *loader,
  GAsyncReadyCallback callback,
  gpointer            user_data);

GPtrArray *nuvashalauncher_curseforge_files_finish (GAsyncResult *result, GError **error);

NuvashaLauncherTaskScope *nuvashalauncher_curseforge_categories_async (
  NuvashaLauncherContentType type,
  GAsyncReadyCallback        callback,
  gpointer                   user_data);

GPtrArray *nuvashalauncher_curseforge_categories_finish (GAsyncResult *result, GError **error);

NuvashaLauncherTaskScope *nuvashalauncher_curseforge_fingerprints_async (
  const guint32      *fingerprints,
  gsize               count,
  GAsyncReadyCallback callback,
  gpointer            user_data);

GPtrArray *nuvashalauncher_curseforge_fingerprints_finish (GAsyncResult *result, GError **error);

NuvashaLauncherTaskScope *nuvashalauncher_curseforge_get_files_batch_async (
  const guint        *file_ids,
  gsize               count,
  GAsyncReadyCallback callback,
  gpointer            user_data);

GPtrArray *nuvashalauncher_curseforge_get_files_batch_finish (GAsyncResult *result, GError **error);

NuvashaLauncherTaskScope *nuvashalauncher_curseforge_mods_by_ids_async (
  const guint        *mod_ids,
  gsize               count,
  GAsyncReadyCallback callback,
  gpointer            user_data);

GPtrArray *nuvashalauncher_curseforge_mods_by_ids_finish (GAsyncResult *result, GError **error);

NuvashaLauncherTaskScope *nuvashalauncher_curseforge_description_async (
  guint               mod_id,
  GAsyncReadyCallback callback,
  gpointer            user_data);

char *nuvashalauncher_curseforge_description_finish (GAsyncResult *result, GError **error);

G_END_DECLS

#endif /* NUVASHALAUNCHER_CURSEFORGE_H */
