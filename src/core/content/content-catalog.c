/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Shared content catalog types and helpers used by content management,
 * Modrinth, and CurseForge. */

#include "content-catalog.h"

/* ---------------------------------------------------------- *
 * The kinds of content
 * ---------------------------------------------------------- */

const char *
nuvashalauncher_content_type_to_string (NuvashaLauncherContentType type)
{
  switch (type)
    {
    case NUVASHALAUNCHER_CONTENT_RESOURCE_PACK:
      return "resourcepack";
    case NUVASHALAUNCHER_CONTENT_SHADER_PACK:
      return "shader";
    case NUVASHALAUNCHER_CONTENT_MODPACK:
      return "modpack";
    case NUVASHALAUNCHER_CONTENT_DATAPACK:
      return "datapack";
    case NUVASHALAUNCHER_CONTENT_MOD:
    default:
      return "mod";
    }
}

const char *
nuvashalauncher_content_type_folder (NuvashaLauncherContentType type)
{
  switch (type)
    {
    case NUVASHALAUNCHER_CONTENT_RESOURCE_PACK:
      return "resourcepacks";
    case NUVASHALAUNCHER_CONTENT_SHADER_PACK:
      return "shaderpacks";
    case NUVASHALAUNCHER_CONTENT_DATAPACK:
      return "datapacks";
    case NUVASHALAUNCHER_CONTENT_MOD:
    default:
      return "mods";
    }
}

gboolean
nuvashalauncher_content_type_needs_loader (NuvashaLauncherContentType type)
{
  return type == NUVASHALAUNCHER_CONTENT_MOD;
}

const char *
nuvashalauncher_content_type_extension (NuvashaLauncherContentType type)
{
  if (type == NUVASHALAUNCHER_CONTENT_MODPACK)
    return ".mrpack";
  return nuvashalauncher_content_type_needs_loader (type) ? ".jar" : ".zip";
}

const char *
nuvashalauncher_content_type_icon (NuvashaLauncherContentType type)
{
  switch (type)
    {
    case NUVASHALAUNCHER_CONTENT_RESOURCE_PACK:
      return "image-x-generic-symbolic";
    case NUVASHALAUNCHER_CONTENT_SHADER_PACK:
      return "applications-graphics-symbolic";
    case NUVASHALAUNCHER_CONTENT_MOD:
    default:
      return "package-x-generic-symbolic";
    }
}

/* ---------------------------------------------------------- *
 * Projects, files, dependencies, and versions
 * ---------------------------------------------------------- */

char *
nuvashalauncher_catalog_project_url (NuvashaLauncherCatalogProvider provider,
                                     const char *project_id)
{
  if (project_id == NULL || *project_id == '\0')
    return NULL;

  g_autofree char *escaped = g_uri_escape_string (project_id, NULL, FALSE);
  if (provider == NUVASHALAUNCHER_PROVIDER_CURSEFORGE)
    return g_strconcat ("https://www.curseforge.com/projects/", escaped, NULL);
  return g_strconcat ("https://modrinth.com/project/", escaped, NULL);
}

void
nuvashalauncher_catalog_project_free (NuvashaLauncherCatalogProject *project)
{
  if (project == NULL)
    return;

  g_free (project->project_id);
  g_free (project->slug);
  g_free (project->title);
  g_free (project->description);
  g_free (project->author);
  g_free (project->icon_url);
  g_clear_pointer (&project->versions, g_ptr_array_unref);
  g_clear_pointer (&project->categories, g_ptr_array_unref);
  g_free (project);
}

NuvashaLauncherCatalogProject *
nuvashalauncher_catalog_project_copy (NuvashaLauncherCatalogProject *project)
{
  NuvashaLauncherCatalogProject *copy = NULL;

  if (project == NULL)
    return NULL;

  copy = g_new0 (NuvashaLauncherCatalogProject, 1);
  copy->project_id = g_strdup (project->project_id);
  copy->slug = g_strdup (project->slug);
  copy->title = g_strdup (project->title);
  copy->description = g_strdup (project->description);
  copy->author = g_strdup (project->author);
  copy->icon_url = g_strdup (project->icon_url);
  copy->downloads = project->downloads;
  copy->followers = project->followers;
  copy->provider = project->provider;

  copy->versions = g_ptr_array_new_with_free_func (g_free);

  if (project->versions != NULL)
    {
      for (guint i = 0; i < project->versions->len; i++)
        g_ptr_array_add (
            copy->versions,
            g_strdup (g_ptr_array_index (project->versions, i)));
    }

  copy->categories = g_ptr_array_new_with_free_func (g_free);

  if (project->categories != NULL)
    {
      for (guint i = 0; i < project->categories->len; i++)
        g_ptr_array_add (
            copy->categories,
            g_strdup (g_ptr_array_index (project->categories, i)));
    }

  return copy;
}

const char *
nuvashalauncher_catalog_dependency_to_string (NuvashaLauncherCatalogDependencyType type)
{
  switch (type)
    {
    case NUVASHALAUNCHER_DEPENDENCY_OPTIONAL:
      return "optional";
    case NUVASHALAUNCHER_DEPENDENCY_EMBEDDED:
      return "embedded";
    case NUVASHALAUNCHER_DEPENDENCY_INCOMPATIBLE:
      return "incompatible";
    case NUVASHALAUNCHER_DEPENDENCY_REQUIRED:
    default:
      return "required";
    }
}

void
nuvashalauncher_catalog_file_free (NuvashaLauncherCatalogFile *file)
{
  if (file == NULL)
    return;

  g_free (file->filename);
  g_free (file->url);
  g_free (file->sha1);
  g_free (file->sha512);
  g_free (file);
}

void
nuvashalauncher_catalog_dependency_free (NuvashaLauncherCatalogDependency *dependency)
{
  if (dependency == NULL)
    return;

  g_free (dependency->project_id);
  g_free (dependency->version_id);
  g_free (dependency->file_name);
  g_free (dependency);
}

NuvashaLauncherCatalogDependency *
nuvashalauncher_catalog_dependency_copy (NuvashaLauncherCatalogDependency *dependency)
{
  NuvashaLauncherCatalogDependency *copy = NULL;

  if (dependency == NULL)
    return NULL;

  copy = g_new0 (NuvashaLauncherCatalogDependency, 1);
  copy->type = dependency->type;
  copy->project_id = g_strdup (dependency->project_id);
  copy->version_id = g_strdup (dependency->version_id);
  copy->file_name = g_strdup (dependency->file_name);

  return copy;
}

void
nuvashalauncher_catalog_version_free (NuvashaLauncherCatalogVersion *version)
{
  if (version == NULL)
    return;

  g_free (version->version_id);
  g_free (version->project_id);
  g_free (version->name);
  g_free (version->version_number);
  g_free (version->version_type);
  g_free (version->changelog);
  g_free (version->date_published);
  g_clear_pointer (&version->game_versions, g_ptr_array_unref);
  g_clear_pointer (&version->loaders, g_ptr_array_unref);
  g_clear_pointer (&version->files, g_ptr_array_unref);
  g_clear_pointer (&version->dependencies, g_ptr_array_unref);
  g_free (version);
}

NuvashaLauncherCatalogVersion *
nuvashalauncher_catalog_version_copy (NuvashaLauncherCatalogVersion *version)
{
  NuvashaLauncherCatalogVersion *copy = NULL;

  if (version == NULL)
    return NULL;

  copy = g_new0 (NuvashaLauncherCatalogVersion, 1);
  copy->version_id = g_strdup (version->version_id);
  copy->project_id = g_strdup (version->project_id);
  copy->name = g_strdup (version->name);
  copy->version_number = g_strdup (version->version_number);
  copy->version_type = g_strdup (version->version_type);
  copy->changelog = g_strdup (version->changelog);
  copy->date_published = g_strdup (version->date_published);
  copy->published_usec = version->published_usec;
  copy->has_published_usec = version->has_published_usec;
  copy->downloads = version->downloads;
  copy->provider = version->provider;
  copy->game_versions = g_ptr_array_new_with_free_func (g_free);
  copy->loaders = g_ptr_array_new_with_free_func (g_free);
  copy->files = g_ptr_array_new_with_free_func (
      (GDestroyNotify) nuvashalauncher_catalog_file_free);
  copy->dependencies = g_ptr_array_new_with_free_func (
      (GDestroyNotify) nuvashalauncher_catalog_dependency_free);

  for (guint i = 0; i < version->game_versions->len; i++)
    g_ptr_array_add (copy->game_versions,
                     g_strdup (g_ptr_array_index (version->game_versions, i)));

  for (guint i = 0; i < version->loaders->len; i++)
    g_ptr_array_add (copy->loaders,
                     g_strdup (g_ptr_array_index (version->loaders, i)));

  for (guint i = 0; i < version->files->len; i++)
    {
      NuvashaLauncherCatalogFile *file = g_ptr_array_index (version->files, i);
      NuvashaLauncherCatalogFile *file_copy = g_new0 (NuvashaLauncherCatalogFile, 1);

      file_copy->filename = g_strdup (file->filename);
      file_copy->url = g_strdup (file->url);
      file_copy->sha1 = g_strdup (file->sha1);
      file_copy->sha512 = g_strdup (file->sha512);
      file_copy->size = file->size;
      file_copy->primary = file->primary;
      g_ptr_array_add (copy->files, file_copy);
    }

  for (guint i = 0; i < version->dependencies->len; i++)
    g_ptr_array_add (
        copy->dependencies,
        nuvashalauncher_catalog_dependency_copy (
            g_ptr_array_index (version->dependencies, i)));

  return copy;
}

NuvashaLauncherCatalogFile *
nuvashalauncher_catalog_version_primary_file (NuvashaLauncherCatalogVersion *version)
{
  NuvashaLauncherCatalogFile *first = NULL;

  if (version == NULL || version->files == NULL)
    return NULL;

  for (guint i = 0; i < version->files->len; i++)
    {
      NuvashaLauncherCatalogFile *file = g_ptr_array_index (version->files, i);

      if (first == NULL)
        first = file;

      if (file->primary)
        return file;
    }

  return first;
}

gboolean
nuvashalauncher_catalog_version_has_hash (const NuvashaLauncherCatalogVersion *version,
                                           const char                           *sha1)
{
  g_return_val_if_fail (version != NULL, FALSE);

  if (sha1 == NULL || *sha1 == '\0' || version->files == NULL)
    return FALSE;

  for (guint i = 0; i < version->files->len; i++)
    {
      const NuvashaLauncherCatalogFile *file = g_ptr_array_index (version->files, i);

      if (file->sha1 != NULL && g_ascii_strcasecmp (file->sha1, sha1) == 0)
        return TRUE;
    }

  return FALSE;
}
