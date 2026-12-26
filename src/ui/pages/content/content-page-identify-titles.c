/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Content-folder scanning and Modrinth identification. */
#include "content-page-private.h"
#include "app/errors.h"
#include "content/content-files.h"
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

typedef struct {
  NuvashaLauncherContentPage *page; /* weakly held */
  char *project_id;
  NuvashaLauncherTaskScope *operation;
} ProjectTitleRequest;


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

void
content_page_request_project_title (NuvashaLauncherContentPage *self, const char *project_id)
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

void
content_page_add_remote_dependency (GPtrArray **destination, const char *value)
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

void
content_page_request_missing_project_titles (NuvashaLauncherContentPage *self,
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
          content_page_request_project_title (self, g_ptr_array_index (project_ids, offset));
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

void
content_page_request_missing_cf_project_titles (NuvashaLauncherContentPage *self,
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
