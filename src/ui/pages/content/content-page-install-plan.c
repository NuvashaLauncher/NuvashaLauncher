/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "content-page-install-private.h"
#include "app/errors.h"
#include "curseforge/curseforge.h"
#include "download/downloads.h"
#include "util/i18n.h"
#include "modrinth/modrinth.h"
#include "util/task.h"

/* ---------------------------------------------------------- *
 * The plan of an install
 *
 * A version can require other projects, which can require others. The
 * plan walks that with one queue, resolves every project to the newest
 * version that fits the instance, then downloads the resolved files.
 * ---------------------------------------------------------- */

typedef struct {
  NuvashaLauncherContentPage *page;        /* weakly held */
  NuvashaLauncherCatalogVersion *version; /* transfer full, the version asked for */
  char *title;
  char *replaces;             /* the file an update takes the place of */
  gboolean stays_disabled;    /* an update of a disabled file stays so */
  GPtrArray *queue;           /* NuvashaLauncherCatalogDependency* to resolve */
  GPtrArray *files;           /* InstallFile* collected, dependencies */
  GHashTable *seen;           /* dependency requests already in the plan */
  GHashTable *required_versions; /* project id to exact version id */
  GCancellable *cancellable;
  GCancellable *children_cancellable;
  gulong cancel_handler;
  guint in_flight;
  gboolean failed;
  gboolean cancelled;
  char *error_heading;
  GError *first_error;

  gboolean use_curseforge;
  ContentInstallFinishedFunc on_finished;
  gpointer on_finished_data;
  GDestroyNotify on_finished_destroy;
} PlanRun;

typedef struct {
  PlanRun *plan;
  NuvashaLauncherCatalogDependency *dependency;
  gboolean use_curseforge;
} DependencyRequest;

static void plan_free (PlanRun *plan);
static void plan_versions_ready (GObject *source, GAsyncResult *result,
                                gpointer user_data);

static void
on_plan_outer_cancelled (GCancellable *cancellable G_GNUC_UNUSED,
                         gpointer user_data)
{
  GCancellable *children = user_data;
  g_cancellable_cancel (children);
}

static void
plan_finish_failure (PlanRun *plan)
{
  NuvashaLauncherContentPage *self = plan->page;

  if (self != NULL)
    {
      if (!plan->cancelled && plan->error_heading != NULL)
        show_error (self, plan->error_heading, plan->first_error);
      plan_stopped (self);
    }

  plan_free (plan);
}

static void
plan_next (PlanRun *plan)
{
  NuvashaLauncherContentPage *self = plan->page;

  if (self == NULL)
    {
      if (plan->children_cancellable != NULL)
        g_cancellable_cancel (plan->children_cancellable);
      if (plan->in_flight == 0)
        plan_free (plan);
      return;
    }

  if (plan->failed)
    {
      if (plan->in_flight == 0)
        plan_finish_failure (plan);
      return;
    }

  /* Drain all currently queued dependencies in parallel so each BFS wave
   * runs concurrently instead of serializing round-trips. */
  while (plan->queue->len > 0)
    {
      DependencyRequest *request = g_new0 (DependencyRequest, 1);
      request->plan = plan;
      request->dependency = g_ptr_array_steal_index (plan->queue, 0);
      request->use_curseforge = plan->use_curseforge;
      const NuvashaLauncherCatalogDependency *dependency = request->dependency;

      plan->in_flight++;
      NuvashaLauncherTaskScope *scope = NULL;
      if (request->use_curseforge && dependency->project_id != NULL)
        {
          guint dep_mod_id = (guint) g_ascii_strtoull (dependency->project_id, NULL, 10);
          const char *cf_loader = (self->type == NUVASHALAUNCHER_CONTENT_MOD) ? self->loader : NULL;
          scope = nuvashalauncher_curseforge_files_async (
            dep_mod_id, self->minecraft_version, cf_loader,
            plan_versions_ready, request);
        }
      else
        {
          scope = dependency->project_id != NULL
            ? nuvashalauncher_modrinth_dependency_versions_async (dependency->project_id, self->type,
                self->minecraft_version, self->loader, plan_versions_ready, request)
            : nuvashalauncher_modrinth_version_by_id_async (dependency->version_id,
                plan_versions_ready, request);
        }
      nuvashalauncher_task_scope_release_when_done (scope, plan->children_cancellable);
    }

  if (plan->in_flight == 0)
    {
      /* Everything the version needs is resolved, so the version itself
       * comes last: the dependencies it is fetched with are the ones
       * that have to be in the folder first. */
      InstallFile *own = content_install_file_of (plan->version, plan->replaces,
                                          plan->stays_disabled, plan->title);

      if (own != NULL)
        g_ptr_array_add (plan->files, own);

      GHashTableIter iter;
      gpointer project, required;
      g_hash_table_iter_init (&iter, plan->required_versions);
      while (g_hash_table_iter_next (&iter, &project, &required))
        {
          NuvashaLauncherContentFile *installed = installed_project_file (self, project);
          const char *actual = installed != NULL ? installed->version_id : NULL;
          for (guint i = 0; i < plan->files->len; i++)
            {
              InstallFile *file = g_ptr_array_index (plan->files, i);
              if (g_strcmp0 (file->project_id, project) == 0)
                actual = file->version_id;
            }
          if (g_strcmp0 (actual, required) != 0)
            {
              plan->error_heading = g_strdup (_("The requested dependency versions conflict."));
              plan_finish_failure (plan);
              return;
            }
        }

      ContentInstallFinishedFunc callback = plan->on_finished;
      plan->on_finished = NULL;
      content_install_start_fetch_with_callback (
        self, g_steal_pointer (&plan->files), plan->cancellable, callback,
        g_steal_pointer (&plan->on_finished_data), plan->on_finished_destroy);
      plan->on_finished_destroy = NULL;
      plan_free (plan);
    }
}

static void
plan_free (PlanRun *plan)
{
  if (plan == NULL)
    return;

  if (plan->on_finished != NULL)
    {
      ContentInstallFinishedFunc cb = plan->on_finished;
      gpointer data = plan->on_finished_data;
      plan->on_finished = NULL;
      cb (FALSE, data);
    }

  if (plan->on_finished_destroy != NULL)
    {
      GDestroyNotify destroy = plan->on_finished_destroy;
      gpointer data = plan->on_finished_data;
      plan->on_finished_destroy = NULL;
      plan->on_finished_data = NULL;
      destroy (data);
    }

  if (plan->cancellable != NULL && plan->cancel_handler != 0)
    g_cancellable_disconnect (plan->cancellable, plan->cancel_handler);
  plan->cancel_handler = 0;

  if (plan->page != NULL)
    g_object_remove_weak_pointer (G_OBJECT (plan->page),
                                  (gpointer *) &plan->page);

  g_clear_pointer (&plan->version, nuvashalauncher_catalog_version_free);
  g_clear_pointer (&plan->queue, g_ptr_array_unref);
  g_clear_pointer (&plan->files, g_ptr_array_unref);
  g_clear_pointer (&plan->seen, g_hash_table_unref);
  g_clear_pointer (&plan->required_versions, g_hash_table_unref);
  g_clear_object (&plan->cancellable);
  g_clear_object (&plan->children_cancellable);
  g_clear_pointer (&plan->error_heading, g_free);
  g_clear_error (&plan->first_error);

  g_free (plan->title);
  g_free (plan->replaces);
  g_free (plan);
}

static gboolean
plan_record_required_version (PlanRun *plan, const char *project, const char *required)
{
  const char *previous = g_hash_table_lookup (plan->required_versions, project);
  if (previous != NULL)
    return g_strcmp0 (previous, required) == 0;

  g_hash_table_insert (plan->required_versions, g_strdup (project), g_strdup (required));
  return TRUE;
}

/* Dependencies required by @version that are missing from the plan.
 * that names nothing to fetch stops the plan instead of writing half of
 * it. */
static gboolean
plan_take (PlanRun *plan, NuvashaLauncherCatalogVersion *version)
{
  NuvashaLauncherContentPage *self = plan->page;
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) pending = NULL;

  pending = nuvashalauncher_modrinth_resolve_install (version, NULL, NULL, &error);

  if (pending == NULL)
    {
      if (self != NULL)
        {
           show_error (self, _("The file could not be installed"), error);
          plan_stopped (self);
        }

      return FALSE;
    }

  for (guint i = 0; i < pending->len; i++)
    {
      NuvashaLauncherCatalogDependency *dependency = g_ptr_array_index (pending, i);

      const char *project = dependency->project_id;
      const char *required = dependency->version_id;
      if (project != NULL && required != NULL &&
          !plan_record_required_version (plan, project, required))
        {
          show_error (self, _("The requested dependency versions conflict."), NULL);
          plan_stopped (self);
          return FALSE;
        }

      NuvashaLauncherContentFile *installed = project != NULL
        ? installed_project_file (self, project) : NULL;
      if (installed != NULL && (required == NULL || g_strcmp0 (installed->version_id, required) == 0))
        continue;

      g_autofree char *key = g_strdup_printf ("%s:%s", project != NULL ? project : "",
                                             project == NULL ? required : "");
      if (!g_hash_table_add (plan->seen, g_steal_pointer (&key)))
        continue;
      g_ptr_array_add (plan->queue,
                       nuvashalauncher_catalog_dependency_copy (dependency));
    }

  return TRUE;
}

static void
plan_versions_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                     gpointer user_data)
{
  DependencyRequest *request = user_data;
  PlanRun *plan = request->plan;
  NuvashaLauncherContentPage *self = plan->page;
  g_autoptr (NuvashaLauncherCatalogDependency) dependency = request->dependency;
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) versions = NULL;
  g_autoptr (NuvashaLauncherCatalogVersion) exact = NULL;
  NuvashaLauncherCatalogVersion *version = NULL;
  InstallFile *file = NULL;

  gboolean use_curseforge = request->use_curseforge;
  g_free (request);
  if (use_curseforge && dependency->project_id != NULL)
    {
      g_autoptr (GPtrArray) cf_files =
        nuvashalauncher_curseforge_files_finish (result, &error);
      if (cf_files != NULL)
        {
          versions = g_ptr_array_new_with_free_func (
            (GDestroyNotify) nuvashalauncher_catalog_version_free);
          for (guint i = 0; i < cf_files->len; i++)
            {
              NuvashaLauncherCurseforgeFile *cf = g_ptr_array_index (cf_files, i);
              g_ptr_array_add (versions, nuvashalauncher_curseforge_file_to_modrinth_version (cf));
            }
        }
    }
  else if (dependency->project_id != NULL)
    versions = nuvashalauncher_modrinth_versions_finish (result, &error);
  else
    exact = nuvashalauncher_modrinth_version_by_hash_finish (result, &error);
  plan->in_flight--;

  if (plan->failed || self == NULL ||
      g_cancellable_is_cancelled (plan->children_cancellable))
    {
      if (plan->in_flight == 0)
        {
          if (plan->failed)
            plan_finish_failure (plan);
          else
            plan_free (plan);
        }
      return;
    }

  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED))
    {
      plan_next (plan);
      return;
    }

  const char *required = dependency->project_id != NULL
    ? g_hash_table_lookup (plan->required_versions, dependency->project_id)
    : dependency->version_id;
  if (exact != NULL && exact->project_id != NULL && *exact->project_id != '\0' && g_strcmp0 (exact->version_id, required) == 0 &&
      nuvashalauncher_modrinth_version_fits (exact, self->type, self->minecraft_version, self->loader))
    version = g_steal_pointer (&exact);
  if (version == NULL && versions != NULL && versions->len > 0)
    {
      if (required != NULL)
        {
          for (guint i = 0; i < versions->len; i++)
            {
              NuvashaLauncherCatalogVersion *candidate = g_ptr_array_index (versions, i);
              if (g_strcmp0 (candidate->version_id, required) == 0)
                {
                  version = g_ptr_array_steal_index (versions, i);
                  break;
                }
            }
        }
      else
        {
          gint best_release = -1;
          gint best_dl = -1;
          for (guint i = 0; i < versions->len; i++)
            {
              NuvashaLauncherCatalogVersion *cand = g_ptr_array_index (versions, i);
              NuvashaLauncherCatalogFile *pf = nuvashalauncher_catalog_version_primary_file (cand);
              gboolean has_url = (pf != NULL && pf->url != NULL && pf->url[0] != '\0');
              if (has_url)
                {
                  if (best_dl < 0)
                    best_dl = (gint) i;
                  if (g_strcmp0 (cand->version_type, "release") == 0)
                    {
                      best_release = (gint) i;
                      break;
                    }
                }
            }
          guint pick = best_release >= 0 ? (guint) best_release
                     : (best_dl >= 0 ? (guint) best_dl : 0);
          version = g_ptr_array_steal_index (versions, pick);
        }
    }

  if (version == NULL)
    {
      gboolean cancelled = nuvashalauncher_error_is_cancelled (error);

      plan->failed = TRUE;
      plan->cancelled = cancelled;
      if (!cancelled)
        {
          plan->error_heading = g_strdup (
            error != NULL ? _("Could not load versions. Try again.") :
            required != NULL ? _("The required dependency version is unavailable for this instance.") :
            _("This project publishes nothing that fits this instance."));
          plan->first_error = g_steal_pointer (&error);
        }
      g_cancellable_cancel (plan->children_cancellable);

      if (plan->in_flight == 0)
        plan_finish_failure (plan);
      return;
    }

  if (dependency->project_id == NULL &&
      !plan_record_required_version (plan, version->project_id, required))
    {
      nuvashalauncher_catalog_version_free (version);
      plan->failed = TRUE;
      plan->error_heading = g_strdup (_("The requested dependency versions conflict."));
      plan_next (plan);
      return;
    }

  if (g_strcmp0 (plan->version->project_id, version->project_id) == 0)
    {
      nuvashalauncher_catalog_version_free (version);
      plan_next (plan);
      return;
    }

  for (guint i = 0; i < plan->files->len; i++)
    {
      InstallFile *previous = g_ptr_array_index (plan->files, i);
      if (g_strcmp0 (previous->project_id, version->project_id) == 0)
        {
          nuvashalauncher_catalog_version_free (version);
          plan_next (plan);
          return;
        }
    }
  {
    const char *project_name = NULL;
    NuvashaLauncherContentFile *installed = installed_project_file (self,
                                                         version->project_id);

    if (installed != NULL && g_strcmp0 (installed->version_id, version->version_id) == 0)
      {
        nuvashalauncher_catalog_version_free (version);
        plan_next (plan);
        return;
      }

    if (self->browse.model != NULL)
      project_name = g_hash_table_lookup (self->browse.model->project_titles,
                                          version->project_id);

    file = content_install_file_of (version, installed != NULL ? installed->path : NULL,
                            installed != NULL && !installed->enabled,
                            project_name);
  }

  if (file != NULL)
    g_ptr_array_add (plan->files, file);

  if (!plan_take (plan, version))
    {
      nuvashalauncher_catalog_version_free (version);
      plan->failed = TRUE;
      g_cancellable_cancel (plan->children_cancellable);
      if (plan->in_flight == 0)
        plan_free (plan);
      return;
    }

  nuvashalauncher_catalog_version_free (version);
  plan_next (plan);
}

void
start_plan_direct (NuvashaLauncherContentPage *self,
                   NuvashaLauncherCatalogVersion *version,
                   const char *title,
                   ContentInstallFinishedFunc on_finished,
                   gpointer user_data,
                   GDestroyNotify destroy_data)
{
  PlanRun *plan = g_new0 (PlanRun, 1);

  plan->page = self;
  g_object_add_weak_pointer (G_OBJECT (self), (gpointer *) &plan->page);
  plan->version = version; /* the plan owns it from here */
  plan->title = g_strdup (title);
  NuvashaLauncherContentFile *installed = installed_project_file (self, version->project_id);
  plan->replaces = installed != NULL ? g_strdup (installed->path) : NULL;
  plan->stays_disabled = installed != NULL && !installed->enabled;
  plan->use_curseforge = (version->provider == NUVASHALAUNCHER_PROVIDER_CURSEFORGE);
  plan->on_finished = on_finished;
  plan->on_finished_data = user_data;
  plan->on_finished_destroy = destroy_data;
  plan->files =
    g_ptr_array_new_with_free_func ((GDestroyNotify) content_install_file_free);
  plan->queue = g_ptr_array_new_with_free_func (
      (GDestroyNotify) nuvashalauncher_catalog_dependency_free);
  plan->seen = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  plan->required_versions = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);
  if (version->project_id != NULL)
    g_hash_table_add (plan->seen, g_strdup_printf ("%s:", version->project_id));
  plan->cancellable = nuvashalauncher_downloads_ref_active_cancellable (
    "content", version->version_id);
  if (plan->cancellable == NULL)
    plan->cancellable = g_object_ref (self->browse.model->cancellable);
  plan->children_cancellable = g_cancellable_new ();
  plan->cancel_handler = g_cancellable_connect (
    plan->cancellable, G_CALLBACK (on_plan_outer_cancelled),
    plan->children_cancellable, NULL);

  if (g_cancellable_is_cancelled (plan->cancellable))
    {
      plan_free (plan);
      return;
    }
  if (nuvashalauncher_catalog_version_primary_file (version) == NULL)
    {
      plan->error_heading = g_strdup (_("The file could not be installed"));
      plan_finish_failure (plan);
      return;
    }
  if (!plan_take (plan, version))
    {
      plan_free (plan);
      return;
    }
  plan_next (plan);
}
