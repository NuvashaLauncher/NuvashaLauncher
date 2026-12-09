/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "content-page-private.h"
#include "download/downloads.h"
#include "util/i18n.h"
#include "util/task.h"
#include "widgets/modrinth-browser-ui.h"
#include "widgets/ui-feedback.h"

/* Return the best available display name for a version. */
const char *
version_name_of (NuvashaLauncherModrinthVersion *version)
{
  if (version->name != NULL && *version->name != '\0')
    return version->name;

  if (version->version_number != NULL && *version->version_number != '\0')
    return version->version_number;

  return version->version_id != NULL ? version->version_id : "the file";
}

/* Format a version label with its publication date. */
static char *
version_label (NuvashaLauncherModrinthVersion *version)
{
  if (version->date_published != NULL && *version->date_published != '\0')
    {
      g_autofree char *when = g_strndup (version->date_published, 10);

      return g_strdup_printf ("%s  ·  %s", version_name_of (version), when);
    }

  return g_strdup (version_name_of (version));
}

typedef struct {
  NuvashaLauncherContentPage *page;
  char *project_title;
  AdwDialog *dialog;
  NuvashaLauncherTaskScope *operation;
  GCancellable *cancellable;
} RowVersionFetch;

static void
row_version_fetch_free (RowVersionFetch *fetch)
{
  if (fetch == NULL)
    return;
  if (fetch->page != NULL)
    g_object_remove_weak_pointer (G_OBJECT (fetch->page), (gpointer *) &fetch->page);
  if (fetch->operation != NULL)
    nuvashalauncher_task_scope_unref (fetch->operation);
  g_clear_object (&fetch->cancellable);
  g_clear_object (&fetch->dialog);
  g_free (fetch->project_title);
  g_free (fetch);
}

typedef struct {
  NuvashaLauncherContentPage *page; /* weak */
  AdwDialog *dialog;
  char *project_title;
  char *installed_version_id;
  GPtrArray *row_buttons; /* GtkButton* borrowed while dialog lives */
} ContentPickerState;

static void
content_picker_state_free (gpointer data)
{
  ContentPickerState *state = data;

  if (state == NULL)
    return;
  if (state->page != NULL)
    g_object_remove_weak_pointer (G_OBJECT (state->page), (gpointer *) &state->page);
  g_clear_pointer (&state->row_buttons, g_ptr_array_unref);
  g_free (state->project_title);
  g_free (state->installed_version_id);
  g_free (state);
}

typedef struct {
  char *version_id;
  GWeakRef dialog_ref;
  GWeakRef button_ref;
  GWeakRef spinner_ref;
} PickerDownloadJob;

static void
picker_download_job_free (gpointer data)
{
  PickerDownloadJob *job = data;

  if (job == NULL)
    return;

  nuvashalauncher_downloads_unmark_active_key ("content", job->version_id);

  g_free (job->version_id);
  g_weak_ref_clear (&job->dialog_ref);
  g_weak_ref_clear (&job->button_ref);
  g_weak_ref_clear (&job->spinner_ref);
  g_free (job);
}

static void
on_picker_download_finished (gboolean success, gpointer user_data)
{
  PickerDownloadJob *job = user_data;
  g_autoptr (AdwDialog) dialog = g_weak_ref_get (&job->dialog_ref);
  g_autoptr (GtkButton) button = g_weak_ref_get (&job->button_ref);
  g_autoptr (GtkWidget) spinner = g_weak_ref_get (&job->spinner_ref);

  nuvashalauncher_downloads_unmark_active_key ("content", job->version_id);

  if (spinner != NULL)
    gtk_widget_set_visible (spinner, FALSE);

  if (success)
    {
      if (dialog != NULL)
        {
          ContentPickerState *state =
            nuvashalauncher_modrinth_version_picker_get_data (dialog);
          if (state != NULL)
            {
              g_free (state->installed_version_id);
              state->installed_version_id = g_strdup (job->version_id);

              for (guint i = 0; state->row_buttons != NULL && i < state->row_buttons->len; i++)
                {
                  GtkButton *other = g_ptr_array_index (state->row_buttons, i);
                  const char *other_vid =
                    g_object_get_data (G_OBJECT (other), "nuvashalauncher-version-id");
                  if (other == button)
                    continue;
                  if (nuvashalauncher_downloads_has_active_key ("content", other_vid))
                    continue;
                  gtk_button_set_label (other, _("Download"));
                  gtk_widget_set_sensitive (GTK_WIDGET (other), TRUE);
                }
            }
        }

      if (button != NULL)
        {
          gtk_button_set_label (button, _("Installed"));
          gtk_widget_set_sensitive (GTK_WIDGET (button), FALSE);
        }
    }
  else
    {
      if (button != NULL)
        {
          gtk_button_set_label (button, _("Download"));
          gtk_widget_set_sensitive (GTK_WIDGET (button), TRUE);
        }
    }
}

typedef struct {
  NuvashaLauncherContentPage *page; /* borrowed; connected with connect_object on page */
  NuvashaLauncherModrinthVersion *version;
  char *project_title;
  AdwDialog *dialog;
  GtkButton *button;
  GtkWidget *spinner;
} PickerRowAction;

static void
picker_row_action_free (gpointer data, GClosure *closure G_GNUC_UNUSED)
{
  PickerRowAction *action = data;

  if (action == NULL)
    return;
  if (action->page != NULL)
    g_object_remove_weak_pointer (G_OBJECT (action->page), (gpointer *) &action->page);
  g_clear_pointer (&action->version, nuvashalauncher_modrinth_version_free);
  g_free (action->project_title);
  g_free (action);
}

static void
on_picker_download_clicked (GtkButton *button, gpointer user_data)
{
  PickerRowAction *action = user_data;
  NuvashaLauncherContentPage *self = action->page;
  const char *vid;
  PickerDownloadJob *job;

  if (self == NULL || action->version == NULL)
    return;

  vid = action->version->version_id;
  if (nuvashalauncher_downloads_has_active_key ("content", vid))
    return;

  nuvashalauncher_downloads_mark_active_key ("content", vid);

  gtk_widget_set_sensitive (GTK_WIDGET (button), FALSE);
  gtk_button_set_label (button, _("Downloading…"));
  gtk_widget_set_visible (action->spinner, TRUE);

  job = g_new0 (PickerDownloadJob, 1);
  job->version_id = g_strdup (vid);
  g_weak_ref_init (&job->dialog_ref, action->dialog);
  g_weak_ref_init (&job->button_ref, button);
  g_weak_ref_init (&job->spinner_ref, action->spinner);

  start_plan_direct (self,
                     nuvashalauncher_modrinth_version_copy (action->version),
                     action->project_title != NULL ? action->project_title
                                                   : version_name_of (action->version),
                     on_picker_download_finished,
                     job,
                     picker_download_job_free);
}

static void
build_content_version_row (AdwPreferencesGroup            *group,
                           NuvashaLauncherModrinthVersion *v,
                           gpointer                        user_data)
{
  ContentPickerState *state = user_data;
  NuvashaLauncherContentPage *self = state->page;

  if (self == NULL)
    return;

  g_autofree char *label = version_label (v);
  AdwActionRow *row = ADW_ACTION_ROW (adw_action_row_new ());
  GtkWidget *spinner = GTK_WIDGET (adw_spinner_new ());
  GtkButton *button = GTK_BUTTON (gtk_button_new ());
  gboolean downloading = nuvashalauncher_downloads_has_active_key ("content", v->version_id);
  gboolean installed = state->installed_version_id != NULL &&
                       g_strcmp0 (state->installed_version_id, v->version_id) == 0;
  PickerRowAction *action;

  adw_preferences_row_set_use_markup (ADW_PREFERENCES_ROW (row), FALSE);
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row), label);
  if (v->version_number != NULL && *v->version_number != '\0' &&
      g_strcmp0 (label, v->version_number) != 0)
    adw_action_row_set_subtitle (ADW_ACTION_ROW (row), v->version_number);

  gtk_widget_set_valign (spinner, GTK_ALIGN_CENTER);
  gtk_widget_set_visible (spinner, downloading);
  adw_action_row_add_suffix (row, spinner);

  gtk_widget_set_valign (GTK_WIDGET (button), GTK_ALIGN_CENTER);
  if (downloading)
    {
      gtk_button_set_label (button, _("Downloading…"));
      gtk_widget_set_sensitive (GTK_WIDGET (button), FALSE);
    }
  else if (installed)
    {
      gtk_button_set_label (button, _("Installed"));
      gtk_widget_set_sensitive (GTK_WIDGET (button), FALSE);
    }
  else
    {
      gtk_button_set_label (button, _("Download"));
    }

  g_object_set_data_full (G_OBJECT (button), "nuvashalauncher-version-id",
                          g_strdup (v->version_id), g_free);

  action = g_new0 (PickerRowAction, 1);
  action->page = self;
  g_object_add_weak_pointer (G_OBJECT (self), (gpointer *) &action->page);
  action->version = nuvashalauncher_modrinth_version_copy (v);
  action->project_title = g_strdup (state->project_title);
  action->dialog = state->dialog;
  action->button = button;
  action->spinner = spinner;
  g_signal_connect_data (button, "clicked",
                         G_CALLBACK (on_picker_download_clicked),
                         action, picker_row_action_free, 0);

  adw_action_row_add_suffix (row, GTK_WIDGET (button));
  g_ptr_array_add (state->row_buttons, button);
  adw_preferences_group_add (group, GTK_WIDGET (row));
}

static void
on_choose_versions_ready (GObject *source G_GNUC_UNUSED,
                          GAsyncResult *result,
                          gpointer user_data)
{
  RowVersionFetch *fetch = user_data;
  NuvashaLauncherContentPage *self = fetch->page;
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) versions =
    nuvashalauncher_modrinth_versions_finish (result, &error);

  if (fetch->dialog == NULL || g_cancellable_is_cancelled (fetch->cancellable) ||
      self == NULL || self->browse.model == NULL ||
      g_cancellable_is_cancelled (self->browse.model->cancellable))
    {
      row_version_fetch_free (fetch);
      return;
    }

  if (error != NULL)
    {
      adw_dialog_close (fetch->dialog);
      if (!nuvashalauncher_error_is_cancelled (error))
        show_error (self, _("Could not load versions. Try again."), error);
      row_version_fetch_free (fetch);
      return;
    }

  if (versions == NULL || versions->len == 0)
    {
      g_autofree char *msg = g_strdup_printf (
        _("No compatible version found for Minecraft %s."), self->minecraft_version);
      nuvashalauncher_modrinth_version_picker_show_empty (
        fetch->dialog, nuvashalauncher_content_type_icon (self->type), msg);
      row_version_fetch_free (fetch);
      return;
    }

  ContentPickerState *state = g_new0 (ContentPickerState, 1);
  state->page = self;
  g_object_add_weak_pointer (G_OBJECT (self), (gpointer *) &state->page);
  state->dialog = fetch->dialog;
  state->project_title = g_strdup (fetch->project_title);
  state->row_buttons = g_ptr_array_new ();

  NuvashaLauncherModrinthVersion *first = g_ptr_array_index (versions, 0);
  NuvashaLauncherContentFile *installed =
    installed_project_file (self, first->project_id);
  if (installed != NULL && installed->version_id != NULL)
    state->installed_version_id = g_strdup (installed->version_id);

  nuvashalauncher_modrinth_version_picker_populate (
    fetch->dialog, versions, "nuvashalauncher-preferences-surface",
    build_content_version_row, state, content_picker_state_free);
  row_version_fetch_free (fetch);
}

void
nuvashalauncher_content_page_choose_version (NuvashaLauncherContentPage *self,
                                           NuvashaLauncherModrinthProject *project)
{
  if (self == NULL || project == NULL || project->project_id == NULL)
    return;

  g_autoptr (GCancellable) cancellable = g_cancellable_new ();
  AdwDialog *dialog = nuvashalauncher_modrinth_version_picker_open (
    GTK_WIDGET (self), project->title, 520, 460,
    cancellable, &self->browse.version_picker);
  if (dialog == NULL)
    return;

  RowVersionFetch *fetch = g_new0 (RowVersionFetch, 1);
  fetch->page = self;
  g_object_add_weak_pointer (G_OBJECT (self), (gpointer *) &fetch->page);
  fetch->project_title = g_strdup (project->title);
  fetch->dialog = g_object_ref (dialog);
  fetch->cancellable = g_object_ref (cancellable);

  fetch->operation = nuvashalauncher_modrinth_versions_async (
    project->project_id, self->type, self->minecraft_version, self->loader,
    on_choose_versions_ready, fetch);
  nuvashalauncher_task_scope_follow_cancellable (fetch->operation, fetch->cancellable);
}
