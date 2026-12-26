/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* CurseForge Core API v1 JSON parsing, compatibility filtering, and HTML sanitization. */

#include "curseforge.h"

#include <stdlib.h>
#include <string.h>

GQuark
nuvashalauncher_curseforge_error_quark (void)
{
  return g_quark_from_static_string ("nuvashalauncher-curseforge-error");
}

guint
nuvashalauncher_curseforge_class_id_for_type (NuvashaLauncherContentType type)
{
  switch (type)
    {
    case NUVASHALAUNCHER_CONTENT_MOD:           return 6;
    case NUVASHALAUNCHER_CONTENT_RESOURCE_PACK: return 12;
    case NUVASHALAUNCHER_CONTENT_SHADER_PACK:   return 6552;
    case NUVASHALAUNCHER_CONTENT_MODPACK:       return 4471;
    case NUVASHALAUNCHER_CONTENT_DATAPACK:      return 6945;
    default:                                    return 6;
    }
}

const char *
nuvashalauncher_curseforge_folder_for_class_id (guint class_id)
{
  switch (class_id)
    {
    case 12:   return "resourcepacks";
    case 6552: return "shaderpacks";
    case 6945: return "datapacks";
    default:   return "mods";
    }
}

NuvashaLauncherContentType
nuvashalauncher_curseforge_content_type_for_class_id (guint class_id)
{
  switch (class_id)
    {
    case 12:   return NUVASHALAUNCHER_CONTENT_RESOURCE_PACK;
    case 6552: return NUVASHALAUNCHER_CONTENT_SHADER_PACK;
    case 6945: return NUVASHALAUNCHER_CONTENT_DATAPACK;
    default:   return NUVASHALAUNCHER_CONTENT_MOD;
    }
}

guint
nuvashalauncher_curseforge_loader_type_from_string (const char *loader)
{
  if (loader == NULL)
    return 0;
  if (g_ascii_strcasecmp (loader, "forge") == 0)
    return 1;
  if (g_ascii_strcasecmp (loader, "fabric") == 0)
    return 4;
  if (g_ascii_strcasecmp (loader, "quilt") == 0)
    return 5;
  if (g_ascii_strcasecmp (loader, "neoforge") == 0)
    return 6;
  return 0;
}

gboolean
nuvashalauncher_curseforge_mc_version_is_legacy (const char *mc_version)
{
  if (mc_version == NULL || mc_version[0] == '\0')
    return FALSE;

  /* Parse "1.<minor>" (e.g. "1.12.2" -> minor=12 < 14 -> legacy). */
  if (!g_str_has_prefix (mc_version, "1."))
    return FALSE;

  char *end = NULL;
  long minor = strtol (mc_version + 2, &end, 10);
  if (end == mc_version + 2)
    return FALSE;

  return minor < 14;
}

void
nuvashalauncher_curseforge_category_free (NuvashaLauncherCurseforgeCategory *cat)
{
  if (cat == NULL)
    return;
  g_free (cat->name);
  g_free (cat->slug);
  g_free (cat);
}

void
nuvashalauncher_curseforge_file_free (NuvashaLauncherCurseforgeFile *file)
{
  if (file == NULL)
    return;
  g_free (file->display_name);
  g_free (file->file_name);
  g_free (file->download_url);
  g_free (file->sha1);
  g_free (file->date_published);
  g_clear_pointer (&file->game_versions, g_ptr_array_unref);
  g_clear_pointer (&file->dependencies, g_ptr_array_unref);
  g_free (file);
}

void
nuvashalauncher_curseforge_project_free (NuvashaLauncherCurseforgeProject *project)
{
  if (project == NULL)
    return;
  g_free (project->slug);
  g_free (project->name);
  g_free (project->summary);
  g_free (project->author);
  g_free (project->icon_url);
  g_free (project->website_url);
  g_free (project->source_url);
  g_free (project->issues_url);
  g_free (project->wiki_url);
  g_clear_pointer (&project->categories, g_ptr_array_unref);
  g_free (project);
}

NuvashaLauncherCatalogProject *
nuvashalauncher_curseforge_project_to_modrinth (const NuvashaLauncherCurseforgeProject *project)
{
  g_return_val_if_fail (project != NULL, NULL);

  NuvashaLauncherCatalogProject *out = g_new0 (NuvashaLauncherCatalogProject, 1);
  out->project_id = g_strdup_printf ("%u", project->mod_id);
  out->slug = g_strdup (project->slug);
  out->title = g_strdup (project->name);
  out->description = g_strdup (project->summary);
  out->author = g_strdup (project->author);
  out->icon_url = g_strdup (project->icon_url);
  out->downloads = project->downloads;
  out->followers = 0;
  out->provider = NUVASHALAUNCHER_PROVIDER_CURSEFORGE;
  out->versions = g_ptr_array_new_with_free_func (g_free);
  out->categories = g_ptr_array_new_with_free_func (g_free);

  if (project->categories != NULL)
    {
      for (guint i = 0; i < project->categories->len; i++)
        g_ptr_array_add (out->categories, g_strdup (g_ptr_array_index (project->categories, i)));
    }

  return out;
}

NuvashaLauncherCatalogVersion *
nuvashalauncher_curseforge_file_to_modrinth_version (const NuvashaLauncherCurseforgeFile *file)
{
  g_return_val_if_fail (file != NULL, NULL);

  NuvashaLauncherCatalogVersion *v = g_new0 (NuvashaLauncherCatalogVersion, 1);
  v->version_id = g_strdup_printf ("%u", file->file_id);
  v->project_id = g_strdup_printf ("%u", file->mod_id);
  v->name = g_strdup (file->display_name != NULL ? file->display_name : file->file_name);
  v->version_number = NULL;
  v->version_type = g_strdup (file->release_type == 1 ? "release"
                            : file->release_type == 2 ? "beta"
                                                      : "alpha");
  v->date_published = g_strdup (file->date_published);
  v->published_usec = file->published_usec;
  v->has_published_usec = file->has_published_usec;
  v->downloads = file->downloads;
  v->provider = NUVASHALAUNCHER_PROVIDER_CURSEFORGE;
  v->game_versions = g_ptr_array_new_with_free_func (g_free);
  v->loaders = g_ptr_array_new_with_free_func (g_free);
  v->files = g_ptr_array_new_with_free_func (
    (GDestroyNotify) nuvashalauncher_catalog_file_free);
  v->dependencies = g_ptr_array_new_with_free_func (
    (GDestroyNotify) nuvashalauncher_catalog_dependency_free);

  if (file->game_versions != NULL)
    {
      for (guint i = 0; i < file->game_versions->len; i++)
        {
          const char *gv = g_ptr_array_index (file->game_versions, i);
          if (gv == NULL || gv[0] == '\0')
            continue;
          if (g_ascii_strcasecmp (gv, "Client") == 0 ||
              g_ascii_strcasecmp (gv, "Server") == 0)
            continue;
          if (g_ascii_strcasecmp (gv, "Forge") == 0 ||
              g_ascii_strcasecmp (gv, "Fabric") == 0 ||
              g_ascii_strcasecmp (gv, "Quilt") == 0 ||
              g_ascii_strcasecmp (gv, "NeoForge") == 0 ||
              g_ascii_strcasecmp (gv, "LiteLoader") == 0 ||
              g_ascii_strcasecmp (gv, "Rift") == 0 ||
              g_ascii_strcasecmp (gv, "Cauldron") == 0)
            g_ptr_array_add (v->loaders, g_ascii_strdown (gv, -1));
          else
            g_ptr_array_add (v->game_versions, g_strdup (gv));
        }
    }

  NuvashaLauncherCatalogFile *mf = g_new0 (NuvashaLauncherCatalogFile, 1);
  mf->filename = g_strdup (file->file_name);
  mf->url = g_strdup (file->download_url); /* NULL when blocked by author */
  mf->sha1 = g_strdup (file->sha1);
  mf->size = file->file_length;
  mf->primary = TRUE;
  g_ptr_array_add (v->files, mf);

  if (file->dependencies != NULL)
    {
      for (guint i = 0; i < file->dependencies->len; i++)
        {
          NuvashaLauncherCurseforgeDependency *d = g_ptr_array_index (file->dependencies, i);
          NuvashaLauncherCatalogDependency *md = g_new0 (NuvashaLauncherCatalogDependency, 1);
          md->project_id = g_strdup_printf ("%u", d->mod_id);
          md->type = d->relation_type == 3 ? NUVASHALAUNCHER_DEPENDENCY_REQUIRED
                   : d->relation_type == 2 ? NUVASHALAUNCHER_DEPENDENCY_OPTIONAL
                   : d->relation_type == 5 ? NUVASHALAUNCHER_DEPENDENCY_INCOMPATIBLE
                                           : NUVASHALAUNCHER_DEPENDENCY_EMBEDDED;
          g_ptr_array_add (v->dependencies, md);
        }
    }

  return v;
}

void
nuvashalauncher_curseforge_search_result_free (NuvashaLauncherCurseforgeSearchResult *res)
{
  if (res == NULL)
    return;
  g_clear_pointer (&res->projects, g_ptr_array_unref);
  g_free (res);
}

void
nuvashalauncher_curseforge_fingerprint_match_free (NuvashaLauncherCurseforgeFingerprintMatch *m)
{
  if (m == NULL)
    return;
  g_clear_pointer (&m->file, nuvashalauncher_curseforge_file_free);
  g_free (m);
}

static const char *
opt_str (JsonObject *obj, const char *member)
{
  if (obj == NULL || !json_object_has_member (obj, member))
    return NULL;
  JsonNode *n = json_object_get_member (obj, member);
  if (n == NULL || !JSON_NODE_HOLDS_VALUE (n) || json_node_get_value_type (n) != G_TYPE_STRING)
    return NULL;
  const char *s = json_node_get_string (n);
  return (s != NULL && s[0] != '\0') ? s : NULL;
}

static gint64
opt_int (JsonObject *obj, const char *member, gint64 fallback)
{
  if (obj == NULL || !json_object_has_member (obj, member))
    return fallback;
  JsonNode *n = json_object_get_member (obj, member);
  if (n == NULL || !JSON_NODE_HOLDS_VALUE (n))
    return fallback;
  GType t = json_node_get_value_type (n);
  if (t == G_TYPE_INT64)
    return json_node_get_int (n);
  if (t == G_TYPE_DOUBLE)
    return (gint64) json_node_get_double (n);
  return fallback;
}

static NuvashaLauncherCurseforgeProject *
parse_project_object (JsonObject *obj)
{
  gint64 id = opt_int (obj, "id", 0);
  if (id <= 0)
    return NULL;

  NuvashaLauncherCurseforgeProject *p = g_new0 (NuvashaLauncherCurseforgeProject, 1);
  p->mod_id = (guint) id;
  p->class_id = (guint) MAX (0, opt_int (obj, "classId", 0));
  p->slug = g_strdup (opt_str (obj, "slug"));
  p->name = g_strdup (opt_str (obj, "name"));
  p->summary = g_strdup (opt_str (obj, "summary"));
  p->downloads = (guint64) MAX (0, opt_int (obj, "downloadCount", 0));
  p->categories = g_ptr_array_new_with_free_func (g_free);

  if (json_object_has_member (obj, "authors"))
    {
      JsonNode *an = json_object_get_member (obj, "authors");
      if (an != NULL && JSON_NODE_HOLDS_ARRAY (an))
        {
          JsonArray *aa = json_node_get_array (an);
          if (json_array_get_length (aa) > 0)
            {
              JsonNode *first = json_array_get_element (aa, 0);
              if (first != NULL && JSON_NODE_HOLDS_OBJECT (first))
                p->author = g_strdup (opt_str (json_node_get_object (first), "name"));
            }
        }
    }

  if (json_object_has_member (obj, "logo"))
    {
      JsonNode *ln = json_object_get_member (obj, "logo");
      if (ln != NULL && JSON_NODE_HOLDS_OBJECT (ln))
        {
          JsonObject *logo = json_node_get_object (ln);
          const char *thumb = opt_str (logo, "thumbnailUrl");
          p->icon_url = g_strdup (thumb != NULL ? thumb : opt_str (logo, "url"));
        }
    }

  if (json_object_has_member (obj, "links"))
    {
      JsonNode *ln = json_object_get_member (obj, "links");
      if (ln != NULL && JSON_NODE_HOLDS_OBJECT (ln))
        {
          JsonObject *lo = json_node_get_object (ln);
          p->website_url = g_strdup (opt_str (lo, "websiteUrl"));
          p->source_url = g_strdup (opt_str (lo, "sourceUrl"));
          p->issues_url = g_strdup (opt_str (lo, "issuesUrl"));
          p->wiki_url = g_strdup (opt_str (lo, "wikiUrl"));
        }
    }

  if (json_object_has_member (obj, "categories"))
    {
      JsonNode *cn = json_object_get_member (obj, "categories");
      if (cn != NULL && JSON_NODE_HOLDS_ARRAY (cn))
        {
          JsonArray *ca = json_node_get_array (cn);
          for (guint i = 0; i < json_array_get_length (ca); i++)
            {
              JsonNode *elem = json_array_get_element (ca, i);
              if (elem != NULL && JSON_NODE_HOLDS_OBJECT (elem))
                {
                  const char *cname = opt_str (json_node_get_object (elem), "name");
                  if (cname != NULL)
                    g_ptr_array_add (p->categories, g_strdup (cname));
                }
            }
        }
    }

  return p;
}

static gboolean
cf_filename_is_safe (const char *name)
{
  if (name == NULL || name[0] == '\0')
    return FALSE;
  if (g_str_equal (name, ".") || g_str_equal (name, ".."))
    return FALSE;
  for (const unsigned char *p = (const unsigned char *) name; *p != '\0'; p++)
    {
      if (*p < 0x20 || *p == 0x7f || *p == '/' || *p == '\\')
        return FALSE;
    }
  return TRUE;
}

static NuvashaLauncherCurseforgeFile *
parse_file_object (JsonObject *obj)
{
  gint64 id = opt_int (obj, "id", 0);
  if (id <= 0)
    return NULL;

  const char *raw_name = opt_str (obj, "fileName");
  if (!cf_filename_is_safe (raw_name))
    return NULL;

  NuvashaLauncherCurseforgeFile *f = g_new0 (NuvashaLauncherCurseforgeFile, 1);
  f->file_id = (guint) id;
  f->mod_id = (guint) MAX (0, opt_int (obj, "modId", 0));
  f->display_name = g_strdup (opt_str (obj, "displayName"));
  f->file_name = g_strdup (raw_name);
  f->download_url = g_strdup (opt_str (obj, "downloadUrl")); /* NULL when blocked */
  f->date_published = g_strdup (opt_str (obj, "fileDate"));
  if (f->date_published != NULL && f->date_published[0] != '\0')
    {
      g_autoptr (GDateTime) dt = g_date_time_new_from_iso8601 (f->date_published, NULL);
      if (dt != NULL)
        {
          f->published_usec = g_date_time_to_unix_usec (dt);
          f->has_published_usec = TRUE;
        }
    }
  f->downloads = (guint64) MAX (0, opt_int (obj, "downloadCount", 0));
  f->file_length = (guint64) MAX (0, opt_int (obj, "fileLength", 0));
  f->murmur2 = (guint32) MAX (0, opt_int (obj, "fileFingerprint", 0));
  f->release_type = (guint) MAX (1, opt_int (obj, "releaseType", 1));
  f->game_versions = g_ptr_array_new_with_free_func (g_free);
  f->dependencies = g_ptr_array_new_with_free_func (g_free);

  if (json_object_has_member (obj, "hashes"))
    {
      JsonNode *hn = json_object_get_member (obj, "hashes");
      if (hn != NULL && JSON_NODE_HOLDS_ARRAY (hn))
        {
          JsonArray *ha = json_node_get_array (hn);
          for (guint i = 0; i < json_array_get_length (ha); i++)
            {
              JsonNode *elem = json_array_get_element (ha, i);
              if (elem != NULL && JSON_NODE_HOLDS_OBJECT (elem))
                {
                  JsonObject *ho = json_node_get_object (elem);
                  if (opt_int (ho, "algo", 0) == 1) /* SHA-1 */
                    {
                      g_free (f->sha1);
                      f->sha1 = g_strdup (opt_str (ho, "value"));
                    }
                }
            }
        }
    }

  if (json_object_has_member (obj, "gameVersions"))
    {
      JsonNode *gn = json_object_get_member (obj, "gameVersions");
      if (gn != NULL && JSON_NODE_HOLDS_ARRAY (gn))
        {
          JsonArray *ga = json_node_get_array (gn);
          for (guint i = 0; i < json_array_get_length (ga); i++)
            {
              JsonNode *elem = json_array_get_element (ga, i);
              if (elem != NULL && JSON_NODE_HOLDS_VALUE (elem) &&
                  json_node_get_value_type (elem) == G_TYPE_STRING)
                {
                  const char *gv = json_node_get_string (elem);
                  if (gv != NULL && gv[0] != '\0')
                    g_ptr_array_add (f->game_versions, g_strdup (gv));
                }
            }
        }
    }

  if (json_object_has_member (obj, "dependencies"))
    {
      JsonNode *dn = json_object_get_member (obj, "dependencies");
      if (dn != NULL && JSON_NODE_HOLDS_ARRAY (dn))
        {
          JsonArray *da = json_node_get_array (dn);
          for (guint i = 0; i < json_array_get_length (da); i++)
            {
              JsonNode *elem = json_array_get_element (da, i);
              if (elem != NULL && JSON_NODE_HOLDS_OBJECT (elem))
                {
                  JsonObject *dep_obj = json_node_get_object (elem);
                  gint64 dep_mod = opt_int (dep_obj, "modId", 0);
                  gint64 rel = opt_int (dep_obj, "relationType", 0);
                  if (dep_mod > 0 && rel > 0)
                    {
                      NuvashaLauncherCurseforgeDependency *dep =
                        g_new0 (NuvashaLauncherCurseforgeDependency, 1);
                      dep->mod_id = (guint) dep_mod;
                      dep->relation_type = (guint) rel;
                      g_ptr_array_add (f->dependencies, dep);
                    }
                }
            }
        }
    }

  return f;
}

static gboolean
is_known_loader_tag (const char *tag)
{
  return g_ascii_strcasecmp (tag, "Forge") == 0 ||
         g_ascii_strcasecmp (tag, "Fabric") == 0 ||
         g_ascii_strcasecmp (tag, "Quilt") == 0 ||
         g_ascii_strcasecmp (tag, "NeoForge") == 0 ||
         g_ascii_strcasecmp (tag, "Rift") == 0 ||
         g_ascii_strcasecmp (tag, "LiteLoader") == 0 ||
         g_ascii_strcasecmp (tag, "Cauldron") == 0;
}

/* Matches CurseForge file compatibility, including PrismLauncher's < 1.14
 * Forge rule: accept files that have the MC version and either tag "Forge"
 * or carry no loader tag at all. */
static gboolean
file_matches_mc_and_loader (const NuvashaLauncherCurseforgeFile *file,
                            const char                          *mc_version,
                            const char                          *loader)
{
  if (mc_version != NULL && mc_version[0] != '\0')
    {
      gboolean has_mc = FALSE;
      for (guint i = 0; i < file->game_versions->len; i++)
        {
          if (g_strcmp0 (g_ptr_array_index (file->game_versions, i), mc_version) == 0)
            {
              has_mc = TRUE;
              break;
            }
        }
      if (!has_mc)
        return FALSE;
    }

  if (loader == NULL || loader[0] == '\0' || g_ascii_strcasecmp (loader, "custom") == 0)
    return TRUE;

  gboolean has_matching_loader = FALSE;
  gboolean has_any_loader = FALSE;

  gboolean quilt_accepts_fabric = (g_ascii_strcasecmp (loader, "quilt") == 0);
  gboolean neoforge_1201_accepts_forge =
    (g_ascii_strcasecmp (loader, "neoforge") == 0 &&
     g_strcmp0 (mc_version, "1.20.1") == 0);

  for (guint i = 0; i < file->game_versions->len; i++)
    {
      const char *tag = g_ptr_array_index (file->game_versions, i);
      if (is_known_loader_tag (tag))
        {
          has_any_loader = TRUE;
          if (g_ascii_strcasecmp (tag, loader) == 0 ||
              (quilt_accepts_fabric && g_ascii_strcasecmp (tag, "Fabric") == 0) ||
              (neoforge_1201_accepts_forge && g_ascii_strcasecmp (tag, "Forge") == 0))
            has_matching_loader = TRUE;
        }
    }

  if (has_matching_loader)
    return TRUE;

  /* On legacy Minecraft (< 1.14), Forge files frequently lack a "Forge" tag. */
  if (g_ascii_strcasecmp (loader, "forge") == 0 &&
      nuvashalauncher_curseforge_mc_version_is_legacy (mc_version) &&
      !has_any_loader)
    return TRUE;

  return FALSE;
}

NuvashaLauncherCurseforgeSearchResult *
nuvashalauncher_curseforge_parse_search (const char *json, gssize length, GError **error)
{
  g_return_val_if_fail (json != NULL, NULL);
  g_return_val_if_fail (error == NULL || *error == NULL, NULL);

  g_autoptr (JsonParser) parser = json_parser_new ();
  if (!json_parser_load_from_data (parser, json, length, error))
    return NULL;

  JsonNode *root = json_parser_get_root (parser);
  if (root == NULL || !JSON_NODE_HOLDS_OBJECT (root))
    {
      g_set_error_literal (error, NUVASHALAUNCHER_CURSEFORGE_ERROR,
                           NUVASHALAUNCHER_CURSEFORGE_ERROR_PARSE,
                           "CurseForge search response must be a JSON object");
      return NULL;
    }

  JsonObject *obj = json_node_get_object (root);
  g_autoptr (NuvashaLauncherCurseforgeSearchResult) res =
    g_new0 (NuvashaLauncherCurseforgeSearchResult, 1);
  res->projects = g_ptr_array_new_with_free_func (
    (GDestroyNotify) nuvashalauncher_curseforge_project_free);

  if (json_object_has_member (obj, "data"))
    {
      JsonNode *dn = json_object_get_member (obj, "data");
      if (dn != NULL && JSON_NODE_HOLDS_ARRAY (dn))
        {
          JsonArray *da = json_node_get_array (dn);
          for (guint i = 0; i < json_array_get_length (da); i++)
            {
              JsonNode *elem = json_array_get_element (da, i);
              if (elem != NULL && JSON_NODE_HOLDS_OBJECT (elem))
                {
                  NuvashaLauncherCurseforgeProject *p =
                    parse_project_object (json_node_get_object (elem));
                  if (p != NULL)
                    g_ptr_array_add (res->projects, p);
                }
            }
        }
    }

  if (json_object_has_member (obj, "pagination"))
    {
      JsonNode *pn = json_object_get_member (obj, "pagination");
      if (pn != NULL && JSON_NODE_HOLDS_OBJECT (pn))
        {
          JsonObject *po = json_node_get_object (pn);
          res->index = (guint) MAX (0, opt_int (po, "index", 0));
          res->page_size = (guint) MAX (0, opt_int (po, "pageSize", 0));
          guint64 total = (guint64) MAX (0, opt_int (po, "totalCount", 0));
          res->total_count = MIN (total, (guint64) NUVASHALAUNCHER_CURSEFORGE_MAX_RESULTS);
        }
    }

  return g_steal_pointer (&res);
}

static gint
compare_files_newest_first (gconstpointer a, gconstpointer b)
{
  const NuvashaLauncherCurseforgeFile *fa =
    *(const NuvashaLauncherCurseforgeFile *const *) a;
  const NuvashaLauncherCurseforgeFile *fb =
    *(const NuvashaLauncherCurseforgeFile *const *) b;
  if (fa->has_published_usec && fb->has_published_usec &&
      fa->published_usec != fb->published_usec)
    return fa->published_usec > fb->published_usec ? -1 : 1;
  if (fa->has_published_usec != fb->has_published_usec)
    return fa->has_published_usec ? -1 : 1;
  if (fa->file_id != fb->file_id)
    return fa->file_id > fb->file_id ? -1 : 1;
  return 0;
}

GPtrArray *
nuvashalauncher_curseforge_parse_files (const char *json,
                                        gssize      length,
                                        const char *mc_version,
                                        const char *loader,
                                        GError    **error)
{
  g_return_val_if_fail (json != NULL, NULL);
  g_return_val_if_fail (error == NULL || *error == NULL, NULL);

  g_autoptr (JsonParser) parser = json_parser_new ();
  if (!json_parser_load_from_data (parser, json, length, error))
    return NULL;

  JsonNode *root = json_parser_get_root (parser);
  if (root == NULL || !JSON_NODE_HOLDS_OBJECT (root))
    {
      g_set_error_literal (error, NUVASHALAUNCHER_CURSEFORGE_ERROR,
                           NUVASHALAUNCHER_CURSEFORGE_ERROR_PARSE,
                           "CurseForge files response must be a JSON object");
      return NULL;
    }

  JsonObject *obj = json_node_get_object (root);
  g_autoptr (GPtrArray) files = g_ptr_array_new_with_free_func (
    (GDestroyNotify) nuvashalauncher_curseforge_file_free);

  if (json_object_has_member (obj, "data"))
    {
      JsonNode *dn = json_object_get_member (obj, "data");
      if (dn != NULL && JSON_NODE_HOLDS_ARRAY (dn))
        {
          JsonArray *da = json_node_get_array (dn);
          for (guint i = 0; i < json_array_get_length (da); i++)
            {
              JsonNode *elem = json_array_get_element (da, i);
              if (elem != NULL && JSON_NODE_HOLDS_OBJECT (elem))
                {
                  g_autoptr (NuvashaLauncherCurseforgeFile) f =
                    parse_file_object (json_node_get_object (elem));
                  if (f != NULL && file_matches_mc_and_loader (f, mc_version, loader))
                    g_ptr_array_add (files, g_steal_pointer (&f));
                }
            }
        }
    }

  g_ptr_array_sort (files, compare_files_newest_first);
  return g_steal_pointer (&files);
}

static gint
compare_categories_by_name (gconstpointer a, gconstpointer b)
{
  const NuvashaLauncherCurseforgeCategory *ca =
    *(const NuvashaLauncherCurseforgeCategory *const *) a;
  const NuvashaLauncherCurseforgeCategory *cb =
    *(const NuvashaLauncherCurseforgeCategory *const *) b;
  return g_ascii_strcasecmp (ca->name ? ca->name : "", cb->name ? cb->name : "");
}

GPtrArray *
nuvashalauncher_curseforge_parse_categories (const char *json,
                                             gssize      length,
                                             guint       class_id,
                                             GError    **error)
{
  g_return_val_if_fail (json != NULL, NULL);
  g_return_val_if_fail (error == NULL || *error == NULL, NULL);

  g_autoptr (JsonParser) parser = json_parser_new ();
  if (!json_parser_load_from_data (parser, json, length, error))
    return NULL;

  JsonNode *root = json_parser_get_root (parser);
  if (root == NULL || !JSON_NODE_HOLDS_OBJECT (root))
    {
      g_set_error_literal (error, NUVASHALAUNCHER_CURSEFORGE_ERROR,
                           NUVASHALAUNCHER_CURSEFORGE_ERROR_PARSE,
                           "CurseForge categories response must be a JSON object");
      return NULL;
    }

  JsonObject *obj = json_node_get_object (root);
  g_autoptr (GPtrArray) cats = g_ptr_array_new_with_free_func (
    (GDestroyNotify) nuvashalauncher_curseforge_category_free);
  g_autoptr (GHashTable) seen = g_hash_table_new (g_direct_hash, g_direct_equal);

  if (json_object_has_member (obj, "data"))
    {
      JsonNode *dn = json_object_get_member (obj, "data");
      if (dn != NULL && JSON_NODE_HOLDS_ARRAY (dn))
        {
          JsonArray *da = json_node_get_array (dn);
          for (guint i = 0; i < json_array_get_length (da); i++)
            {
              JsonNode *elem = json_array_get_element (da, i);
              if (elem == NULL || !JSON_NODE_HOLDS_OBJECT (elem))
                continue;
              JsonObject *co = json_node_get_object (elem);
              gint64 id = opt_int (co, "id", 0);
              gint64 cid = opt_int (co, "classId", 0);
              const char *name = opt_str (co, "name");
              if (id <= 0 || name == NULL)
                continue;
              if (class_id > 0 && cid != (gint64) class_id)
                continue;
              if (g_hash_table_contains (seen, GUINT_TO_POINTER ((guint) id)))
                continue;
              g_hash_table_add (seen, GUINT_TO_POINTER ((guint) id));

              NuvashaLauncherCurseforgeCategory *cat =
                g_new0 (NuvashaLauncherCurseforgeCategory, 1);
              cat->id = (guint) id;
              cat->name = g_strdup (name);
              cat->slug = g_strdup (opt_str (co, "slug"));
              g_ptr_array_add (cats, cat);
            }
        }
    }

  g_ptr_array_sort (cats, compare_categories_by_name);
  return g_steal_pointer (&cats);
}

GPtrArray *
nuvashalauncher_curseforge_parse_fingerprints (const char *json,
                                               gssize      length,
                                               GError    **error)
{
  g_return_val_if_fail (json != NULL, NULL);
  g_return_val_if_fail (error == NULL || *error == NULL, NULL);

  g_autoptr (JsonParser) parser = json_parser_new ();
  if (!json_parser_load_from_data (parser, json, length, error))
    return NULL;

  JsonNode *root = json_parser_get_root (parser);
  if (root == NULL || !JSON_NODE_HOLDS_OBJECT (root))
    {
      g_set_error_literal (error, NUVASHALAUNCHER_CURSEFORGE_ERROR,
                           NUVASHALAUNCHER_CURSEFORGE_ERROR_PARSE,
                           "CurseForge fingerprints response must be a JSON object");
      return NULL;
    }

  JsonObject *obj = json_node_get_object (root);
  g_autoptr (GPtrArray) matches = g_ptr_array_new_with_free_func (
    (GDestroyNotify) nuvashalauncher_curseforge_fingerprint_match_free);

  if (json_object_has_member (obj, "data"))
    {
      JsonNode *dn = json_object_get_member (obj, "data");
      if (dn != NULL && JSON_NODE_HOLDS_OBJECT (dn))
        {
          JsonObject *data_obj = json_node_get_object (dn);
          if (json_object_has_member (data_obj, "exactMatches"))
            {
              JsonNode *en = json_object_get_member (data_obj, "exactMatches");
              if (en != NULL && JSON_NODE_HOLDS_ARRAY (en))
                {
                  JsonArray *ea = json_node_get_array (en);
                  for (guint i = 0; i < json_array_get_length (ea); i++)
                    {
                      JsonNode *elem = json_array_get_element (ea, i);
                      if (elem == NULL || !JSON_NODE_HOLDS_OBJECT (elem))
                        continue;
                      JsonObject *mo = json_node_get_object (elem);
                      if (!json_object_has_member (mo, "file"))
                        continue;
                      JsonNode *fn = json_object_get_member (mo, "file");
                      if (fn == NULL || !JSON_NODE_HOLDS_OBJECT (fn))
                        continue;
                      NuvashaLauncherCurseforgeFile *f =
                        parse_file_object (json_node_get_object (fn));
                      if (f == NULL)
                        continue;

                      NuvashaLauncherCurseforgeFingerprintMatch *m =
                        g_new0 (NuvashaLauncherCurseforgeFingerprintMatch, 1);
                      m->mod_id = (guint) MAX (0, opt_int (mo, "id", (gint64) f->mod_id));
                      m->fingerprint = f->murmur2;
                      m->file = f;
                      g_ptr_array_add (matches, m);
                    }
                }
            }
        }
    }

  return g_steal_pointer (&matches);
}

char *
nuvashalauncher_curseforge_sanitize_html (const char *html)
{
  if (html == NULL)
    return g_strdup ("");

  /* Strip script, style, svg, object, embed, and non-YouTube iframe blocks.
   * Safe YouTube embed iframes are preserved so modrinth-project.c can render
   * native thumbnail preview cards (it strictly validates the embed URL). */
  g_autoptr (GRegex) unsafe_blocks =
    g_regex_new ("<(script|style|svg|object|embed)\\b[^>]*>.*?</\\1>",
                 G_REGEX_CASELESS | G_REGEX_DOTALL, 0, NULL);
  g_autofree char *step1 =
    g_regex_replace_literal (unsafe_blocks, html, -1, 0, "", 0, NULL);
  const char *s1 = step1 != NULL ? step1 : html;

  g_autoptr (GRegex) unsafe_iframes =
    g_regex_new ("<iframe\\b(?![^>]*\\bsrc\\s*=\\s*[\"']https?://(?:www\\.)?youtube(?:-nocookie)?\\.com/embed/[A-Za-z0-9_-]{11})[^>]*>(?:.*?</iframe>)?",
                 G_REGEX_CASELESS | G_REGEX_DOTALL, 0, NULL);
  g_autofree char *step1b =
    g_regex_replace_literal (unsafe_iframes, s1, -1, 0, "", 0, NULL);
  const char *s1b = step1b != NULL ? step1b : s1;

  g_autoptr (GRegex) unsafe_void =
    g_regex_new ("</?(script|style|svg|object|embed)\\b[^>]*>",
                 G_REGEX_CASELESS, 0, NULL);
  g_autofree char *step2 =
    g_regex_replace_literal (unsafe_void, s1b, -1, 0, "", 0, NULL);
  const char *s2 = step2 != NULL ? step2 : s1b;

  g_autoptr (GRegex) event_attrs =
    g_regex_new ("\\son[a-z]+\\s*=\\s*(\"[^\"]*\"|'[^']*'|[^\\s>]+)",
                 G_REGEX_CASELESS, 0, NULL);
  g_autofree char *step3 =
    g_regex_replace_literal (event_attrs, s2, -1, 0, "", 0, NULL);
  const char *s3 = step3 != NULL ? step3 : s2;

  g_autoptr (GRegex) unsafe_uris =
    g_regex_new ("\\b(href|src)\\s*=\\s*(\"\\s*(?:javascript|data|vbscript):[^\"]*\"|'\\s*(?:javascript|data|vbscript):[^']*')",
                 G_REGEX_CASELESS, 0, NULL);
  char *step4 = g_regex_replace_literal (unsafe_uris, s3, -1, 0, "", 0, NULL);
  return step4 != NULL ? step4 : g_strdup (s3);
}
