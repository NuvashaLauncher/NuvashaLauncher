/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "content-page-install-private.h"
#include "curseforge/curseforge.h"
#include "util/i18n.h"
#include "modrinth/modrinth.h"
#include "util/task.h"
#include "widgets/ui-feedback.h"

/* ---------------------------------------------------------- *
 * The batch install plan for multiple selected items
 * ---------------------------------------------------------- */

typedef struct {
  NuvashaLauncherContentPage *page;
  GPtrArray *pending_projects;  /* NuvashaLauncherCatalogProject* */
  GPtrArray *files;             /* InstallFile* (all files to install) */
  GQueue queue; /* BatchDepOp* */
  GHashTable *required;
  GHashTable *selected;
  GHashTable *numbers;
  GString *issues;
  GHashTable *seen;             /* project_id -> TRUE */
  GCancellable *cancellable;
  GCancellable *children_cancellable;
  gulong cancel_handler;
  guint in_flight;
  gboolean updating;
} BatchPlanRun;

typedef struct {
  BatchPlanRun *batch;
  gboolean use_curseforge;
  const char *project_id; /* owned by batch->seen */
  const char *version_id;
} BatchDepOp;

typedef struct {
  BatchPlanRun *batch;
  NuvashaLauncherCatalogProject *project; /* borrowed from batch->pending_projects */
} BatchProjectOp;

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
  if (batch->updating)
    g_clear_object (&batch->page);
  else if (batch->page != NULL)
    g_object_remove_weak_pointer (G_OBJECT (batch->page), (gpointer *) &batch->page);
  g_clear_pointer (&batch->pending_projects, g_ptr_array_unref);
  g_clear_pointer (&batch->files, g_ptr_array_unref);
  g_queue_clear_full (&batch->queue, g_free);
  g_hash_table_unref (batch->required);
  g_hash_table_unref (batch->selected);
  g_hash_table_unref (batch->numbers);
  g_string_free (batch->issues, TRUE);
  g_clear_pointer (&batch->seen, g_hash_table_unref);
  g_clear_object (&batch->cancellable);
  g_clear_object (&batch->children_cancellable);
  g_free (batch);
}

/* A cancelled batch is released by its last outstanding request. */
static gboolean
batch_request_completed (BatchPlanRun *batch)
{
  batch->in_flight--;
  if (batch->page != NULL && !g_cancellable_is_cancelled (batch->children_cancellable))
    return TRUE;

  g_cancellable_cancel (batch->children_cancellable);
  if (batch->in_flight == 0)
    batch_plan_free (batch);
  return FALSE;
}

static void
batch_require (BatchPlanRun *batch, const char *project, const char *version)
{
  if (project == NULL || version == NULL)
    return;
  const char *previous = g_hash_table_lookup (batch->required, project);
  if (previous != NULL && !g_str_equal (previous, version))
    g_string_append_printf (batch->issues, _("%s requires both %s and %s.\n"), project, previous, version);
  else
    g_hash_table_replace (batch->required, g_strdup (project), g_strdup (version));
}

static gboolean
batch_check_selection (BatchPlanRun *batch)
{
  GHashTableIter iter;
  gpointer key, value;
  g_hash_table_iter_init (&iter, batch->required);
  while (g_hash_table_iter_next (&iter, &key, &value))
    {
      const char *selected = g_hash_table_lookup (batch->selected, key);
      if (g_strcmp0 (selected, value) != 0 && g_strcmp0 (g_hash_table_lookup (batch->numbers, key), value) != 0)
        g_string_append_printf (batch->issues, _("%s needs version %s.\n"), (char *) key, (char *) value);
    }
  if (batch->issues->len == 0)
    return TRUE;

  g_string_append (batch->issues, _("Change the selection and try again."));
  AdwAlertDialog *dialog = ADW_ALERT_DIALOG (adw_alert_dialog_new (
    _("Cannot Install Selection"), batch->issues->str));
  adw_alert_dialog_add_response (dialog, "close", _("Close"));
  adw_dialog_present (ADW_DIALOG (dialog), GTK_WIDGET (batch->page));
  if (batch->updating)
    nuvashalauncher_content_page_update_failed (batch->page, FALSE);
  return FALSE;
}

static void
batch_queue_dependencies (BatchPlanRun *batch, NuvashaLauncherCatalogVersion *version,
                          gboolean skip_installed)
{
  if (version->project_id != NULL)
    {
      g_hash_table_replace (batch->selected, g_strdup (version->project_id), g_strdup (version->version_id));
      g_hash_table_replace (batch->numbers, g_strdup (version->project_id), g_strdup (version->version_number));
    }
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) pending = nuvashalauncher_modrinth_resolve_install (version, &error);
  if (error != NULL)
    {
      g_debug ("Dependency resolution failed: %s", error->message);
      g_string_append_printf (batch->issues, _("Could not identify a required dependency of %s.\n"),
                              version->name ? version->name : version->version_id);
    }
  for (guint i = 0; pending != NULL && i < pending->len; i++)
    {
      NuvashaLauncherCatalogDependency *dep = g_ptr_array_index (pending, i);
      batch_require (batch, dep->project_id, dep->version_id);
      g_autofree char *id = dep->project_id ? g_strdup (dep->project_id)
                                            : g_strconcat ("version:", dep->version_id, NULL);
      if (g_hash_table_contains (batch->seen, id))
        continue;
      if (skip_installed && dep->project_id != NULL && dep->version_id == NULL &&
          installed_project_file (batch->page, dep->project_id) != NULL)
        continue;
      BatchDepOp *op = g_new0 (BatchDepOp, 1);
      op->batch = batch;
      op->use_curseforge = version->provider == NUVASHALAUNCHER_PROVIDER_CURSEFORGE;
      if (dep->project_id != NULL)
        op->project_id = id;
      else
        op->version_id = id + strlen ("version:");
      g_hash_table_add (batch->seen, g_steal_pointer (&id));
      g_queue_push_tail (&batch->queue, op);
    }
}

static void
batch_add_project (BatchPlanRun *batch, NuvashaLauncherCatalogProject *current,
                   NuvashaLauncherCatalogVersion *version)
{
  const char *title = current->title != NULL ? current->title : version->name;

  if (version->project_id != NULL && !g_hash_table_contains (batch->seen, version->project_id))
    g_hash_table_add (batch->seen, g_strdup (version->project_id));

  InstallFile *own = content_install_file_of (version, NULL, FALSE, current->title);
  if (own != NULL)
    g_ptr_array_add (batch->files, own);
  else
    g_string_append_printf (batch->issues, _("Missing file for %s.\n"), title);
  batch_queue_dependencies (batch, version, TRUE);
}

static void
on_batch_project_versions_ready (GObject *source G_GNUC_UNUSED,
                                 GAsyncResult *result,
                                 gpointer user_data)
{
  BatchProjectOp *op = user_data;
  BatchPlanRun *batch = op->batch;
  NuvashaLauncherCatalogProject *current = op->project;
  gboolean curseforge = current->provider == NUVASHALAUNCHER_PROVIDER_CURSEFORGE;
  g_autoptr (GPtrArray) versions = content_versions_finish (result, curseforge, NULL);

  g_free (op);
  if (!batch_request_completed (batch))
    return;

  NuvashaLauncherCatalogVersion *version = content_pick_version (versions, NULL);
  if (version != NULL)
    batch_add_project (batch, current, version);
  else
    g_string_append_printf (batch->issues, _("No compatible version of %s was found.\n"), current->title);

  if (batch->in_flight == 0)
    batch_plan_resolve_dependencies (batch);
}

static void
batch_plan_resolve_projects (BatchPlanRun *batch)
{
  NuvashaLauncherContentPage *self = batch->page;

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
              on_batch_project_versions_ready, op),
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

static gboolean
dependency_installed (BatchPlanRun *batch, NuvashaLauncherCatalogVersion *version)
{
  if (!version || !version->project_id)
    return FALSE;
  NuvashaLauncherContentFile *existing = installed_project_file (batch->page, version->project_id);
  if (!existing || !existing->version_id || g_strcmp0 (existing->version_id, version->version_id))
    return FALSE;
  g_hash_table_replace (batch->selected, g_strdup (version->project_id), g_strdup (version->version_id));
  g_hash_table_replace (batch->numbers, g_strdup (version->project_id), g_strdup (existing->version_number));
  return TRUE;
}

static void
on_batch_dependency_versions_ready (GObject *source G_GNUC_UNUSED,
                                    GAsyncResult *result,
                                    gpointer user_data)
{
  g_autofree BatchDepOp *dep_op = user_data;
  BatchPlanRun *batch = dep_op->batch;
  NuvashaLauncherContentPage *self = batch->page;
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) versions = NULL;
  g_autoptr (NuvashaLauncherCatalogVersion) exact = NULL;
  if (dep_op->project_id != NULL)
    versions = content_versions_finish (result, dep_op->use_curseforge, &error);
  else
    exact = nuvashalauncher_modrinth_version_by_hash_finish (result, &error);

  if (!batch_request_completed (batch))
    return;

  const char *required = dep_op->project_id ? g_hash_table_lookup (batch->required, dep_op->project_id)
                                           : dep_op->version_id;
  NuvashaLauncherCatalogVersion *version = content_pick_version (versions, required);
  if (exact != NULL && exact->project_id != NULL && g_strcmp0 (exact->version_id, required) == 0 &&
      nuvashalauncher_modrinth_version_fits (exact, self->type, self->minecraft_version, self->loader))
    {
      batch_require (batch, exact->project_id, required);
      if (!g_hash_table_contains (batch->seen, exact->project_id))
        {
          g_hash_table_add (batch->seen, g_strdup (exact->project_id));
          version = exact;
        }
      else
        {
          batch_plan_resolve_dependencies (batch);
          return;
        }
    }
  if (dependency_installed (batch, version))
    {
      batch_plan_resolve_dependencies (batch);
      return;
    }
  if (version == NULL)
    g_string_append_printf (batch->issues, _("Required dependency unavailable: %s\n"),
                            dep_op->project_id ? dep_op->project_id : required);
  else
    {
      const char *title = version->name != NULL ? version->name : version->project_id;
      NuvashaLauncherContentFile *installed =
        installed_project_file (self, version->project_id);
      const char *project_name = NULL;

      if (self->browse.model != NULL && version->project_id != NULL)
        project_name = g_hash_table_lookup (self->browse.model->project_titles,
                                            version->project_id);

      InstallFile *file = content_install_file_of (version,
                                           NULL,
                                           installed != NULL && !installed->enabled,
                                           project_name);
      if (file != NULL)
        {
          file->dependency = TRUE;
          g_ptr_array_add (batch->files, file);
        }
      else
        g_string_append_printf (batch->issues, _("Missing file for %s.\n"), title);

      batch_queue_dependencies (batch, version, TRUE);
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
  BatchDepOp *dep_op;
  while ((dep_op = g_queue_pop_head (&batch->queue)) != NULL)
    {
      const char *project_id = dep_op->project_id;
      batch->in_flight++;
      if (project_id == NULL && !dep_op->use_curseforge)
        nuvashalauncher_task_scope_release_when_done (
          nuvashalauncher_modrinth_version_by_id_async (dep_op->version_id,
                                                        on_batch_dependency_versions_ready, dep_op),
          batch->children_cancellable);
      else if (project_id == NULL)
        {
          g_string_append_printf (batch->issues, _("Unknown project for file %s.\n"), dep_op->version_id);
          batch->in_flight--;
          g_free (dep_op);
        }
      else if (dep_op->use_curseforge)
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
      if (!batch_check_selection (batch))
        {
          batch_plan_free (batch);
          return;
        }
      show_batch_plan (self, batch);
    }
}

static void
batch_review_finished (gboolean accepted, gpointer data)
{
  BatchPlanRun *batch = data;
  NuvashaLauncherContentPage *self = batch->page;
  if (self && accepted && !g_cancellable_is_cancelled (batch->children_cancellable))
    {
      if (!batch->updating)
        nuvashalauncher_content_page_clear_selection (self);
      else if (self->installed.sidebar_spinner)
        {
          gtk_widget_set_tooltip_text (self->installed.sidebar_spinner, _("Installing"));
          gtk_widget_set_visible (self->installed.sidebar_spinner, TRUE);
        }
      content_install_start_fetch (self, g_steal_pointer (&batch->files), batch->updating,
                                   batch->updating ? batch->cancellable : NULL, NULL, NULL, NULL);
    }
  else if (self && batch->updating && self->installed.update_cancellable == batch->cancellable)
    nuvashalauncher_content_page_update_failed (self, FALSE);
  batch_plan_free (batch);
}

static void
show_batch_plan (NuvashaLauncherContentPage *self, BatchPlanRun *batch)
{
  if (batch->updating && self->installed.sidebar_spinner)
    gtk_widget_set_visible (self->installed.sidebar_spinner, FALSE);
  content_review_files (self, batch->files, batch->updating, TRUE, batch_review_finished, batch);
}

static BatchPlanRun *
batch_plan_new (NuvashaLauncherContentPage *self, gboolean updating)
{
  BatchPlanRun *batch = g_new0 (BatchPlanRun, 1);
  batch->updating = updating;
  batch->page = self;
  if (updating)
    g_object_ref (self);
  else
    g_object_add_weak_pointer (G_OBJECT (self), (gpointer *) &batch->page);

  batch->files = g_ptr_array_new_with_free_func ((GDestroyNotify) content_install_file_free);
  batch->required = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);
  batch->numbers = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);
  batch->selected = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);
  batch->issues = g_string_new (NULL);
  batch->seen = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  batch->children_cancellable = g_cancellable_new ();
  GCancellable *parent = updating ? self->installed.update_cancellable : self->browse.model->cancellable;
  if (parent != NULL)
    {
      batch->cancellable = g_object_ref (parent);
      batch->cancel_handler = g_cancellable_connect (
        parent, G_CALLBACK (on_batch_outer_cancelled), batch->children_cancellable, NULL);
    }
  return batch;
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

  BatchPlanRun *batch = batch_plan_new (self, FALSE);
  batch->pending_projects = projects;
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

  BatchPlanRun *batch = batch_plan_new (self, TRUE);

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
      else
        g_string_append_printf (batch->issues, _("Missing file for %s.\n"), item->title);

      batch_queue_dependencies (batch, item->version, TRUE);
    }

  batch_plan_resolve_dependencies (batch);
}
