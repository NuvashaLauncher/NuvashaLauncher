/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "content-page-private.h"
#include "content/content-index.h"
#include "content/content-files-private.h"
#include "util/task.h"
#include "util/settings.h"
#include "util/i18n.h"

/* Single and bulk deletion of installed content, including dependent cleanup. */

static gboolean
file_matches_dependency_id (const NuvashaLauncherContentFile *provider, const char *dep)
{
  if (provider == NULL || dep == NULL || *dep == '\0')
    return FALSE;

  if (provider->project_id != NULL && *provider->project_id != '\0' &&
      g_strcmp0 (dep, provider->project_id) == 0)
    return TRUE;

  if (provider->local_id != NULL && *provider->local_id != '\0' &&
      g_strcmp0 (dep, provider->local_id) == 0)
    return TRUE;

  if (provider->provided_ids != NULL)
    {
      for (guint i = 0; i < provider->provided_ids->len; i++)
        {
          const char *alias = g_ptr_array_index (provider->provided_ids, i);
          if (alias != NULL && *alias != '\0' && g_strcmp0 (dep, alias) == 0)
            return TRUE;
        }
    }

  return FALSE;
}

static gboolean
file_depends_on (const NuvashaLauncherContentFile *candidate,
                 const NuvashaLauncherContentFile *provider)
{
  if (candidate == NULL || provider == NULL || candidate == provider ||
      candidate->required_dependencies == NULL)
    return FALSE;

  for (guint i = 0; i < candidate->required_dependencies->len; i++)
    {
      const char *dep = g_ptr_array_index (candidate->required_dependencies, i);
      if (file_matches_dependency_id (provider, dep))
        return TRUE;
    }

  return FALSE;
}

/* Returns borrowed NuvashaLauncherContentFile* pointers for every installed
 * file that directly or transitively depends on @target. */
GPtrArray *
nuvashalauncher_content_page_find_dependents (NuvashaLauncherContentPage *self,
                                              NuvashaLauncherContentFile *target)
{
  GPtrArray *result = g_ptr_array_new ();

  if (self == NULL || target == NULL || self->installed.files == NULL)
    return result;

  g_autoptr (GHashTable) seen = g_hash_table_new (g_direct_hash, g_direct_equal);
  g_hash_table_add (seen, target);

  g_autoptr (GPtrArray) queue = g_ptr_array_new ();
  g_ptr_array_add (queue, target);

  for (guint q = 0; q < queue->len; q++)
    {
      NuvashaLauncherContentFile *provider = g_ptr_array_index (queue, q);

      for (guint i = 0; i < self->installed.files->len; i++)
        {
          NuvashaLauncherContentFile *candidate =
            g_ptr_array_index (self->installed.files, i);

          if (g_hash_table_contains (seen, candidate))
            continue;

          if (file_depends_on (candidate, provider))
            {
              g_hash_table_add (seen, candidate);
              g_ptr_array_add (result, candidate);
              g_ptr_array_add (queue, candidate);
            }
        }
    }

  return result;
}

static void
remove_installed_file_by_path (NuvashaLauncherContentPage *self, const char *target_path)
{
  if (target_path == NULL || self->installed.files == NULL)
    return;

  if (self->instance != NULL)
    {
      g_autofree char *directory = content_page_base_directory (self);
      g_autofree char *filename = g_path_get_basename (target_path);
      if (directory != NULL)
        nuvashalauncher_task_scope_unref_when_done (
          nuvashalauncher_content_index_remove_async (directory, self->type,
                                                      filename, NULL, NULL));
    }

  for (guint i = 0; i < self->installed.files->len; i++)
    {
      NuvashaLauncherContentFile *file =
        g_ptr_array_index (self->installed.files, i);

      if (g_strcmp0 (file->path, target_path) == 0)
        {
          nuvashalauncher_content_page_remove_installed_item (self, target_path);

          g_ptr_array_remove_index (self->installed.files, i);
          if (self->installed.status != NULL)
            gtk_widget_set_visible (GTK_WIDGET (self->installed.status),
                                    self->installed.files->len == 0);
          if (self->installed.scroller != NULL)
            gtk_widget_set_visible (GTK_WIDGET (self->installed.scroller),
                                    self->installed.files->len != 0);
          break;
        }
    }
}

typedef struct {
  NuvashaLauncherContentPage *page;
  char *deleted_path;
  GPtrArray *dependent_paths;
  GPtrArray *removed_dependents;
  GError *error;
} DeleteDependentsData;

static void
delete_dependents_data_free (DeleteDependentsData *data)
{
  g_clear_object (&data->page);
  g_free (data->deleted_path);
  g_clear_pointer (&data->dependent_paths, g_ptr_array_unref);
  g_clear_pointer (&data->removed_dependents, g_ptr_array_unref);
  g_clear_error (&data->error);
  g_free (data);
}

static void
delete_dependents_thread (GTask *task,
                          gpointer source_object G_GNUC_UNUSED,
                          gpointer task_data,
                          GCancellable *cancellable G_GNUC_UNUSED)
{
  DeleteDependentsData *data = task_data;

  for (guint i = 0; i < data->dependent_paths->len; i++)
    {
      const char *dependent = g_ptr_array_index (data->dependent_paths, i);
      g_autoptr (GError) dependent_error = NULL;

      if (!nuvashalauncher_content_remove_file (dependent, &dependent_error))
        {
          data->error = g_steal_pointer (&dependent_error);
          break;
        }
      g_ptr_array_add (data->removed_dependents, g_strdup (dependent));
    }

  g_task_return_boolean (task, data->error == NULL);
}

static void
finish_delete_ui (NuvashaLauncherContentPage *self,
                  const char *path,
                  GPtrArray *removed_dependents,
                  GError *dependent_error)
{
  if (dependent_error != NULL)
    show_error (self, _("A dependent mod cannot be deleted"), dependent_error);

  show_toast (self, _("Deleted"));
  /* An identification request may still refer to one of the rows. Stop
     it before releasing the file it borrowed; the other rows remain in
     place and are not rebuilt. */
  if (self->installed.scan != NULL)
    {
      g_cancellable_cancel (self->installed.scan);
      g_clear_object (&self->installed.scan);
      self->installed.scan = g_cancellable_new ();
    }
  self->installed.identifying = FALSE;

  for (guint i = 0; removed_dependents != NULL && i < removed_dependents->len; i++)
    remove_installed_file_by_path (self,
                                   g_ptr_array_index (removed_dependents, i));
  remove_installed_file_by_path (self, path);
}

static void
on_delete_dependents_ready (GObject *source G_GNUC_UNUSED,
                            GAsyncResult *result,
                            gpointer user_data)
{
  DeleteDependentsData *data = user_data;

  (void) g_task_propagate_boolean (G_TASK (result), NULL);
  if (data->page->installed.files != NULL && data->page->toasts != NULL)
    finish_delete_ui (data->page, data->deleted_path,
                      data->removed_dependents, data->error);
  delete_dependents_data_free (data);
}

static void
on_deleted (GObject *source, GAsyncResult *result, gpointer user_data)
{
  NuvashaLauncherContentPage *self = NUVASHALAUNCHER_CONTENT_PAGE (user_data);
  const char *path = g_object_get_data (G_OBJECT (source), "nuvashalauncher-path");
  g_autoptr (GError) error = NULL;

  if (!nuvashalauncher_content_delete_finish (G_FILE (source), result, &error))
    show_error (self, _("The file cannot be deleted"), error);
  else if (self->installed.files != NULL)
    {
      g_autoptr (GPtrArray) dependent_paths =
        g_ptr_array_new_with_free_func (g_free);
      g_autoptr (GPtrArray) removed_dependents =
        g_ptr_array_new_with_free_func (g_free);
      g_autoptr (NuvashaLauncherSettings) settings = nuvashalauncher_settings_new ();
      NuvashaLauncherContentFile *deleted = NULL;

      for (guint i = 0; i < self->installed.files->len; i++)
        {
          NuvashaLauncherContentFile *candidate =
            g_ptr_array_index (self->installed.files, i);

          if (g_strcmp0 (candidate->path, path) == 0)
            {
              deleted = candidate;
              break;
            }
        }

      if (deleted != NULL)
        {
          g_autoptr (GPtrArray) deps =
            nuvashalauncher_content_page_find_dependents (self, deleted);
          for (guint i = 0; i < deps->len; i++)
            {
              NuvashaLauncherContentFile *other = g_ptr_array_index (deps, i);
              g_ptr_array_add (dependent_paths, g_strdup (other->path));
            }
        }

      if (nuvashalauncher_settings_get_delete_dependents (settings) &&
          dependent_paths->len > 0)
        {
          DeleteDependentsData *data = g_new0 (DeleteDependentsData, 1);
          g_autoptr (GTask) task = NULL;

          data->page = g_object_ref (self);
          data->deleted_path = g_strdup (path);
          data->dependent_paths = g_ptr_array_ref (dependent_paths);
          data->removed_dependents = g_ptr_array_new_with_free_func (g_free);

          task = g_task_new (NULL, NULL, on_delete_dependents_ready, data);
          g_task_set_task_data (task, data, NULL);
          g_task_run_in_thread (task, delete_dependents_thread);
          g_object_unref (self);
          return;
        }

      for (guint i = 0; i < dependent_paths->len; i++)
        {
          const char *dependent = g_ptr_array_index (dependent_paths, i);
          NuvashaLauncherContentFile *dependent_file = NULL;
          gboolean changed = FALSE;

          for (guint j = 0; j < self->installed.files->len; j++)
            {
              NuvashaLauncherContentFile *candidate =
                g_ptr_array_index (self->installed.files, j);

              if (g_strcmp0 (candidate->path, dependent) == 0)
                {
                  dependent_file = candidate;
                  break;
                }
            }

          if (dependent_file != NULL)
            /* Use the same operation as a user pressing the switch.
             * In particular, this performs the filesystem rename and
             * updates the item map and bound view state together. */
            changed = !dependent_file->enabled ||
                      nuvashalauncher_content_page_toggle_file (self, dependent_file);

          if (!changed)
            {
              show_error (self, _("The file cannot be renamed"), NULL);
              break;
            }
        }

      finish_delete_ui (self, path, removed_dependents, NULL);
    }

  g_object_unref (self);
}

/* Handle the confirmation result. The path was copied onto the
 * alert, so a list that is read again while it is up cannot leave it
 * pointing at a file that is gone. */
static void
on_delete_chosen (GObject *source, GAsyncResult *result, gpointer user_data)
{
  NuvashaLauncherContentPage *self = NUVASHALAUNCHER_CONTENT_PAGE (user_data);
  const char *path = g_object_get_data (G_OBJECT (source), "nuvashalauncher-path");
  const char *response =
    adw_alert_dialog_choose_finish (ADW_ALERT_DIALOG (source), result);
  g_autoptr (GFile) target = NULL;

  if (path == NULL || g_strcmp0 (response, "confirm") != 0 ||
      !content_page_can_edit (self))
    {
      g_object_unref (self);
      return;
    }

  target = g_file_new_for_path (path);
  g_object_set_data_full (G_OBJECT (target), "nuvashalauncher-path",
                          g_strdup (path), g_free);
  /* Deleting is a system call on the file and goes through GIO off the
     main loop; the ref on the page travels to on_deleted(). */
  nuvashalauncher_content_delete_async (target, G_PRIORITY_DEFAULT, NULL, on_deleted,
                                        self);
}

/* The trash button asks first, then deletes the file for good. */
void
nuvashalauncher_content_page_delete_file (NuvashaLauncherContentPage *self,
                                          NuvashaLauncherContentFile *file)
{
  g_autofree char *heading = NULL;
  g_autofree char *body = NULL;
  g_autoptr (GString) dependents = g_string_new (NULL);
  const char *title = NULL;
  AdwAlertDialog *alert = NULL;

  if (file == NULL || !content_page_can_edit (self))
    return;

  title = nuvashalauncher_content_page_file_display_name (file);
  if (title == NULL || *title == '\0')
    title = file->filename;

  {
    g_autoptr (GPtrArray) deps =
      nuvashalauncher_content_page_find_dependents (self, file);
    for (guint i = 0; i < deps->len; i++)
      {
        NuvashaLauncherContentFile *other = g_ptr_array_index (deps, i);
        const char *other_title = nuvashalauncher_content_page_file_display_name (other);

        if (dependents->len > 0)
          g_string_append_c (dependents, '\n');
        g_string_append (dependents, other_title);
      }
  }

  heading = g_strdup_printf (_("Delete “%s”?"), title);
  if (dependents->len > 0)
    body = g_strdup_printf (
      _("The following mods depend on %s:\n%s"), title, dependents->str);
  else
    body = NULL;

  alert = ADW_ALERT_DIALOG (adw_alert_dialog_new (heading, body));
  if (body == NULL)
    adw_alert_dialog_set_body (alert, "");
  adw_alert_dialog_set_heading_use_markup (alert, FALSE);
  adw_alert_dialog_set_body_use_markup (alert, FALSE);
  adw_alert_dialog_add_response (alert, "cancel", _("Cancel"));
  adw_alert_dialog_add_response (alert, "confirm", _("Delete"));
  adw_alert_dialog_set_response_appearance (alert, "confirm",
                                            ADW_RESPONSE_DESTRUCTIVE);
  adw_alert_dialog_set_default_response (alert, "cancel");
  adw_alert_dialog_set_close_response (alert, "cancel");
  g_object_set_data_full (G_OBJECT (alert), "nuvashalauncher-path",
                          g_strdup (file->path), g_free);
  adw_alert_dialog_choose (alert, GTK_WIDGET (self), NULL, on_delete_chosen,
                           g_object_ref (self));
}
