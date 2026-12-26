/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "content-page-install-private.h"
#include "curseforge/curseforge.h"
#include "util/i18n.h"
#include "modrinth/modrinth.h"
#include "util/task.h"

/* ---------------------------------------------------------- *
 * The batch install plan for multiple selected items
 * ---------------------------------------------------------- */

typedef struct {
  NuvashaLauncherCatalogDependency *dep;
  gboolean is_curseforge;
} BatchQueuedDep;

static void
batch_queued_dep_free (BatchQueuedDep *q)
{
  if (q == NULL)
    return;
  nuvashalauncher_catalog_dependency_free (q->dep);
  g_free (q);
}

static BatchQueuedDep *
batch_queued_dep_new (NuvashaLauncherCatalogDependency *dep, gboolean is_curseforge)
{
  BatchQueuedDep *q = g_new0 (BatchQueuedDep, 1);
  q->dep = nuvashalauncher_catalog_dependency_copy (dep);
  q->is_curseforge = is_curseforge;
  return q;
}

static NuvashaLauncherCatalogVersion *
pick_best_version (GPtrArray *versions)
{
  if (versions == NULL || versions->len == 0)
    return NULL;
  NuvashaLauncherCatalogVersion *best_dl = NULL;
  for (guint i = 0; i < versions->len; i++)
    {
      NuvashaLauncherCatalogVersion *cand = g_ptr_array_index (versions, i);
      NuvashaLauncherCatalogFile *pf = nuvashalauncher_catalog_version_primary_file (cand);
      if (pf != NULL && pf->url != NULL && pf->url[0] != '\0')
        {
          if (best_dl == NULL)
            best_dl = cand;
          if (g_strcmp0 (cand->version_type, "release") == 0)
            return cand;
        }
    }
  return best_dl != NULL ? best_dl : g_ptr_array_index (versions, 0);
}

typedef struct {
  NuvashaLauncherContentPage *page;
  GPtrArray *pending_projects;  /* NuvashaLauncherCatalogProject* */
  GPtrArray *selected_titles;   /* char* */
  GPtrArray *files;             /* InstallFile* (all files to install) */
  GPtrArray *queue;             /* BatchQueuedDep* */
  GPtrArray *dependency_titles; /* char* */
  GHashTable *seen;             /* project_id -> TRUE */
  GCancellable *cancellable;
  GCancellable *children_cancellable;
  gulong cancel_handler;
  guint in_flight;
  gboolean skip_confirm;
} BatchPlanRun;

typedef struct {
  BatchPlanRun *batch;
  gboolean use_curseforge;
} BatchDepOp;

typedef struct {
  BatchPlanRun *batch;
  NuvashaLauncherCatalogProject *project; /* borrowed from batch->pending_projects */
} BatchProjectOp;

static void batch_plan_resolve_projects (BatchPlanRun *batch);
static void batch_plan_resolve_dependencies (BatchPlanRun *batch);
static void show_batch_plan (NuvashaLauncherContentPage *self, BatchPlanRun *batch);

static void
on_batch_outer_cancelled (GCancellable *cancellable G_GNUC_UNUSED,
                          gpointer user_data)
{
  GCancellable *children = user_data;
  g_cancellable_cancel (children);
}

static void
batch_plan_free (BatchPlanRun *batch)
{
  if (batch == NULL)
    return;
  if (batch->cancellable != NULL && batch->cancel_handler != 0)
    g_cancellable_disconnect (batch->cancellable, batch->cancel_handler);
  batch->cancel_handler = 0;
  if (batch->skip_confirm)
    g_clear_object (&batch->page);
  else if (batch->page != NULL)
    g_object_remove_weak_pointer (G_OBJECT (batch->page), (gpointer *) &batch->page);
  g_clear_pointer (&batch->pending_projects, g_ptr_array_unref);
  g_clear_pointer (&batch->selected_titles, g_ptr_array_unref);
  g_clear_pointer (&batch->files, g_ptr_array_unref);
  g_clear_pointer (&batch->queue, g_ptr_array_unref);
  g_clear_pointer (&batch->dependency_titles, g_ptr_array_unref);
  g_clear_pointer (&batch->seen, g_hash_table_unref);
  g_clear_object (&batch->cancellable);
  g_clear_object (&batch->children_cancellable);
  g_free (batch);
}

static void
on_batch_project_versions_ready (GObject *source G_GNUC_UNUSED,
                                 GAsyncResult *result,
                                 gpointer user_data)
{
  BatchProjectOp *op = user_data;
  BatchPlanRun *batch = op->batch;
  NuvashaLauncherCatalogProject *current = op->project;
  NuvashaLauncherContentPage *self = batch->page;
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) versions = NULL;

  versions = nuvashalauncher_modrinth_versions_finish (result, &error);

  g_free (op);
  batch->in_flight--;

  if (self == NULL || g_cancellable_is_cancelled (batch->children_cancellable))
    {
      g_cancellable_cancel (batch->children_cancellable);
      if (batch->in_flight == 0)
        batch_plan_free (batch);
      return;
    }

  if (versions != NULL && versions->len > 0)
    {
      NuvashaLauncherCatalogVersion *version = pick_best_version (versions);
      const char *title = current->title != NULL ? current->title : version->name;

      g_ptr_array_add (batch->selected_titles, g_strdup (title));
      if (version->project_id != NULL && !g_hash_table_contains (batch->seen, version->project_id))
        g_hash_table_add (batch->seen, g_strdup (version->project_id));

      InstallFile *own = content_install_file_of (version, NULL, FALSE, current->title);
      if (own != NULL)
        g_ptr_array_add (batch->files, own);

      g_autoptr (GPtrArray) pending =
        nuvashalauncher_modrinth_resolve_install (version, NULL, NULL, NULL);
      if (pending != NULL)
        {
          for (guint i = 0; i < pending->len; i++)
            {
              NuvashaLauncherCatalogDependency *dep = g_ptr_array_index (pending, i);
              if (dep->project_id != NULL &&
                  !g_hash_table_contains (batch->seen, dep->project_id))
                {
                  g_hash_table_add (batch->seen, g_strdup (dep->project_id));
                  g_ptr_array_add (batch->queue, batch_queued_dep_new (dep, FALSE));
                }
            }
        }
    }

  if (batch->in_flight == 0)
    batch_plan_resolve_dependencies (batch);
}

static void
on_batch_cf_project_versions_ready (GObject *source G_GNUC_UNUSED,
                                    GAsyncResult *result,
                                    gpointer user_data)
{
  BatchProjectOp *op = user_data;
  BatchPlanRun *batch = op->batch;
  NuvashaLauncherCatalogProject *current = op->project;
  NuvashaLauncherContentPage *self = batch->page;
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) cf_files =
    nuvashalauncher_curseforge_files_finish (result, &error);

  g_free (op);
  batch->in_flight--;

  if (self == NULL || g_cancellable_is_cancelled (batch->children_cancellable))
    {
      g_cancellable_cancel (batch->children_cancellable);
      if (batch->in_flight == 0)
        batch_plan_free (batch);
      return;
    }

  if (cf_files != NULL && cf_files->len > 0)
    {
      /* Prefer the newest downloadable release, falling back to any downloadable file. */
      NuvashaLauncherCurseforgeFile *cf = NULL;
      NuvashaLauncherCurseforgeFile *any_dl = NULL;
      for (guint i = 0; i < cf_files->len; i++)
        {
          NuvashaLauncherCurseforgeFile *cand = g_ptr_array_index (cf_files, i);
          if (cand->download_url != NULL && cand->download_url[0] != '\0')
            {
              if (any_dl == NULL)
                any_dl = cand;
              if (cand->release_type == 1)
                {
                  cf = cand;
                  break;
                }
            }
        }
      if (cf == NULL)
        cf = any_dl != NULL ? any_dl : g_ptr_array_index (cf_files, 0);
      g_autoptr (NuvashaLauncherCatalogVersion) version =
        nuvashalauncher_curseforge_file_to_modrinth_version (cf);
      const char *title = current->title != NULL ? current->title : version->name;

      g_ptr_array_add (batch->selected_titles, g_strdup (title));
      if (version->project_id != NULL && !g_hash_table_contains (batch->seen, version->project_id))
        g_hash_table_add (batch->seen, g_strdup (version->project_id));

      InstallFile *own = content_install_file_of (version, NULL, FALSE, current->title);
      if (own != NULL)
        g_ptr_array_add (batch->files, own);

      g_autoptr (GPtrArray) pending =
        nuvashalauncher_modrinth_resolve_install (version, NULL, NULL, NULL);
      if (pending != NULL)
        {
          for (guint i = 0; i < pending->len; i++)
            {
              NuvashaLauncherCatalogDependency *dep = g_ptr_array_index (pending, i);
              if (dep->project_id != NULL &&
                  !g_hash_table_contains (batch->seen, dep->project_id))
                {
                  g_hash_table_add (batch->seen, g_strdup (dep->project_id));
                  g_ptr_array_add (batch->queue, batch_queued_dep_new (dep, TRUE));
                }
            }
        }
    }

  if (batch->in_flight == 0)
    batch_plan_resolve_dependencies (batch);
}

static void
batch_plan_resolve_projects (BatchPlanRun *batch)
{
  NuvashaLauncherContentPage *self = batch->page;
  if (self == NULL)
    {
      batch_plan_free (batch);
      return;
    }

  if (batch->pending_projects == NULL || batch->pending_projects->len == 0)
    {
      batch_plan_resolve_dependencies (batch);
      return;
    }

  /* Mark all selected projects as seen before fanning out so sibling
   * dependencies pointing to another selected project are not duplicated. */
  for (guint i = 0; i < batch->pending_projects->len; i++)
    {
      NuvashaLauncherCatalogProject *p = g_ptr_array_index (batch->pending_projects, i);
      if (p->project_id != NULL && !g_hash_table_contains (batch->seen, p->project_id))
        g_hash_table_add (batch->seen, g_strdup (p->project_id));
    }

  for (guint i = 0; i < batch->pending_projects->len; i++)
    {
      NuvashaLauncherCatalogProject *p = g_ptr_array_index (batch->pending_projects, i);
      BatchProjectOp *op = g_new0 (BatchProjectOp, 1);

      op->batch = batch;
      op->project = p;
      batch->in_flight++;

      if (p->provider == NUVASHALAUNCHER_PROVIDER_CURSEFORGE)
        {
          guint mod_id = (guint) g_ascii_strtoull (p->project_id, NULL, 10);
          const char *cf_loader = (self->type == NUVASHALAUNCHER_CONTENT_MOD) ? self->loader : NULL;
          nuvashalauncher_task_scope_release_when_done (
            nuvashalauncher_curseforge_files_async (
              mod_id, self->minecraft_version, cf_loader,
              on_batch_cf_project_versions_ready, op),
            batch->children_cancellable);
        }
      else
        {
          nuvashalauncher_task_scope_release_when_done (
            nuvashalauncher_modrinth_versions_async (
              p->project_id, self->type, self->minecraft_version, self->loader,
              on_batch_project_versions_ready, op),
            batch->children_cancellable);
        }
    }
}

static void
on_batch_dependency_versions_ready (GObject *source G_GNUC_UNUSED,
                                    GAsyncResult *result,
                                    gpointer user_data)
{
  BatchDepOp *dep_op = user_data;
  BatchPlanRun *batch = dep_op->batch;
  gboolean use_curseforge = dep_op->use_curseforge;
  g_free (dep_op);
  NuvashaLauncherContentPage *self = batch->page;
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) versions = NULL;

  if (use_curseforge)
    {
      g_autoptr (GPtrArray) cf_files =
        nuvashalauncher_curseforge_files_finish (result, &error);
      if (cf_files != NULL)
        {
          versions = g_ptr_array_new_with_free_func (
            (GDestroyNotify) nuvashalauncher_catalog_version_free);
          for (guint i = 0; i < cf_files->len; i++)
            g_ptr_array_add (versions,
                             nuvashalauncher_curseforge_file_to_modrinth_version (
                               g_ptr_array_index (cf_files, i)));
        }
    }
  else
    {
      versions = nuvashalauncher_modrinth_versions_finish (result, &error);
    }

  batch->in_flight--;

  if (self == NULL || g_cancellable_is_cancelled (batch->children_cancellable))
    {
      g_cancellable_cancel (batch->children_cancellable);
      if (batch->in_flight == 0)
        batch_plan_free (batch);
      return;
    }

  if (versions != NULL && versions->len > 0)
    {
      NuvashaLauncherCatalogVersion *version = pick_best_version (versions);
      const char *title = version->name != NULL ? version->name : version->project_id;
      NuvashaLauncherContentFile *installed =
        installed_project_file (self, version->project_id);
      const char *project_name = NULL;

      if (self->browse.model != NULL && version->project_id != NULL)
        project_name = g_hash_table_lookup (self->browse.model->project_titles,
                                            version->project_id);

      g_ptr_array_add (batch->dependency_titles, g_strdup (title));

      InstallFile *file = content_install_file_of (version,
                                           installed != NULL ? installed->path : NULL,
                                           installed != NULL && !installed->enabled,
                                           project_name);
      if (file != NULL)
        {
          file->required = TRUE;
          g_ptr_array_add (batch->files, file);
        }

      g_autoptr (GPtrArray) pending =
        nuvashalauncher_modrinth_resolve_install (version, NULL, NULL, NULL);
      if (pending != NULL)
        {
          for (guint i = 0; i < pending->len; i++)
            {
              NuvashaLauncherCatalogDependency *dep = g_ptr_array_index (pending, i);
              if (dep->project_id != NULL &&
                  !g_hash_table_contains (batch->seen, dep->project_id))
                {
                  g_hash_table_add (batch->seen, g_strdup (dep->project_id));
                  g_ptr_array_add (batch->queue, batch_queued_dep_new (dep, use_curseforge));
                }
            }
        }
    }

  batch_plan_resolve_dependencies (batch);
}

static void
batch_plan_resolve_dependencies (BatchPlanRun *batch)
{
  NuvashaLauncherContentPage *self = batch->page;
  if (self == NULL)
    {
      g_cancellable_cancel (batch->children_cancellable);
      if (batch->in_flight == 0)
        batch_plan_free (batch);
      return;
    }

  /* Drain all queued dependencies in parallel. */
  while (batch->queue->len > 0)
    {
      BatchQueuedDep *q = g_ptr_array_steal_index (batch->queue, 0);
      g_autofree char *project_id = g_strdup (q->dep->project_id);
      gboolean use_cf = q->is_curseforge;
      batch_queued_dep_free (q);

      BatchDepOp *dep_op = g_new0 (BatchDepOp, 1);
      dep_op->batch = batch;
      dep_op->use_curseforge = use_cf;

      batch->in_flight++;
      if (dep_op->use_curseforge)
        {
          guint dep_mod_id = (guint) g_ascii_strtoull (project_id, NULL, 10);
          const char *cf_loader = (self->type == NUVASHALAUNCHER_CONTENT_MOD) ? self->loader : NULL;
          nuvashalauncher_task_scope_release_when_done (
            nuvashalauncher_curseforge_files_async (
              dep_mod_id, self->minecraft_version, cf_loader,
              on_batch_dependency_versions_ready, dep_op),
            batch->children_cancellable);
        }
      else
        {
          nuvashalauncher_task_scope_release_when_done (
            nuvashalauncher_modrinth_dependency_versions_async (
              project_id, self->type, self->minecraft_version, self->loader,
              on_batch_dependency_versions_ready, dep_op),
            batch->children_cancellable);
        }
    }

  if (batch->in_flight == 0)
    {
      if (batch->skip_confirm)
        {
          content_install_start_fetch (self, batch->files);
          batch->files = NULL;
          batch_plan_free (batch);
          return;
        }
      show_batch_plan (self, batch);
    }
}

static void
on_batch_plan_chosen (GObject *source, GAsyncResult *result, gpointer user_data)
{
  NuvashaLauncherContentPage *self = NUVASHALAUNCHER_CONTENT_PAGE (user_data);
  BatchPlanRun *batch = g_object_get_data (G_OBJECT (source), "nuvashalauncher-batch-plan");
  const char *response =
    adw_alert_dialog_choose_finish (ADW_ALERT_DIALOG (source), result);

  if (batch == NULL)
    {
      g_object_unref (self);
      return;
    }

  if (g_strcmp0 (response, "install") != 0 || batch->page == NULL)
    {
      batch_plan_free (batch);
      g_object_unref (self);
      return;
    }

  nuvashalauncher_content_page_clear_selection (self);

  guint count = batch->selected_titles->len;
  g_autofree char *toast_msg = NULL;
  switch (self->type)
    {
    case NUVASHALAUNCHER_CONTENT_MOD:
      toast_msg = g_strdup_printf (ngettext ("%u mod is being installed", "%u mods are being installed", count), count);
      break;
    case NUVASHALAUNCHER_CONTENT_RESOURCE_PACK:
      toast_msg = g_strdup_printf (ngettext ("%u resource pack is being installed", "%u resource packs are being installed", count), count);
      break;
    case NUVASHALAUNCHER_CONTENT_SHADER_PACK:
      toast_msg = g_strdup_printf (ngettext ("%u shader is being installed", "%u shaders are being installed", count), count);
      break;
    case NUVASHALAUNCHER_CONTENT_DATAPACK:
      toast_msg = g_strdup_printf (ngettext ("%u datapack is being installed", "%u datapacks are being installed", count), count);
      break;
    default:
      toast_msg = g_strdup_printf (ngettext ("%u item is being installed", "%u items are being installed", count), count);
      break;
    }
  show_toast (self, toast_msg);

  content_install_start_fetch (self, batch->files);
  batch->files = NULL;
  batch_plan_free (batch);
  g_object_unref (self);
}

static void
show_batch_plan (NuvashaLauncherContentPage *self, BatchPlanRun *batch)
{
  if (batch->files == NULL || batch->files->len == 0)
    {
      batch_plan_free (batch);
      return;
    }

  guint count = batch->selected_titles->len;
  const char *heading_format = NULL;
  switch (self->type)
    {
    case NUVASHALAUNCHER_CONTENT_MOD:
      heading_format = ngettext ("Install the following mod?", "Install the following mods?", count);
      break;
    case NUVASHALAUNCHER_CONTENT_RESOURCE_PACK:
      heading_format = ngettext ("Install the following resource pack?", "Install the following resource packs?", count);
      break;
    case NUVASHALAUNCHER_CONTENT_SHADER_PACK:
      heading_format = ngettext ("Install the following shader?", "Install the following shaders?", count);
      break;
    case NUVASHALAUNCHER_CONTENT_DATAPACK:
      heading_format = ngettext ("Install the following datapack?", "Install the following datapacks?", count);
      break;
    default:
      heading_format = ngettext ("Install the following item?", "Install the following items?", count);
      break;
    }

  g_autofree char *heading = g_strdup (heading_format);

  g_autoptr (GString) body = g_string_new (NULL);
  for (guint i = 0; i < batch->selected_titles->len; i++)
    {
      const char *title = g_ptr_array_index (batch->selected_titles, i);
      g_string_append_printf (body, "%s\n", title);
    }

  if (batch->dependency_titles->len > 0)
    {
      g_string_append_printf (body, "\n%s\n", _("Dependencies:"));
      for (guint i = 0; i < batch->dependency_titles->len; i++)
        {
          const char *title = g_ptr_array_index (batch->dependency_titles, i);
          g_string_append_printf (body, "%s\n", title);
        }
    }

  while (body->len > 0 && body->str[body->len - 1] == '\n')
    g_string_truncate (body, body->len - 1);

  AdwAlertDialog *alert =
    ADW_ALERT_DIALOG (adw_alert_dialog_new (heading, body->str));

  adw_alert_dialog_set_heading_use_markup (alert, FALSE);
  adw_alert_dialog_set_body_use_markup (alert, FALSE);
  adw_alert_dialog_add_response (alert, "cancel", _("Cancel"));
  adw_alert_dialog_add_response (alert, "install", _("Install"));
  adw_alert_dialog_set_response_appearance (alert, "install",
                                            ADW_RESPONSE_SUGGESTED);
  adw_alert_dialog_set_default_response (alert, "cancel");
  adw_alert_dialog_set_close_response (alert, "cancel");

  g_object_set_data (G_OBJECT (alert), "nuvashalauncher-batch-plan", batch);
  adw_alert_dialog_choose (alert, GTK_WIDGET (self), NULL, on_batch_plan_chosen,
                           g_object_ref (self));
}

void
nuvashalauncher_content_page_start_batch_plan (NuvashaLauncherContentPage *self,
                                               GPtrArray *projects)
{
  if (self == NULL || projects == NULL || projects->len == 0)
    {
      if (projects != NULL)
        g_ptr_array_unref (projects);
      return;
    }

  BatchPlanRun *batch = g_new0 (BatchPlanRun, 1);
  batch->page = self;
  g_object_add_weak_pointer (G_OBJECT (self), (gpointer *) &batch->page);
  batch->pending_projects = projects;
  batch->selected_titles = g_ptr_array_new_with_free_func (g_free);
  batch->files = g_ptr_array_new_with_free_func ((GDestroyNotify) content_install_file_free);
  batch->queue = g_ptr_array_new_with_free_func ((GDestroyNotify) batch_queued_dep_free);
  batch->dependency_titles = g_ptr_array_new_with_free_func (g_free);
  batch->seen = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  batch->children_cancellable = g_cancellable_new ();
  if (self->browse.model != NULL && self->browse.model->cancellable != NULL)
    {
      batch->cancellable = g_object_ref (self->browse.model->cancellable);
      batch->cancel_handler = g_cancellable_connect (
        batch->cancellable, G_CALLBACK (on_batch_outer_cancelled),
        batch->children_cancellable, NULL);
    }

  batch_plan_resolve_projects (batch);
}

void
nuvashalauncher_content_page_start_update_batch (NuvashaLauncherContentPage *self,
                                                 GPtrArray *items)
{
  if (self == NULL || items == NULL || items->len == 0)
    {
      if (self != NULL)
        update_batch_next (self);
      return;
    }

  BatchPlanRun *batch = g_new0 (BatchPlanRun, 1);
  batch->page = g_object_ref (self);
  batch->selected_titles = g_ptr_array_new_with_free_func (g_free);
  batch->files = g_ptr_array_new_with_free_func ((GDestroyNotify) content_install_file_free);
  batch->queue = g_ptr_array_new_with_free_func ((GDestroyNotify) batch_queued_dep_free);
  batch->dependency_titles = g_ptr_array_new_with_free_func (g_free);
  batch->seen = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  batch->skip_confirm = TRUE;
  batch->children_cancellable = g_cancellable_new ();
  if (self->installed.update_cancellable != NULL)
    {
      batch->cancellable = g_object_ref (self->installed.update_cancellable);
      batch->cancel_handler = g_cancellable_connect (
        batch->cancellable, G_CALLBACK (on_batch_outer_cancelled),
        batch->children_cancellable, NULL);
    }

  /* Mark all updated projects as seen before collecting their required
   * dependencies so mutual dependencies are not fetched twice. */
  for (guint i = 0; i < items->len; i++)
    {
      ContentUpdateItem *item = g_ptr_array_index (items, i);
      if (item->version != NULL && item->version->project_id != NULL &&
          !g_hash_table_contains (batch->seen, item->version->project_id))
        g_hash_table_add (batch->seen, g_strdup (item->version->project_id));
    }

  for (guint i = 0; i < items->len; i++)
    {
      ContentUpdateItem *item = g_ptr_array_index (items, i);
      if (item->version == NULL)
        continue;

      InstallFile *own = content_install_file_of (item->version, item->path,
                                          item->disabled, item->title);
      if (own != NULL)
        g_ptr_array_add (batch->files, own);

      g_autoptr (GPtrArray) pending =
        nuvashalauncher_modrinth_resolve_install (item->version, NULL, NULL, NULL);
      if (pending != NULL)
        {
          for (guint j = 0; j < pending->len; j++)
            {
              NuvashaLauncherCatalogDependency *dep = g_ptr_array_index (pending, j);
              if (dep->project_id != NULL &&
                  !g_hash_table_contains (batch->seen, dep->project_id) &&
                  installed_project_file (self, dep->project_id) == NULL)
                {
                  g_hash_table_add (batch->seen, g_strdup (dep->project_id));
                  g_ptr_array_add (batch->queue, batch_queued_dep_new (
                    dep, item->version->provider == NUVASHALAUNCHER_PROVIDER_CURSEFORGE));
                }
            }
        }
    }

  batch_plan_resolve_dependencies (batch);
}
