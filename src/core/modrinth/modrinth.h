/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* NuvashaLauncherModrinth: reading the Modrinth API v2 for the three kinds of
 * content an instance carries: mods, resource packs and shader packs.
 *
 * This module speaks the Modrinth API directly.
 *
 * Compatibility is decided here and never shown to a user afterwards:
 * a mod is only ever listed for the Minecraft version and the loader of
 * the instance it would go into, and a resource pack or a shader pack
 * only for the Minecraft version. A version that does not fit never
 * reaches a list, so nothing can be installed that the game would
 * refuse to load.
 *
 * Everything is a plain data object built from a JSON answer, and every
 * function that has to parse an answer also exists in a form a test can
 * hand a fixture to. */

#ifndef NUVASHALAUNCHER_MODRINTH_H
#define NUVASHALAUNCHER_MODRINTH_H

#include <gio/gio.h>
#include <json-glib/json-glib.h>

#include "content/content-catalog.h"
#include "util/task.h"

G_BEGIN_DECLS

/* The Modrinth API v2. */
#define NUVASHALAUNCHER_MODRINTH_URL "https://api.modrinth.com/v2"

typedef struct _NuvashaLauncherDownloadService NuvashaLauncherDownloadService;

#define NUVASHALAUNCHER_TYPE_MODRINTH_CLIENT (nuvashalauncher_modrinth_client_get_type ())
G_DECLARE_FINAL_TYPE (NuvashaLauncherModrinthClient, nuvashalauncher_modrinth_client,
                      NUVASHALAUNCHER, MODRINTH_CLIENT, GObject)

NuvashaLauncherModrinthClient *nuvashalauncher_modrinth_client_new (
  NuvashaLauncherDownloadService *download_service);
NuvashaLauncherModrinthClient *nuvashalauncher_modrinth_client_get_default (void);

void        nuvashalauncher_modrinth_client_set_base_url (
  NuvashaLauncherModrinthClient *self, const char *base_url);
const char *nuvashalauncher_modrinth_client_get_base_url (
  NuvashaLauncherModrinthClient *self);
NuvashaLauncherDownloadService *nuvashalauncher_modrinth_client_get_download_service (
  NuvashaLauncherModrinthClient *self);

/* Override base URL for tests; NULL resets to NUVASHALAUNCHER_MODRINTH_URL. */
void        nuvashalauncher_modrinth_set_base_url (const char *base_url);
const char *nuvashalauncher_modrinth_get_base_url (void);

/* Modrinth asks every client to name itself, and to carry an address its
 * operators can reach it at if they need to. */
#define NUVASHALAUNCHER_MODRINTH_USER_AGENT \
  "nuvashalauncher (https://github.com/nuvashalauncher/nuvashalauncher)"

#define NUVASHALAUNCHER_MODRINTH_ERROR (nuvashalauncher_modrinth_error_quark ())

typedef enum {
  NUVASHALAUNCHER_MODRINTH_ERROR_NETWORK,   /* the API could not be reached */
  NUVASHALAUNCHER_MODRINTH_ERROR_HTTP,      /* an HTTP status that is not success */
  NUVASHALAUNCHER_MODRINTH_ERROR_RATE_LIMIT, /* HTTP 429, too many requests */
  NUVASHALAUNCHER_MODRINTH_ERROR_PARSE,
  NUVASHALAUNCHER_MODRINTH_ERROR_NOT_FOUND  /* no such project, version or hash */
} NuvashaLauncherModrinthError;

GQuark nuvashalauncher_modrinth_error_quark (void);

/* What one search asked for. @loader is NULL for the content that does
 * not need one, and @categories is a GPtrArray of const char* that may
 * be NULL. */
typedef struct {
  NuvashaLauncherContentType type;
  char *query;            /* "" asks for everything */
  char *minecraft_version;
  char *loader;           /* "fabric", "forge", ... or NULL */
  GPtrArray *categories;  /* (element-free) const char* */
  GPtrArray *minecraft_versions; /* (element-free) const char* */
  GPtrArray *loaders;      /* (element-free) const char* */
  char *sort;              /* relevance, downloads, newest, updated, follows */
  guint offset;
  guint limit;
} NuvashaLauncherModrinthSearch;

void nuvashalauncher_modrinth_search_free (NuvashaLauncherModrinthSearch *search);

G_DEFINE_AUTOPTR_CLEANUP_FUNC (NuvashaLauncherModrinthSearch, nuvashalauncher_modrinth_search_free)

/* What a search answers: the projects that matched and how many there
 * are in all, which is what the pagination is read from. */
typedef struct {
  GPtrArray *projects;
  guint64 total_hits;
} NuvashaLauncherModrinthResults;

void nuvashalauncher_modrinth_results_free (NuvashaLauncherModrinthResults *results);

G_DEFINE_AUTOPTR_CLEANUP_FUNC (NuvashaLauncherModrinthResults, nuvashalauncher_modrinth_results_free)

/* The URL of a search, built from its facets and its pagination. The
 * facets are what makes the answer compatible with the instance: the
 * project type, and for a mod the Minecraft version and the loader.
 *
 * (transfer full). What a test builds and what the client asks with. */
char *nuvashalauncher_modrinth_search_url (const NuvashaLauncherModrinthSearch *search);

/* The same facets on their own, the way Modrinth wants them: an array
 * of arrays of "name:value" strings.
 *
 * (transfer full). */
char *nuvashalauncher_modrinth_facets (const NuvashaLauncherModrinthSearch *search);

/* Searches. The answers are only the projects that fit the Minecraft
 * version and the loader the search asked for. */
NuvashaLauncherTaskScope *nuvashalauncher_modrinth_search_async (const NuvashaLauncherModrinthSearch *search,
                                          GAsyncReadyCallback callback,
                                          gpointer user_data);

/* (transfer full). NULL on error. */
NuvashaLauncherModrinthResults *nuvashalauncher_modrinth_search_finish (GAsyncResult  *result,
                                                          GError       **error);

NuvashaLauncherTaskScope *nuvashalauncher_modrinth_version_by_id_async (const char *version_id,
                                                GAsyncReadyCallback callback,
                                                gpointer user_data);

/* The projects out of what /search answered, and the total it counted.
 * This is what the fetch above parses, and what a test hands a fixture
 * to. (transfer full) */
NuvashaLauncherModrinthResults *nuvashalauncher_modrinth_results_from_json (const char *json,
                                                    gssize      length,
                                                    GError     **error);
NuvashaLauncherModrinthResults *nuvashalauncher_modrinth_results_from_node (JsonNode   *root,
                                                                            GError     **error);

/* ---------------------------------------------------------- *
 * What a project answers
 * ---------------------------------------------------------- */

/* One project in full: what a detail page shows. */
typedef struct {
  char *project_id;
  char *slug;
  char *title;
  char *description;
  char *author;
  char *icon_url;
  char *body;          /* the description as Markdown */
  char *project_type;
  char *license;
  char *source_url;
  char *issues_url;
  char *wiki_url;
  guint64 downloads;
  guint64 followers;
  GPtrArray *game_versions; /* const char* */
  GPtrArray *categories;    /* const char* */
  GPtrArray *loaders;       /* const char* */
} NuvashaLauncherModrinthDetails;

void nuvashalauncher_modrinth_details_free (NuvashaLauncherModrinthDetails *details);

G_DEFINE_AUTOPTR_CLEANUP_FUNC (NuvashaLauncherModrinthDetails, nuvashalauncher_modrinth_details_free)

NuvashaLauncherTaskScope *nuvashalauncher_modrinth_details_async (const char *project_id,
                                           GAsyncReadyCallback callback,
                                           gpointer user_data);

/* (transfer full). NULL on error. */
NuvashaLauncherModrinthDetails *nuvashalauncher_modrinth_details_finish (GAsyncResult  *result,
                                                 GError       **error);

/* One project out of what /project answered. (transfer full) */
NuvashaLauncherModrinthDetails *nuvashalauncher_modrinth_details_from_json (const char *json,
                                                   gssize      length,
                                                   GError     **error);
NuvashaLauncherModrinthDetails *nuvashalauncher_modrinth_details_from_node (JsonNode   *root,
                                                                            GError     **error);

/* The versions of @project_id that run @minecraft_version and, for a
 * mod, @loader, newest first.
 *
 * @loader is NULL for the content that does not need one. A version
 * that does not fit is left out here rather than shown and refused
 * later.
 *
 * NUVASHALAUNCHER_MODRINTH_ERROR_NOT_FOUND when the project publishes nothing for
 * that Minecraft version and loader, which is what the page shows as
 * "No compatible version found for Minecraft <version> and <Loader>." */
NuvashaLauncherTaskScope *nuvashalauncher_modrinth_versions_async (const char *project_id,
                                           NuvashaLauncherContentType type,
                                           const char *minecraft_version,
                                           const char *loader,
                                           GAsyncReadyCallback callback,
                                           gpointer user_data);

/* (transfer full) the NuvashaLauncherCatalogVersion* of what fits, newest first.
 * NULL on error. */
NuvashaLauncherTaskScope *nuvashalauncher_modrinth_modpack_versions_async (
  const char *project_id, GAsyncReadyCallback callback, gpointer user_data);

GPtrArray *nuvashalauncher_modrinth_versions_finish (GAsyncResult  *result,
                                         GError       **error);

/* Returns G_IO_ERROR_NOT_SUPPORTED if the project belongs to another content type. */
NuvashaLauncherTaskScope *nuvashalauncher_modrinth_dependency_versions_async (
  const char *project_id, NuvashaLauncherContentType type, const char *minecraft_version,
  const char *loader, GAsyncReadyCallback callback, gpointer user_data);

/* One category Modrinth publishes for a project type.
 *
 * @name is the slug, and it is what a facet is built from, so it is sent
 * exactly as Modrinth wrote it. @header is the group Modrinth files the
 * category under ("features", "categories", "resolutions"), which is
 * what a popover lists the categories under; it may be NULL. */
typedef struct {
  char *name;
  char *header;
} NuvashaLauncherModrinthCategory;

void nuvashalauncher_modrinth_category_free (NuvashaLauncherModrinthCategory *category);

G_DEFINE_AUTOPTR_CLEANUP_FUNC (NuvashaLauncherModrinthCategory,
                               nuvashalauncher_modrinth_category_free)

/* What a user reads for @name: "colored-lighting" becomes "Colored
 * Lighting" and "512x+" stays "512x+", because a number with a sign is
 * not a phrase to be capitalised. (transfer full) */
char *nuvashalauncher_modrinth_category_label (const char *name);

/* What Modrinth calls a kind of project in the tags endpoint: "mod",
 * "resourcepack", "shader" or "modpack". (transfer full) */
char *nuvashalauncher_modrinth_project_type_for_content (NuvashaLauncherContentType type);

/* The categories Modrinth publishes for @project_type, which is what
 * the filter of a Browse page offers. They come from the tags projects
 * are tagged with, so the list is Modrinth's own and not one nuvashalauncher made
 * up.
 *
 * The whole tag list is fetched once and kept for as long as the process
 * runs: every page that opens afterwards is answered from that, so
 * opening a second instance does not ask Modrinth for the same 126 tags
 * again. A caller that waits while the fetch is in flight and cancels
 * stops waiting and is answered as cancelled; the fetch itself carries
 * on for the others. */
NuvashaLauncherTaskScope *nuvashalauncher_modrinth_categories_async (const char *project_type,
                                              GAsyncReadyCallback callback,
                                              gpointer user_data);

/* (transfer full) the NuvashaLauncherModrinthCategory*, sorted by name. NULL on
 * error. */
GPtrArray *nuvashalauncher_modrinth_categories_finish (GAsyncResult  *result,
                                           GError       **error);

/* The categories out of what the tags endpoint answered, the ones of
 * @project_type only, sorted by name. This is what the fetch above
 * parses, and what a test hands a fixture to. (transfer full) */
GPtrArray *nuvashalauncher_modrinth_categories_from_json (const char     *json,
                                              gssize          length,
                                              const char     *project_type,
                                              GError        **error);
GPtrArray *nuvashalauncher_modrinth_categories_from_node (JsonNode       *root,
                                                          const char     *project_type,
                                                          GError        **error);

/* The same, out of what /project/<id>/version answered: what fits, and
 * only that, newest first. (transfer full) */
GPtrArray *nuvashalauncher_modrinth_versions_from_json (const char  *json,
                                            gssize       length,
                                            NuvashaLauncherContentType    type,
                                            const char  *minecraft_version,
                                            const char  *loader,
                                            GError      **error);
GPtrArray *nuvashalauncher_modrinth_versions_from_node (JsonNode    *root,
                                                        NuvashaLauncherContentType type,
                                                        const char  *minecraft_version,
                                                        const char  *loader,
                                                        GError      **error);

/* One version out of one version object. NULL when the answer is not a
 * version with a file to install. What a hash lookup and an update check
 * both parse. */
NuvashaLauncherCatalogVersion *nuvashalauncher_modrinth_version_from_json (const char  *json,
                                                   gssize       length,
                                                   GError     **error);
NuvashaLauncherCatalogVersion *nuvashalauncher_modrinth_version_from_node (JsonNode    *root,
                                                                            GError     **error);

/* The one rule of compatibility, and the reason nothing incompatible is
 * ever listed.
 *
 * A mod runs on one Minecraft version and one loader. A resource pack
 * and a shader pack are loaded by the game itself, so the Minecraft
 * version is all that decides them. FALSE means the version must not be
 * offered for that instance. */
gboolean nuvashalauncher_modrinth_version_fits (NuvashaLauncherCatalogVersion *version,
                                    NuvashaLauncherContentType      type,
                                    const char         *minecraft_version,
                                    const char         *loader);

/* The words a user reads when a project publishes nothing that fits the
 * instance: "No compatible version found for Minecraft 1.20.1 and
 * Fabric." for a mod and the same without the loader for the other two.
 * (transfer full) */
char *nuvashalauncher_modrinth_no_compatible_message (NuvashaLauncherContentType type,
                                          const char    *minecraft_version,
                                          const char    *loader);

/* Which project, and which version, a file belongs to.
 *
 * NUVASHALAUNCHER_MODRINTH_ERROR_NOT_FOUND when Modrinth does not know the hash:
 * the file is not from Modrinth, or is not the exact file it
 * published, and nuvashalauncher says so rather than guessing. */
NuvashaLauncherTaskScope *nuvashalauncher_modrinth_version_by_hash_async (const char *sha1,
                                                   GAsyncReadyCallback callback,
                                                   gpointer user_data);

/* (transfer full). NULL on error. */
NuvashaLauncherCatalogVersion *nuvashalauncher_modrinth_version_by_hash_finish (GAsyncResult  *result,
                                                         GError       **error);

/* Parse a batch hash-update response object (hash -> version) from JSON.
 * (transfer full) GHashTable* mapping char* sha1 -> NuvashaLauncherCatalogVersion*. */
GHashTable *nuvashalauncher_modrinth_updates_from_json (const char  *json,
                                                        gssize       length,
                                                        GError     **error);

NuvashaLauncherTaskScope *nuvashalauncher_modrinth_channel_updates_async (
  NuvashaLauncherContentType type, GPtrArray *hashes, const char *minecraft_version,
  const char *loader, const char *channel, GAsyncReadyCallback callback, gpointer user_data);

/* (transfer full) GHashTable* mapping char* sha1 -> NuvashaLauncherCatalogVersion*.
 * NULL on error. */
GHashTable *nuvashalauncher_modrinth_updates_by_hashes_finish (GAsyncResult  *result,
                                                               GError       **error);

/* Batch version lookup using Modrinth's POST /v2/version_files endpoint for
 * @hashes (GPtrArray of const char* sha1 strings). */
NuvashaLauncherTaskScope *nuvashalauncher_modrinth_versions_by_hashes_async (
  GPtrArray           *hashes,
  GAsyncReadyCallback  callback,
  gpointer             user_data);

/* (transfer full) GHashTable* mapping char* sha1 -> NuvashaLauncherCatalogVersion*.
 * NULL on error. */
GHashTable *nuvashalauncher_modrinth_versions_by_hashes_finish (GAsyncResult  *result,
                                                                GError       **error);

/* Batch project details lookup using Modrinth's GET /v2/projects?ids=[...] endpoint
 * for @project_ids (GPtrArray of const char* IDs). */
NuvashaLauncherTaskScope *nuvashalauncher_modrinth_projects_by_ids_async (
  GPtrArray           *project_ids,
  GAsyncReadyCallback  callback,
  gpointer             user_data);

/* (transfer full) GHashTable* mapping char* project_id -> NuvashaLauncherModrinthDetails*.
 * NULL on error. */
GHashTable *nuvashalauncher_modrinth_projects_by_ids_finish (GAsyncResult  *result,
                                                              GError       **error);

/* ---------------------------------------------------------- *
 * What an install of a version needs
 * ---------------------------------------------------------- */

/* The dependencies of @version that an install still has to fetch: the
 * ones it requires and that @installed does not have yet, each one only
 * once. Embedded, optional and incompatible dependencies are not in the
 * result: the first is inside the file, the second is a choice and the
 * third is a conflict.
 *
 * @installed is a set of project ids (g_str_hash) and may be NULL,
 * which reads as "nothing is installed". @conflicts, when not NULL, is
 * filled with the dependencies @version says it does not run with, and
 * only for the projects that are in @installed.
 *
 * NUVASHALAUNCHER_MODRINTH_ERROR_PARSE when @version requires a dependency that
 * names no project, which is the one dependency that cannot be
 * fetched.
 *
 * (transfer full) the NuvashaLauncherCatalogDependency*. */
GPtrArray *nuvashalauncher_modrinth_resolve_install (NuvashaLauncherCatalogVersion *version,
                                         GHashTable        *installed,
                                         GPtrArray        **conflicts,
                                         GError           **error);

G_END_DECLS

#endif /* NUVASHALAUNCHER_MODRINTH_H */
