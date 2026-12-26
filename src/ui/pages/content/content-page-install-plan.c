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
 * version that fits the instance, and shows the user the whole list
 * before anything is downloaded.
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

  gboolean skip_confirm;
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
static void show_plan (NuvashaLauncherContentPage *self, PlanRun *plan);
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

      show_plan (self, plan);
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

/* Build confirmation text for dependencies and conflicts, or NULL when
 * the install needs no additional explanation. */
static char *
plan_text (NuvashaLauncherContentPage *self, PlanRun *plan)
{
  g_autoptr (GString) text = g_string_new (NULL);
  gboolean listed = FALSE;

  for (guint i = 0; i < plan->files->len; i++)
    {
      InstallFile *file = g_ptr_array_index (plan->files, i);

      if (!file->required)
        continue;

      if (!listed)
        {
           g_string_append_printf (text, "%s\n", _("Dependencies:"));
          listed = TRUE;
        }

       {
         const char *title = file->project_id != NULL
                               ? g_hash_table_lookup (self->browse.model->project_titles,
                                                      file->project_id)
                               : NULL;

         g_string_append_printf (text, "%s\n",
                                 title != NULL ? title : file->label);
       }
    }

  if (plan->version->dependencies != NULL)
    {
      g_autoptr (GString) notes = g_string_new (NULL);

      for (guint i = 0; i < plan->version->dependencies->len; i++)
        {
          NuvashaLauncherCatalogDependency *dependency =
            g_ptr_array_index (plan->version->dependencies, i);

          if (dependency->type != NUVASHALAUNCHER_DEPENDENCY_INCOMPATIBLE)
            continue;

          NuvashaLauncherContentFile *conflict =
            installed_project_file (self, dependency->project_id);
          if (conflict == NULL)
            continue;

          const char *conflict_name =
            nuvashalauncher_content_page_file_display_name (conflict);
          g_string_append_printf (
              notes,
              _("It does not run with %s, which this instance already has.\n"),
              conflict_name != NULL ? conflict_name : dependency->project_id);
        }

      if (notes->len > 0)
        {
          if (text->len > 0)
            g_string_append_c (text, '\n');

           g_string_append (text, _("Conflicts\n"));
          g_string_append (text, notes->str);
        }
    }

  while (text->len > 0 && text->str[text->len - 1] == '\n')
    g_string_truncate (text, text->len - 1);

  if (text->len == 0)
    return NULL;

  return g_string_free (g_steal_pointer (&text), FALSE);
}

static void
on_plan_chosen (GObject *source, GAsyncResult *result, gpointer user_data)
{
  NuvashaLauncherContentPage *self = NUVASHALAUNCHER_CONTENT_PAGE (user_data);
  PlanRun *plan = g_object_get_data (G_OBJECT (source), "nuvashalauncher-plan");
  const char *response =
    adw_alert_dialog_choose_finish (ADW_ALERT_DIALOG (source), result);

  if (plan == NULL)
    {
      g_object_unref (self);
      return;
    }

  if (g_strcmp0 (response, "install") != 0 || plan->page == NULL)
    {
      plan_free (plan);
      g_object_unref (self);
      return;
    }

  {
    g_autofree char *message =
      g_strdup_printf (_("%s is being installed"), plan->title);

    show_toast (self, message);
  }

  content_install_start_fetch (self, plan->files);
  plan->files = NULL; /* the fetch owns them now */
  plan_free (plan);
  g_object_unref (self);
}

static void
show_plan (NuvashaLauncherContentPage *self, PlanRun *plan)
{
  /* An update of the whole list was confirmed once, as a whole, and direct
     version-picker downloads start immediately without a confirmation dialog. */
  if (self->install_model->updating || plan->skip_confirm)
    {
      ContentInstallFinishedFunc cb = plan->on_finished;
      gpointer data = plan->on_finished_data;
      GDestroyNotify destroy = plan->on_finished_destroy;

      plan->on_finished = NULL;
      plan->on_finished_data = NULL;
      plan->on_finished_destroy = NULL;

      content_install_start_fetch_with_callback (self, plan->files, plan->cancellable, cb, data, destroy);
      plan->files = NULL; /* the fetch owns them now */
      plan_free (plan);
      return;
    }

  {
    const char *action = _("Install");
    /* The name Modrinth writes already holds the version: "Xaero's
       Minimap 26.6.0". */
    const char *title = plan->title != NULL ? plan->title : "the file";
       g_autofree char *heading =
       g_strdup_printf (_("%s “%s”"),
                         action == NULL ? _("Install") : action, title);
     g_autofree char *body = plan_text (self, plan);
    AdwAlertDialog *alert =
      ADW_ALERT_DIALOG (adw_alert_dialog_new (heading, body));

    adw_alert_dialog_set_heading_use_markup (alert, FALSE);
    adw_alert_dialog_set_body_use_markup (alert, FALSE);
     adw_alert_dialog_add_response (alert, "cancel", _("Cancel"));
     adw_alert_dialog_add_response (alert, "install",
                                   action == NULL ? _("Install") : action);
    adw_alert_dialog_set_response_appearance (alert, "install",
                                              ADW_RESPONSE_SUGGESTED);
    adw_alert_dialog_set_default_response (alert, "cancel");
    adw_alert_dialog_set_close_response (alert, "cancel");

    g_object_set_data (G_OBJECT (alert), "nuvashalauncher-plan", plan);
    adw_alert_dialog_choose (alert, GTK_WIDGET (self), NULL, on_plan_chosen,
                             g_object_ref (self));
  }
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
  if (exact != NULL && *exact->project_id != '\0' && g_strcmp0 (exact->version_id, required) == 0 &&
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
    {
      /* This one is required by what was asked for, which is what the
         confirmation lists apart from the file itself. */
      file->required = TRUE;
      g_ptr_array_add (plan->files, file);
    }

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

static void
start_plan_internal (NuvashaLauncherContentPage *self,
                     NuvashaLauncherCatalogVersion *version,
                     const char *title,
                     const char *replaces,
                     gboolean disabled,
                     gboolean skip_confirm,
                     ContentInstallFinishedFunc on_finished,
                     gpointer user_data,
                     GDestroyNotify destroy_data)
{
  PlanRun *plan = g_new0 (PlanRun, 1);

  plan->page = self;
  g_object_add_weak_pointer (G_OBJECT (self), (gpointer *) &plan->page);
  plan->version = version; /* the plan owns it from here */
  plan->title = g_strdup (title);
  if (replaces == NULL)
    {
      NuvashaLauncherContentFile *installed = installed_project_file (self,
                                                           version->project_id);

      replaces = installed != NULL ? installed->path : NULL;
      disabled = installed != NULL && !installed->enabled;
    }
  plan->replaces = replaces != NULL ? g_strdup (replaces) : NULL;
  plan->stays_disabled = disabled;
  plan->skip_confirm = skip_confirm;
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
  if (skip_confirm)
    plan->cancellable = nuvashalauncher_downloads_ref_active_cancellable (
      "content", version->version_id);
  if (plan->cancellable == NULL)
    plan->cancellable = g_object_ref (self->browse.model->cancellable);
  plan->children_cancellable = g_cancellable_new ();
  plan->cancel_handler = g_cancellable_connect (
    plan->cancellable, G_CALLBACK (on_plan_outer_cancelled),
    plan->children_cancellable, NULL);

  if (!plan_take (plan, version))
    {
      plan_free (plan);
      return;
    }

  /* Show the plan first: the file itself is listed in it, and only the
   * fetch writes anything to the folder. */
  plan_next (plan);
}

/* The install of one version and of everything it requires. */
void
start_plan (NuvashaLauncherContentPage *self, NuvashaLauncherCatalogVersion *version,
            const char *title, const char *replaces, gboolean disabled)
{
  start_plan_internal (self, version, title, replaces, disabled,
                       FALSE, NULL, NULL, NULL);
}

void
start_plan_direct (NuvashaLauncherContentPage *self,
                   NuvashaLauncherCatalogVersion *version,
                   const char *title,
                   ContentInstallFinishedFunc on_finished,
                   gpointer user_data,
                   GDestroyNotify destroy_data)
{
  start_plan_internal (self, version, title, NULL, FALSE,
                       TRUE, on_finished, user_data, destroy_data);
}

