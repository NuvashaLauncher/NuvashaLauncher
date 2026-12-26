/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Shared content catalog data types used by content management, Modrinth, and
 * CurseForge without coupling providers to each other. */

#ifndef NUVASHALAUNCHER_CONTENT_CATALOG_H
#define NUVASHALAUNCHER_CONTENT_CATALOG_H

#include <gio/gio.h>

G_BEGIN_DECLS

/* ---------------------------------------------------------- *
 * The kinds of content
 * ---------------------------------------------------------- */

/* What a content page shows. Mods need a loader, the other content types only
 * need the Minecraft version. */
typedef enum {
  NUVASHALAUNCHER_CONTENT_MOD,
  NUVASHALAUNCHER_CONTENT_RESOURCE_PACK,
  NUVASHALAUNCHER_CONTENT_SHADER_PACK,
  NUVASHALAUNCHER_CONTENT_MODPACK,
  NUVASHALAUNCHER_CONTENT_DATAPACK,
} NuvashaLauncherContentType;

/* What Modrinth calls this kind of content in a facet: "mod", "resourcepack",
 * or "shader". Never NULL. */
const char *nuvashalauncher_content_type_to_string (NuvashaLauncherContentType type);

/* The folder of the instance this content goes in. Never NULL. */
const char *nuvashalauncher_content_type_folder (NuvashaLauncherContentType type);

/* TRUE for the kind that only runs on a mod loader. */
gboolean nuvashalauncher_content_type_needs_loader (NuvashaLauncherContentType type);

/* The file extension of this content: ".jar" for a mod, ".zip" for the
 * other two. Never NULL. */
const char *nuvashalauncher_content_type_extension (NuvashaLauncherContentType type);

/* The symbolic icon the instance page shows for this content. Never
 * NULL. */
const char *nuvashalauncher_content_type_icon (NuvashaLauncherContentType type);

/* ---------------------------------------------------------- *
 * Catalog project, file, dependency, and version models
 * ---------------------------------------------------------- */

typedef struct {
  char *project_id;  /* the id the provider addresses it by */
  char *slug;
  char *title;
  char *description;
  char *author;
  char *icon_url;
  guint64 downloads;
  guint64 followers;
  gboolean is_curseforge;

  /* What the /search answer also said: every Minecraft version the
   * project lists itself for, and what it tags itself with. */
  GPtrArray *versions;
  GPtrArray *categories;
} NuvashaLauncherModrinthProject;

void nuvashalauncher_modrinth_project_free (NuvashaLauncherModrinthProject *project);

G_DEFINE_AUTOPTR_CLEANUP_FUNC (NuvashaLauncherModrinthProject, nuvashalauncher_modrinth_project_free)

/* A copy of @project, so that a list of rows can own its own of what it
 * shows. (transfer full) */
NuvashaLauncherModrinthProject *nuvashalauncher_modrinth_project_copy (NuvashaLauncherModrinthProject *project);

typedef struct {
  char *filename;
  char *url;
  char *sha1;
  char *sha512;
  goffset size;
  gboolean primary;
} NuvashaLauncherModrinthFile;

void nuvashalauncher_modrinth_file_free (NuvashaLauncherModrinthFile *file);

G_DEFINE_AUTOPTR_CLEANUP_FUNC (NuvashaLauncherModrinthFile, nuvashalauncher_modrinth_file_free)

/* What a version depends on, as published by the provider. */
typedef enum {
  NUVASHALAUNCHER_DEPENDENCY_REQUIRED,      /* the version does not run without it */
  NUVASHALAUNCHER_DEPENDENCY_OPTIONAL,      /* it runs better with it */
  NUVASHALAUNCHER_DEPENDENCY_EMBEDDED,      /* already inside this file */
  NUVASHALAUNCHER_DEPENDENCY_INCOMPATIBLE   /* it does not run with this */
} NuvashaLauncherModrinthDependencyType;

const char *nuvashalauncher_modrinth_dependency_to_string (NuvashaLauncherModrinthDependencyType type);

typedef struct {
  NuvashaLauncherModrinthDependencyType type;
  char *project_id;  /* NULL: only a file name was given */
  char *version_id;  /* NULL: any version of the project will do */
  char *file_name;   /* NULL: the primary file of the project */
} NuvashaLauncherModrinthDependency;

void nuvashalauncher_modrinth_dependency_free (NuvashaLauncherModrinthDependency *dependency);

G_DEFINE_AUTOPTR_CLEANUP_FUNC (NuvashaLauncherModrinthDependency,
                               nuvashalauncher_modrinth_dependency_free)

/* A copy of @dependency, so that a caller can hold it without keeping
 * the version it came from alive. (transfer full) */
NuvashaLauncherModrinthDependency *nuvashalauncher_modrinth_dependency_copy (
    NuvashaLauncherModrinthDependency *dependency);

/* One published version of a project: the files it is made of and what
 * it needs beside them. */
typedef struct {
  char *version_id;
  char *project_id;
  char *name;
  char *version_number;
  char *version_type;
  char *changelog;
  char *date_published;
  gint64 published_usec;
  gboolean has_published_usec;
  guint64 downloads;
  gboolean is_curseforge;
  GPtrArray *game_versions;  /* const char* */
  GPtrArray *loaders;        /* const char* */
  GPtrArray *files;          /* NuvashaLauncherModrinthFile* */
  GPtrArray *dependencies;   /* NuvashaLauncherModrinthDependency* */
} NuvashaLauncherModrinthVersion;

void nuvashalauncher_modrinth_version_free (NuvashaLauncherModrinthVersion *version);

G_DEFINE_AUTOPTR_CLEANUP_FUNC (NuvashaLauncherModrinthVersion, nuvashalauncher_modrinth_version_free)

/* A copy of @version, so that something can be kept after the list it
 * was read from is gone. (transfer full) */
NuvashaLauncherModrinthVersion *nuvashalauncher_modrinth_version_copy (NuvashaLauncherModrinthVersion *version);

/* The file an install writes: the primary one, or the first when the
 * version marks none as primary. NULL when the version holds no file.
 * Borrowed from @version. */
NuvashaLauncherModrinthFile *nuvashalauncher_modrinth_version_primary_file (NuvashaLauncherModrinthVersion *version);

/* TRUE when @version carries a file whose sha1 is @sha1: the update
 * endpoint answers with the newest version that fits, and that version
 * can be the one already installed. */
gboolean nuvashalauncher_modrinth_version_has_hash (const NuvashaLauncherModrinthVersion *version,
                                                    const char                           *sha1);

G_END_DECLS

#endif /* NUVASHALAUNCHER_CONTENT_CATALOG_H */
