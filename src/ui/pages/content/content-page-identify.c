/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Content-folder scanning and Modrinth identification. */
#include "content-page-private.h"
#include "content/content-files-private.h"
#include "content/content-format.h"
#include "content/content-index.h"
#include "download/download.h"
#include "util/task.h"
#include "util/settings.h"
#include "modrinth/modrinth.h"
#include "curseforge/curseforge.h"
#include "util/i18n.h"
#include <glib/gstdio.h>
#include <string.h>

static void metadata_ready (GObject *source, GAsyncResult *result,
                            gpointer user_data);
static void on_cf_fingerprint_work_ready (GObject *source, GAsyncResult *result,
                                          gpointer user_data);

/* Ask Modrinth several hashes at once, while keeping the request burst
 * bounded for large content folders. */
#define IDENTIFY_CONCURRENCY 8

typedef struct _IdentifyRun IdentifyRun;
typedef struct {
  IdentifyRun *run;
  NuvashaLauncherContentFile *file;

  /* The operation that answers for this file, released with the request. */
  NuvashaLauncherTaskScope *operation;
} IdentifyRequest;

typedef struct {
  NuvashaLauncherContentPage *page; /* weakly held */
  char *project_id;
  NuvashaLauncherTaskScope *operation;
} ProjectTitleRequest;

struct _IdentifyRun {
  NuvashaLauncherContentPage *page; /* weakly held */
  GCancellable *cancellable;
  GHashTable *batch_hashes; /* hashes already queried in bulk */
  guint next_index;
  guint in_flight;
  gboolean batch_done;
  gboolean batch_succeeded;
  gboolean cf_done;
  GHashTable *cf_fp_map; /* GUINT_TO_POINTER(fp) -> owned char* path */
  gboolean finished;
};

typedef struct {
  GPtrArray *paths; /* owned char* */
  GArray *fps;      /* guint32 */
  GHashTable *map;  /* GUINT_TO_POINTER(fp) -> owned char* path */
} CfFingerprintWork;

static void
cf_fingerprint_work_free (gpointer data)
{
  CfFingerprintWork *w = data;
  if (w == NULL)
    return;
  g_clear_pointer (&w->paths, g_ptr_array_unref);
  g_clear_pointer (&w->fps, g_array_unref);
  g_clear_pointer (&w->map, g_hash_table_unref);
  g_free (w);
}

static void
cf_fingerprint_thread (GTask *task, gpointer source G_GNUC_UNUSED,
                       gpointer task_data, GCancellable *cancellable)
{
  CfFingerprintWork *w = task_data;
  if (w->fps == NULL)
    w->fps = g_array_new (FALSE, FALSE, sizeof (guint32));
  if (w->map == NULL)
    w->map = g_hash_table_new_full (g_direct_hash, g_direct_equal, NULL, g_free);

  for (guint i = 0; w->paths != NULL && i < w->paths->len; i++)
    {
      if (g_cancellable_is_cancelled (cancellable))
        break;
      const char *path = g_ptr_array_index (w->paths, i);
      guint32 fp = 0;
      if (nuvashalauncher_curseforge_fingerprint_file (path, &fp, NULL) && fp != 0)
        {
          g_array_append_val (w->fps, fp);
          g_hash_table_replace (w->map, GUINT_TO_POINTER (fp), g_strdup (path));
        }
    }
  g_task_return_boolean (task, TRUE);
}

static gboolean
is_curseforge_project_id (const char *project_id)
{
  if (project_id == NULL || *project_id == '\0')
    return FALSE;
  char *end = NULL;
  gint64 val = g_ascii_strtoll (project_id, &end, 10);
  return end != project_id && *end == '\0' && val > 0;
}

static gboolean
file_is_curseforge (const NuvashaLauncherContentFile *file)
{
  if (file == NULL)
    return FALSE;
  if (g_strcmp0 (file->provider, "CurseForge") == 0)
    return TRUE;
  return is_curseforge_project_id (file->project_id);
}

static void identify_start (IdentifyRun *run);
static void request_missing_project_titles (NuvashaLauncherContentPage *self,
                                          GPtrArray                  *project_ids);
static void request_missing_cf_project_titles (NuvashaLauncherContentPage *self,
                                               GPtrArray                  *mod_ids);

static void
identify_run_maybe_free (IdentifyRun *run)
{
  if (!run->finished || run->in_flight != 0)
    return;
  if (run->page != NULL)
    g_object_remove_weak_pointer (G_OBJECT (run->page),
                                  (gpointer *) &run->page);

  g_clear_pointer (&run->batch_hashes, g_hash_table_unref);
  g_clear_pointer (&run->cf_fp_map, g_hash_table_unref);
  g_clear_object (&run->cancellable);
  g_free (run);
}

static void
identify_complete (IdentifyRun *run)
{
  if (!run->finished)
    {
      run->finished = TRUE;
      if (run->page != NULL)
        run->page->installed.identifying = FALSE;
    }
  identify_run_maybe_free (run);
}

static void
identify_request_free (IdentifyRequest *request)
{
  IdentifyRun *run = request->run;

  if (request->operation != NULL)
    nuvashalauncher_task_scope_unref (request->operation);

  g_free (request);
  run->in_flight--;
  identify_run_maybe_free (run);
}

void
persist_identified_file (NuvashaLauncherContentPage *self, NuvashaLauncherContentFile *file)
{
  g_autofree char *directory = NULL;
  g_autofree char *filename = NULL;
  NuvashaLauncherContentIndexEntry entry = { 0 };

  if (self == NULL || file == NULL || file->path == NULL || *file->path == '\0')
    return;

  directory = content_page_base_directory (self);
  if (directory == NULL || *directory == '\0')
    return;

  g_autofree char *raw_name = g_path_get_basename (file->path);
  filename = nuvashalauncher_content_disabled_name (raw_name, TRUE);
  entry.filename = filename;
  entry.size = file->size;
  entry.mtime_usec = file->mtime_usec;
  entry.hash = file->sha1;
  entry.hash512 = file->sha512;
  entry.murmur2 = file->murmur2;
  entry.download_url = file->download_url;
  entry.env_client = "required";
  entry.env_server = self->type == NUVASHALAUNCHER_CONTENT_MOD ? "required"
                                                    : "unsupported";
  entry.provider = (file->provider != NULL && file->provider[0] != '\0')
                     ? file->provider
                     : ((file->project_id != NULL && file->project_id[0] != '\0')
                          ? "Modrinth"
                          : NULL);
  entry.project_id = file->project_id;
  entry.local_id = file->local_id;
  entry.local_version = file->local_version;
  entry.project_name = file->project_name;
  entry.description = file->description;
  entry.authors = file->authors;
  entry.homepage = file->homepage;
  entry.license = file->license;
  entry.update_locked = file->update_locked;
  entry.icon_url = file->icon_url;
  entry.metadata_checked = file->metadata_checked;
  entry.local_icon_member = file->local_icon_member;
  entry.local_icon_path = file->local_icon_path;
  entry.version_id = file->version_id;
  entry.version_name = file->version_name;
  entry.provided_ids = file->provided_ids;
  entry.required_dependencies = file->required_dependencies;
  entry.optional_dependencies = file->optional_dependencies;
  entry.incompatible_dependencies = file->incompatible_dependencies;
  nuvashalauncher_task_scope_release_when_done (
    nuvashalauncher_content_index_update_async (directory, self->type, &entry, NULL, NULL),
    self->installed.scan);
}

void
flush_dirty_index_files (NuvashaLauncherContentPage *self)
{
  if (self == NULL)
    return;

  g_clear_handle_id (&self->installed.index_flush_source, g_source_remove);

  if (self->installed.files == NULL)
    return;

  for (guint i = 0; i < self->installed.files->len; i++)
    {
      NuvashaLauncherContentFile *file = g_ptr_array_index (self->installed.files, i);
      if (file != NULL && file->index_dirty)
        {
          file->index_dirty = FALSE;
          persist_identified_file (self, file);
        }
    }
}

static gboolean
on_index_flush_timeout (gpointer user_data)
{
  NuvashaLauncherContentPage *self = user_data;
  self->installed.index_flush_source = 0;
  flush_dirty_index_files (self);
  return G_SOURCE_REMOVE;
}

void
queue_persist_identified_file (NuvashaLauncherContentPage *self,
                               NuvashaLauncherContentFile *file)
{
  if (self == NULL || file == NULL)
    return;

  file->index_dirty = TRUE;
  if (self->installed.index_flush_source == 0)
    self->installed.index_flush_source =
      g_timeout_add (50, on_index_flush_timeout, self);
}

static void
project_title_request_free (ProjectTitleRequest *request)
{
  if (request->page != NULL)
    g_object_remove_weak_pointer (G_OBJECT (request->page),
                                  (gpointer *) &request->page);
  if (request->operation != NULL)
    nuvashalauncher_task_scope_unref (request->operation);
  g_free (request->project_id);
  g_free (request);
}

static void
on_project_title_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                         gpointer user_data)
{
  ProjectTitleRequest *request = user_data;
  NuvashaLauncherContentPage *self = request->page;
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherModrinthDetails) details =
    nuvashalauncher_modrinth_details_finish (result, &error);

  if (self != NULL && details != NULL)
    {
      if (self->browse.model == NULL || self->installed.files == NULL)
        {
          project_title_request_free (request);
          return;
        }

      nuvashalauncher_content_browser_model_set_project_title (
        self->browse.model, request->project_id, details->title);
      nuvashalauncher_content_browser_model_set_project_icon (
        self->browse.model, request->project_id, details->icon_url);

      for (guint i = 0; i < self->installed.files->len; i++)
        {
          NuvashaLauncherContentFile *file =
            g_ptr_array_index (self->installed.files, i);
          gboolean changed = FALSE;

          if (g_strcmp0 (file->project_id, request->project_id) != 0)
            continue;
          if (details->title != NULL && *details->title != '\0' &&
              (file->project_name == NULL || *file->project_name == '\0' ||
               g_strcmp0 (file->project_name, file->project_id) == 0))
            {
              g_free (file->project_name);
              file->project_name = g_strdup (details->title);
              changed = TRUE;
            }
          if (details->icon_url != NULL && *details->icon_url != '\0' &&
              (file->icon_url == NULL || *file->icon_url == '\0'))
            {
              g_free (file->icon_url);
              file->icon_url = g_strdup (details->icon_url);
              changed = TRUE;
            }

          if (!changed)
            continue;

          queue_persist_identified_file (self, file);
          nuvashalauncher_content_page_refresh_file (self, file);
        }
    }

  project_title_request_free (request);
}

static void
request_project_title (NuvashaLauncherContentPage *self, const char *project_id)
{
  ProjectTitleRequest *request = NULL;

  if (self == NULL || project_id == NULL || *project_id == '\0')
    return;

  request = g_new0 (ProjectTitleRequest, 1);
  request->page = self;
  request->project_id = g_strdup (project_id);
  g_object_add_weak_pointer (G_OBJECT (self),
                             (gpointer *) &request->page);
  request->operation = nuvashalauncher_modrinth_details_async (
    project_id, on_project_title_ready, request);
  if (request->operation == NULL)
    {
      project_title_request_free (request);
      return;
    }
}

static void
add_remote_dependency (GPtrArray **destination, const char *value)
{
  if (value == NULL)
    return;
  if (*destination == NULL)
    *destination = g_ptr_array_new_with_free_func (g_free);
  for (guint j = 0; j < (*destination)->len; j++)
    if (g_strcmp0 (value, g_ptr_array_index (*destination, j)) == 0)
      return;
  g_ptr_array_add (*destination, g_strdup (value));
}

typedef struct {
  NuvashaLauncherContentPage *page; /* weakly held */
  GPtrArray *project_ids;
  NuvashaLauncherTaskScope *operation;
} ProjectTitlesBatchRequest;

static void
project_titles_batch_free (ProjectTitlesBatchRequest *request)
{
  if (request == NULL)
    return;
  if (request->page != NULL)
    g_object_remove_weak_pointer (G_OBJECT (request->page),
                                  (gpointer *) &request->page);
  if (request->operation != NULL)
    nuvashalauncher_task_scope_unref (request->operation);
  g_clear_pointer (&request->project_ids, g_ptr_array_unref);
  g_free (request);
}

static void
on_project_titles_batch_ready (GObject *source G_GNUC_UNUSED,
                               GAsyncResult *result, gpointer user_data)
{
  ProjectTitlesBatchRequest *request = user_data;
  NuvashaLauncherContentPage *self = request->page;
  g_autoptr (GError) error = NULL;
  g_autoptr (GHashTable) details_map =
    nuvashalauncher_modrinth_projects_by_ids_finish (result, &error);

  if (self != NULL && details_map != NULL)
    {
      GHashTableIter iter;
      gpointer key = NULL;
      gpointer val = NULL;

      g_hash_table_iter_init (&iter, details_map);
      while (g_hash_table_iter_next (&iter, &key, &val))
        {
          NuvashaLauncherModrinthDetails *details = val;

          if (self->browse.model != NULL)
            {
              nuvashalauncher_content_browser_model_set_project_title (
                self->browse.model, details->project_id, details->title);
              nuvashalauncher_content_browser_model_set_project_icon (
                self->browse.model, details->project_id, details->icon_url);
            }
        }

      for (guint i = 0; self->installed.files != NULL &&
                        i < self->installed.files->len; i++)
        {
          NuvashaLauncherContentFile *file =
            g_ptr_array_index (self->installed.files, i);
          NuvashaLauncherModrinthDetails *details =
            file->project_id != NULL
              ? g_hash_table_lookup (details_map, file->project_id)
              : NULL;

          if (details == NULL)
            continue;

          gboolean changed = FALSE;
          if ((!file->local_metadata || file->project_name == NULL ||
               *file->project_name == '\0' ||
               g_strcmp0 (file->project_name, file->project_id) == 0) &&
              details->title != NULL && *details->title != '\0')
            {
              g_free (file->project_name);
              file->project_name = g_strdup (details->title);
              changed = TRUE;
            }
          if ((file->icon_url == NULL || *file->icon_url == '\0') &&
              details->icon_url != NULL && *details->icon_url != '\0')
            {
              g_free (file->icon_url);
              file->icon_url = g_strdup (details->icon_url);
              changed = TRUE;
            }
          if (changed)
            {
              nuvashalauncher_content_page_refresh_file (self, file);
              queue_persist_identified_file (self, file);
            }
        }
    }

  project_titles_batch_free (request);
}

#define PROJECT_TITLES_BATCH_SIZE 50

static void
request_missing_project_titles (NuvashaLauncherContentPage *self,
                              GPtrArray                  *project_ids)
{
  if (self == NULL || project_ids == NULL || project_ids->len == 0)
    return;

  for (guint offset = 0; offset < project_ids->len;
       offset += PROJECT_TITLES_BATCH_SIZE)
    {
      guint remaining = project_ids->len - offset;
      guint count = MIN (remaining, PROJECT_TITLES_BATCH_SIZE);

      if (count == 1)
        {
          request_project_title (self, g_ptr_array_index (project_ids, offset));
          continue;
        }

      g_autoptr (GPtrArray) chunk = g_ptr_array_new_with_free_func (g_free);
      for (guint i = 0; i < count; i++)
        g_ptr_array_add (chunk, g_strdup (g_ptr_array_index (project_ids, offset + i)));

      ProjectTitlesBatchRequest *request = g_new0 (ProjectTitlesBatchRequest, 1);
      request->page = self;
      request->project_ids = g_ptr_array_ref (chunk);
      g_object_add_weak_pointer (G_OBJECT (self),
                                 (gpointer *) &request->page);
      request->operation = nuvashalauncher_modrinth_projects_by_ids_async (
        chunk, on_project_titles_batch_ready, request);
      if (request->operation == NULL)
        project_titles_batch_free (request);
    }
}

static void
on_cf_project_titles_ready (GObject *source G_GNUC_UNUSED,
                            GAsyncResult *result, gpointer user_data)
{
  ProjectTitlesBatchRequest *request = user_data;
  NuvashaLauncherContentPage *self = request->page;
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) projects =
    nuvashalauncher_curseforge_mods_by_ids_finish (result, &error);

  if (self != NULL && projects != NULL)
    {
      g_autoptr (GHashTable) by_id =
        g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
      for (guint i = 0; i < projects->len; i++)
        {
          NuvashaLauncherCurseforgeProject *p = g_ptr_array_index (projects, i);
          g_autofree char *pid = g_strdup_printf ("%u", p->mod_id);
          g_hash_table_insert (by_id, g_strdup (pid), p);
          if (self->browse.model != NULL)
            {
              nuvashalauncher_content_browser_model_set_project_title (
                self->browse.model, pid, p->name);
              nuvashalauncher_content_browser_model_set_project_icon (
                self->browse.model, pid, p->icon_url);
            }
        }

      for (guint i = 0; self->installed.files != NULL &&
                        i < self->installed.files->len; i++)
        {
          NuvashaLauncherContentFile *file =
            g_ptr_array_index (self->installed.files, i);
          if (file->project_id == NULL)
            continue;
          NuvashaLauncherCurseforgeProject *p =
            g_hash_table_lookup (by_id, file->project_id);
          if (p == NULL)
            continue;

          gboolean changed = FALSE;
          if ((!file->local_metadata || file->project_name == NULL ||
               *file->project_name == '\0' ||
               g_strcmp0 (file->project_name, file->project_id) == 0) &&
              p->name != NULL && *p->name != '\0')
            {
              g_free (file->project_name);
              file->project_name = g_strdup (p->name);
              changed = TRUE;
            }
          if ((file->icon_url == NULL || *file->icon_url == '\0') &&
              p->icon_url != NULL && *p->icon_url != '\0')
            {
              g_free (file->icon_url);
              file->icon_url = g_strdup (p->icon_url);
              changed = TRUE;
            }
          if (changed)
            {
              nuvashalauncher_content_page_refresh_file (self, file);
              queue_persist_identified_file (self, file);
            }
        }
    }

  project_titles_batch_free (request);
}

static void
request_missing_cf_project_titles (NuvashaLauncherContentPage *self,
                                   GPtrArray                  *mod_ids)
{
  if (self == NULL || mod_ids == NULL || mod_ids->len == 0 ||
      !nuvashalauncher_curseforge_has_api_key ())
    return;

  for (guint offset = 0; offset < mod_ids->len;
       offset += PROJECT_TITLES_BATCH_SIZE)
    {
      guint remaining = mod_ids->len - offset;
      guint count = MIN (remaining, PROJECT_TITLES_BATCH_SIZE);
      g_autofree guint *ids = g_new0 (guint, count);
      guint n = 0;
      for (guint i = 0; i < count; i++)
        {
          const char *s = g_ptr_array_index (mod_ids, offset + i);
          gint64 v = g_ascii_strtoll (s, NULL, 10);
          if (v > 0 && v <= G_MAXUINT)
            ids[n++] = (guint) v;
        }
      if (n == 0)
        continue;

      ProjectTitlesBatchRequest *request = g_new0 (ProjectTitlesBatchRequest, 1);
      request->page = self;
      g_object_add_weak_pointer (G_OBJECT (self),
                                 (gpointer *) &request->page);
      request->operation = nuvashalauncher_curseforge_mods_by_ids_async (
        ids, n, on_cf_project_titles_ready, request);
      if (request->operation == NULL)
        project_titles_batch_free (request);
    }
}

static void
identify_cf_fingerprints_ready (GObject *source G_GNUC_UNUSED,
                                GAsyncResult *result, gpointer user_data)
{
  IdentifyRequest *request = user_data;
  IdentifyRun *run = request->run;
  NuvashaLauncherContentPage *self = run->page;
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) matches =
    nuvashalauncher_curseforge_fingerprints_finish (result, &error);

  if (run->cancellable != NULL &&
      g_cancellable_is_cancelled (run->cancellable))
    {
      run->finished = TRUE;
      identify_request_free (request);
      return;
    }

  if (self != NULL && matches != NULL && run->cf_fp_map != NULL)
    {
      g_autoptr (GPtrArray) missing_cf =
        g_ptr_array_new_with_free_func (g_free);

      for (guint i = 0; i < matches->len; i++)
        {
          NuvashaLauncherCurseforgeFingerprintMatch *m = g_ptr_array_index (matches, i);
          const char *path =
            g_hash_table_lookup (run->cf_fp_map, GUINT_TO_POINTER (m->fingerprint));
          if (path == NULL || m->file == NULL)
            continue;
          if (self->installed.items == NULL ||
              !g_hash_table_contains (self->installed.items, path))
            continue;
          NuvashaLauncherContentFile *file = NULL;
          for (guint j = 0; self->installed.files != NULL && j < self->installed.files->len; j++)
            {
              NuvashaLauncherContentFile *cand = g_ptr_array_index (self->installed.files, j);
              if (cand != NULL && g_strcmp0 (cand->path, path) == 0)
                {
                  file = cand;
                  break;
                }
            }
          if (file == NULL)
            continue;
          if (file->version_id != NULL && *file->version_id != '\0')
            continue;

          g_free (file->provider);
          file->provider = g_strdup ("CurseForge");
          g_free (file->project_id);
          file->project_id = g_strdup_printf ("%u", m->mod_id);
          g_free (file->version_id);
          file->version_id = g_strdup_printf ("%u", m->file->file_id);
          g_free (file->version_name);
          file->version_name = g_strdup (m->file->display_name);
          if (m->file->download_url != NULL && *m->file->download_url != '\0')
            {
              g_free (file->download_url);
              file->download_url = g_strdup (m->file->download_url);
            }
          add_remote_dependency (&missing_cf, file->project_id);
          queue_persist_identified_file (self, file);
          nuvashalauncher_content_page_refresh_file (self, file);
        }

      request_missing_cf_project_titles (self, missing_cf);
    }

  g_clear_error (&error);
  gboolean finished = run->finished;
  identify_request_free (request);
  if (!finished)
    identify_start (run);
}

static void
apply_identified_version (NuvashaLauncherContentPage     *self,
                          NuvashaLauncherContentFile     *file,
                          NuvashaLauncherModrinthVersion *version,
                          GPtrArray                      *missing_projects)
{
  g_free (file->provider);
  file->provider = g_strdup ("Modrinth");
  file->project_id = g_strdup (version->project_id);
  {
    const char *known_name = g_hash_table_lookup (self->browse.model->project_titles,
                                                  version->project_id);
    const char *known_icon = g_hash_table_lookup (self->browse.model->project_icons,
                                                  version->project_id);
    gboolean needs_details = known_name == NULL;

    if (!file->local_metadata || file->project_name == NULL ||
        *file->project_name == '\0' ||
        g_strcmp0 (file->project_name, version->project_id) == 0)
      {
        g_free (file->project_name);
        file->project_name = g_strdup (known_name);
      }
    if ((file->icon_url == NULL || *file->icon_url == '\0') &&
        known_icon != NULL && *known_icon != '\0')
      {
        g_free (file->icon_url);
        file->icon_url = g_strdup (known_icon);
      }
    if ((file->icon_url == NULL || *file->icon_url == '\0') &&
        file->local_icon_path == NULL && file->local_icon_member == NULL)
      needs_details = TRUE;
    if (needs_details && version->project_id != NULL &&
        *version->project_id != '\0')
      {
        if (missing_projects != NULL)
          add_remote_dependency (&missing_projects, version->project_id);
        else
          request_project_title (self, version->project_id);
      }
  }
  file->version_id = g_strdup (version->version_id);
  file->version_name = g_strdup (version->name);
  file->version_number = g_strdup (version->version_number);
  {
    NuvashaLauncherModrinthFile *primary =
      nuvashalauncher_modrinth_version_primary_file (version);

    g_free (file->sha512);
    g_free (file->download_url);
    file->sha512 = primary != NULL ? g_strdup (primary->sha512) : NULL;
    file->download_url = primary != NULL ? g_strdup (primary->url) : NULL;
  }
  if (self->type != NUVASHALAUNCHER_CONTENT_MOD)
    for (guint i = 0; version->dependencies != NULL &&
                     i < version->dependencies->len; i++)
      {
        NuvashaLauncherModrinthDependency *dependency =
          g_ptr_array_index (version->dependencies, i);

        if (dependency->project_id == NULL)
          continue;
        if (dependency->type == NUVASHALAUNCHER_DEPENDENCY_REQUIRED)
          add_remote_dependency (&file->required_dependencies,
                                 dependency->project_id);
        else if (dependency->type == NUVASHALAUNCHER_DEPENDENCY_OPTIONAL)
          add_remote_dependency (&file->optional_dependencies,
                                 dependency->project_id);
        else if (dependency->type == NUVASHALAUNCHER_DEPENDENCY_INCOMPATIBLE)
          add_remote_dependency (&file->incompatible_dependencies,
                                 dependency->project_id);
      }

  /* Persist the hash lookup immediately. Project details and the icon
   * are a second request; a failure there must not lose the metadata we
   * already obtained from the version-by-hash response. */
  queue_persist_identified_file (self, file);

  nuvashalauncher_content_page_refresh_file (self, file);
}

static void
identify_batch_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                      gpointer user_data)
{
  IdentifyRequest *request = user_data;
  IdentifyRun *run = request->run;
  NuvashaLauncherContentPage *self = run->page;
  g_autoptr (GError) error = NULL;
  g_autoptr (GHashTable) versions_map =
    nuvashalauncher_modrinth_versions_by_hashes_finish (result, &error);

  if (run->cancellable != NULL &&
      g_cancellable_is_cancelled (run->cancellable))
    {
      run->finished = TRUE;
      identify_request_free (request);
      return;
    }

  if (self != NULL && versions_map != NULL)
    {
      run->batch_succeeded = TRUE;
      g_autoptr (GPtrArray) missing_projects =
        g_ptr_array_new_with_free_func (g_free);

      for (guint i = 0; self->installed.files != NULL &&
                        i < self->installed.files->len; i++)
        {
          NuvashaLauncherContentFile *file =
            g_ptr_array_index (self->installed.files, i);
          gboolean present = self->installed.items != NULL &&
                             file->path != NULL &&
                             g_hash_table_contains (self->installed.items, file->path);
          NuvashaLauncherModrinthVersion *version = NULL;

          if (!present || file->sha1 == NULL ||
              (file->version_id != NULL && *file->version_id != '\0'))
            continue;

          version = g_hash_table_lookup (versions_map, file->sha1);
          if (version != NULL)
            apply_identified_version (self, file, version,
                                      missing_projects);
        }

      request_missing_project_titles (self, missing_projects);
    }

  g_clear_error (&error);
  gboolean finished = run->finished;
  identify_request_free (request);
  if (!finished)
    identify_start (run);
}

static void
identify_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                gpointer user_data)
{
  IdentifyRequest *request = user_data;
  IdentifyRun *run = request->run;
  NuvashaLauncherContentPage *self = run->page;
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherModrinthVersion) version = NULL;
  NuvashaLauncherContentFile *file = request->file;

  version = nuvashalauncher_modrinth_version_by_hash_finish (result, &error);

  /* A new folder is being read now: the chain's cancellable is cancelled,
   * so the chain of the old answer stops. */
  if (run->cancellable != NULL &&
      g_cancellable_is_cancelled (run->cancellable))
    {
      run->finished = TRUE;
      identify_request_free (request);
      return;
    }

  if (self == NULL || file == NULL ||
      self->installed.items == NULL || file->path == NULL ||
      !g_hash_table_contains (self->installed.items, file->path))
    {
      identify_complete (run);
      identify_request_free (request);
      return;
    }

  if (version != NULL)
    apply_identified_version (self, file, version, NULL);

  /* Modrinth does not know this file, or the network is not there: it
   * keeps its own name and the page works all the same. */
  g_clear_error (&error);

  gboolean finished = run->finished;
  identify_request_free (request);
  if (!finished)
    identify_start (run);
}

static void
identify_start (IdentifyRun *run)
{
  NuvashaLauncherContentPage *self = run->page;

  if (self == NULL)
    {
      identify_complete (run);
      return;
    }

  if (!run->batch_done)
    {
      g_autoptr (GPtrArray) batch_hashes =
        g_ptr_array_new_with_free_func (g_free);
      g_autoptr (GPtrArray) missing_projects = NULL;
      g_autoptr (GPtrArray) missing_cf_projects = NULL;

      run->batch_done = TRUE;

      for (guint i = 0; i < self->installed.files->len; i++)
        {
          NuvashaLauncherContentFile *file =
            g_ptr_array_index (self->installed.files, i);

          if (self->installed.items == NULL || file->path == NULL ||
              !g_hash_table_contains (self->installed.items, file->path))
            continue;

          if (file->project_id != NULL && *file->project_id != '\0')
            {
              gboolean needs_name =
                !file->local_metadata || file->project_name == NULL ||
                *file->project_name == '\0' ||
                g_strcmp0 (file->project_name, file->project_id) == 0;
              gboolean needs_icon =
                (file->icon_url == NULL || *file->icon_url == '\0') &&
                file->local_icon_path == NULL &&
                file->local_icon_member == NULL;

              if (needs_name || needs_icon)
                {
                  const char *known_name =
                    g_hash_table_lookup (self->browse.model->project_titles,
                                         file->project_id);
                  const char *known_icon =
                    g_hash_table_lookup (self->browse.model->project_icons,
                                         file->project_id);
                  gboolean changed = FALSE;

                  if (needs_name && known_name != NULL && *known_name != '\0')
                    {
                      g_free (file->project_name);
                      file->project_name = g_strdup (known_name);
                      needs_name = FALSE;
                      changed = TRUE;
                    }
                  if (needs_icon && known_icon != NULL && *known_icon != '\0')
                    {
                      g_free (file->icon_url);
                      file->icon_url = g_strdup (known_icon);
                      needs_icon = FALSE;
                      changed = TRUE;
                    }
                  if (changed)
                    {
                      nuvashalauncher_content_page_refresh_file (self, file);
                      queue_persist_identified_file (self, file);
                    }
                  if (needs_name || needs_icon)
                    {
                      if (file_is_curseforge (file))
                        add_remote_dependency (&missing_cf_projects, file->project_id);
                      else
                        add_remote_dependency (&missing_projects, file->project_id);
                    }
                }
            }

          if (file->sha1 == NULL ||
              (file->version_id != NULL && *file->version_id != '\0'))
            continue;

          g_ptr_array_add (batch_hashes, g_strdup (file->sha1));
        }

      request_missing_project_titles (self, missing_projects);
      request_missing_cf_project_titles (self, missing_cf_projects);

      if (batch_hashes->len > 1)
        {
          IdentifyRequest *request = g_new0 (IdentifyRequest, 1);

          run->batch_hashes = g_hash_table_new_full (g_str_hash, g_str_equal,
                                                     g_free, NULL);
          for (guint i = 0; i < batch_hashes->len; i++)
            g_hash_table_add (run->batch_hashes,
                              g_strdup (g_ptr_array_index (batch_hashes, i)));

          request->run = run;
          run->in_flight++;
          request->operation = nuvashalauncher_modrinth_versions_by_hashes_async (
            batch_hashes, identify_batch_ready, request);
          if (run->cancellable != NULL)
            nuvashalauncher_task_scope_follow_cancellable (request->operation,
                                               run->cancellable);
          return;
        }
    }

  while (run->next_index < self->installed.files->len &&
         run->in_flight < IDENTIFY_CONCURRENCY)
    {
      NuvashaLauncherContentFile *file =
        g_ptr_array_index (self->installed.files, run->next_index++);

      /* A hash-matched index entry already identifies this file. The item is
       * ready from disk and reopening an instance must not ask Modrinth just
       * to rediscover metadata already stored in the index. */
      if (self->installed.items == NULL || file->path == NULL ||
          !g_hash_table_contains (self->installed.items, file->path) ||
          file->sha1 == NULL)
        continue;

      /* Already identified by the bulk hash request above, or confirmed
       * unknown to Modrinth by a successful bulk hash response. */
      if (file->version_id == NULL && file->project_id != NULL)
        continue;
      if (file->version_id != NULL && file->project_id != NULL)
        continue;
      if (file->version_id == NULL && run->batch_succeeded &&
          run->batch_hashes != NULL &&
          g_hash_table_contains (run->batch_hashes, file->sha1))
        continue;

      IdentifyRequest *request = g_new0 (IdentifyRequest, 1);
      request->run = run;
      request->file = file;
      run->in_flight++;
      if (file->version_id != NULL && *file->version_id != '\0')
        request->operation =
          nuvashalauncher_modrinth_version_by_id_async (file->version_id, identify_ready,
                                            request);
      else
        request->operation =
          nuvashalauncher_modrinth_version_by_hash_async (file->sha1, identify_ready,
                                              request);

      if (run->cancellable != NULL)
        nuvashalauncher_task_scope_follow_cancellable (request->operation,
                                           run->cancellable);
    }

  if (run->next_index >= self->installed.files->len && run->in_flight == 0)
    {
      if (!run->cf_done && nuvashalauncher_curseforge_has_api_key ())
        {
          run->cf_done = TRUE;
          g_autoptr (GPtrArray) paths = g_ptr_array_new_with_free_func (g_free);
          g_autoptr (GArray) cached_fps = g_array_new (FALSE, FALSE, sizeof (guint32));
          g_autoptr (GHashTable) cached_map =
            g_hash_table_new_full (g_direct_hash, g_direct_equal, NULL, g_free);

          for (guint i = 0; i < self->installed.files->len; i++)
            {
              NuvashaLauncherContentFile *file = g_ptr_array_index (self->installed.files, i);
              if (file == NULL || file->path == NULL ||
                  (file->version_id != NULL && *file->version_id != '\0'))
                continue;
              if (self->installed.items == NULL ||
                  !g_hash_table_contains (self->installed.items, file->path))
                continue;
              if (file->murmur2 != 0)
                {
                  g_array_append_val (cached_fps, file->murmur2);
                  g_hash_table_replace (cached_map, GUINT_TO_POINTER (file->murmur2),
                                        g_strdup (file->path));
                }
              else
                {
                  g_ptr_array_add (paths, g_strdup (file->path));
                }
            }

          if (paths->len > 0 || cached_fps->len > 0)
            {
              IdentifyRequest *request = g_new0 (IdentifyRequest, 1);
              request->run = run;
              run->in_flight++;

              CfFingerprintWork *work = g_new0 (CfFingerprintWork, 1);
              work->paths = g_steal_pointer (&paths);
              work->fps = g_steal_pointer (&cached_fps);
              work->map = g_steal_pointer (&cached_map);
              g_autoptr (GTask) task = g_task_new (NULL, run->cancellable,
                                                   on_cf_fingerprint_work_ready, request);
              g_task_set_task_data (task, work, cf_fingerprint_work_free);
              g_task_run_in_thread (task, cf_fingerprint_thread);
              return;
            }
        }
      identify_complete (run);
    }
}

static void
on_cf_fingerprint_work_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                              gpointer user_data)
{
  IdentifyRequest *request = user_data;
  IdentifyRun *run = request->run;
  NuvashaLauncherContentPage *self = run->page;
  CfFingerprintWork *w = g_task_get_task_data (G_TASK (result));

  g_task_propagate_boolean (G_TASK (result), NULL);

  if (self == NULL || run->finished ||
      (run->cancellable != NULL && g_cancellable_is_cancelled (run->cancellable)))
    {
      run->finished = TRUE;
      identify_request_free (request);
      return;
    }

  if (w != NULL && w->fps != NULL && w->fps->len > 0)
    {
      /* Persist newly computed Murmur2 fingerprints into .index.json so
       * reopening the instance skips re-hashing. */
      if (self->installed.files != NULL && w->map != NULL)
        {
          GHashTableIter iter;
          gpointer k, v;
          g_hash_table_iter_init (&iter, w->map);
          while (g_hash_table_iter_next (&iter, &k, &v))
            {
              guint32 fp = GPOINTER_TO_UINT (k);
              const char *path = v;
              for (guint j = 0; j < self->installed.files->len; j++)
                {
                  NuvashaLauncherContentFile *f = g_ptr_array_index (self->installed.files, j);
                  if (f != NULL && g_strcmp0 (f->path, path) == 0)
                    {
                      if (f->murmur2 != fp)
                        {
                          f->murmur2 = fp;
                          queue_persist_identified_file (self, f);
                        }
                      break;
                    }
                }
            }
        }

      g_clear_pointer (&run->cf_fp_map, g_hash_table_unref);
      run->cf_fp_map = g_steal_pointer (&w->map);

      IdentifyRequest *net_req = g_new0 (IdentifyRequest, 1);
      net_req->run = run;
      run->in_flight++;
      net_req->operation = nuvashalauncher_curseforge_fingerprints_async (
        (const guint32 *) w->fps->data, w->fps->len,
        identify_cf_fingerprints_ready, net_req);
      if (run->cancellable != NULL)
        nuvashalauncher_task_scope_follow_cancellable (net_req->operation, run->cancellable);

      identify_request_free (request);
      return;
    }

  gboolean finished = run->finished;
  identify_request_free (request);
  if (!finished)
    identify_start (run);
}

static void
scan_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
            gpointer user_data)
{
  PageWatch *watch = user_data;
  NuvashaLauncherContentPage *self = watch->page;
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) files = NULL;

  /* The answer is taken even when nobody is left to show it: the result
     belongs to whoever asked, and it is freed by being handed over. */
  files = nuvashalauncher_content_scan_finish (result, &error);

  if (self == NULL || watch->generation != self->installed.scan_generation)
    {
      page_watch_free (watch);
      return;
    }

  if (files == NULL)
    {
      gtk_widget_set_visible (GTK_WIDGET (self->installed.loading), FALSE);
      gtk_widget_set_visible (GTK_WIDGET (self->installed.status),
                              !gtk_widget_get_visible (GTK_WIDGET (self->installed.scroller)));
      if (error != NULL && !g_error_matches (error, G_IO_ERROR,
                                             G_IO_ERROR_CANCELLED))
         show_error (self, _("The folder cannot be read"), error);

      page_watch_free (watch);
      return;
    }

  gtk_widget_set_visible (GTK_WIDGET (self->installed.loading), FALSE);

  /* Clear virtual items before dropping the backing ContentFile array. */
  nuvashalauncher_content_page_clear_installed_items (self);
  g_clear_pointer (&self->installed.files, g_ptr_array_unref);
  self->installed.files = g_steal_pointer (&files);

  for (guint i = 0; i < self->installed.files->len; i++)
    {
      NuvashaLauncherContentFile *file = g_ptr_array_index (self->installed.files, i);

      nuvashalauncher_content_browser_model_set_project_title (
        self->browse.model, file->project_id, file->project_name);
    }

  nuvashalauncher_content_page_populate_installed_items (self);

  {
    gboolean empty = self->installed.files->len == 0;

    gtk_widget_set_visible (GTK_WIDGET (self->installed.status), empty);
    gtk_widget_set_visible (GTK_WIDGET (self->installed.scroller), !empty);
  }

  {
    IdentifyRun *run = g_new0 (IdentifyRun, 1);

    self->installed.identifying = TRUE;
    run->page = self;
    g_object_add_weak_pointer (G_OBJECT (self), (gpointer *) &run->page);
    run->cancellable = g_object_ref (self->installed.scan);
    identify_start (run);
  }

  nuvashalauncher_task_scope_release_when_done (
    nuvashalauncher_content_metadata_async (self->installed.files, self->type,
                                metadata_ready, g_object_ref (self)),
    self->installed.scan);

  page_watch_free (watch);
}

static void
metadata_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                gpointer user_data)
{
  NuvashaLauncherContentPage *self = NUVASHALAUNCHER_CONTENT_PAGE (user_data);
  g_autoptr (GError) error = NULL;

  if (self->installed.scan == NULL || self->installed.list_view == NULL)
    {
      g_object_unref (self);
      return;
    }

  if (nuvashalauncher_content_metadata_finish (result, &error))
    {
      for (guint i = 0; self->installed.files != NULL &&
                        i < self->installed.files->len; i++)
        {
          NuvashaLauncherContentFile *file =
            g_ptr_array_index (self->installed.files, i);

          if (file != NULL && file->metadata_dirty)
            {
              nuvashalauncher_content_page_refresh_file (self, file);
              queue_persist_identified_file (self, file);
              file->metadata_dirty = FALSE;
            }
        }
    }

  g_object_unref (self);
}

static void
scan_installed (NuvashaLauncherContentPage *self, gboolean show_loading)
{
  g_autofree char *directory = NULL;
  GCancellable *previous = self->installed.scan;

  if (self->installed.scan == NULL || self->installed.list_view == NULL)
    return;

  flush_dirty_index_files (self);
  self->installed.loaded = TRUE;

  directory = content_page_base_directory (self);

  if (directory == NULL)
    return;

  if (show_loading)
    {
      gtk_widget_set_visible (GTK_WIDGET (self->installed.status), FALSE);
      gtk_widget_set_visible (GTK_WIDGET (self->installed.scroller), FALSE);
      gtk_widget_set_visible (GTK_WIDGET (self->installed.loading), TRUE);
    }

  /* Cancel scans for the previous directory contents. */
  self->installed.scan = g_cancellable_new ();
  g_cancellable_cancel (previous);
  g_clear_object (&previous);

  {
    PageWatch *watch = page_watch_new (self);
    watch->generation = ++self->installed.scan_generation;

    watch->operation = nuvashalauncher_content_scan_async (directory, self->type,
                                               scan_ready, watch);
    nuvashalauncher_task_scope_follow_cancellable (watch->operation,
                                       self->installed.scan);
  }
}

void
reload_installed (NuvashaLauncherContentPage *self)
{
  scan_installed (self, TRUE);
}

void
rescan_installed (NuvashaLauncherContentPage *self)
{
  scan_installed (self, FALSE);
}
