/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "content-page-private.h"
#include "curseforge/curseforge.h"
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
} ContentPickerState;

static void
content_picker_state_free (gpointer data)
{
  ContentPickerState *state = data;

  if (state == NULL)
    return;
  if (state->page != NULL)
    g_object_remove_weak_pointer (G_OBJECT (state->page), (gpointer *) &state->page);
  g_free (state->project_title);
  g_free (state);
}

typedef struct {
  char *version_id;
  GWeakRef dialog_ref;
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
  g_free (job);
}

static void
on_picker_download_finished (gboolean success, gpointer user_data)
{
  PickerDownloadJob *job = user_data;
  g_autoptr (AdwDialog) dialog = g_weak_ref_get (&job->dialog_ref);
  if (dialog != NULL)
    {
      if (success)
        nuvashalauncher_modrinth_version_picker_mark_installed (dialog, job->version_id, TRUE);
      nuvashalauncher_modrinth_version_picker_set_working (dialog, FALSE);
    }
}

static void
on_picker_install (GtkButton *button, NuvashaLauncherModrinthVersion *version, gpointer user_data)
{
  ContentPickerState *state = user_data;
  if (state->page == NULL || !content_page_can_edit (state->page))
    return;

  const char *id = version->version_id;
  if (nuvashalauncher_downloads_has_active_key ("content", id))
    {
      nuvashalauncher_ui_confirm_cancel_download (GTK_WIDGET (button), "content", id);
      return;
    }

  g_autoptr (GCancellable) cancellable = g_cancellable_new ();
  nuvashalauncher_downloads_mark_active_key ("content", id, cancellable);
  nuvashalauncher_modrinth_version_picker_set_working (state->dialog, TRUE);

  PickerDownloadJob *job = g_new0 (PickerDownloadJob, 1);
  job->version_id = g_strdup (id);
  g_weak_ref_init (&job->dialog_ref, state->dialog);
  start_plan_direct (state->page, nuvashalauncher_modrinth_version_copy (version),
                     state->project_title != NULL ? state->project_title : version_name_of (version),
                     on_picker_download_finished, job, picker_download_job_free);
}

static GtkWidget *
build_content_version_row (NuvashaLauncherModrinthVersion *version)
{
  g_autofree char *label = version_label (version);
  AdwActionRow *row = ADW_ACTION_ROW (adw_action_row_new ());
  nuvashalauncher_modrinth_add_version_badge (row, version->version_type);
  adw_preferences_row_set_use_markup (ADW_PREFERENCES_ROW (row), FALSE);
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row), label);
  if (version->version_number != NULL && *version->version_number != '\0' &&
      g_strcmp0 (label, version->version_number) != 0)
    adw_action_row_set_subtitle (row, version->version_number);
  return GTK_WIDGET (row);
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

  NuvashaLauncherModrinthVersion *first = g_ptr_array_index (versions, 0);
  NuvashaLauncherContentFile *installed =
    installed_project_file (self, first->project_id);
  nuvashalauncher_modrinth_version_picker_populate (
    fetch->dialog, versions, installed != NULL ? installed->version_id : NULL, installed != NULL,
    build_content_version_row, on_picker_install, state, content_picker_state_free);
  row_version_fetch_free (fetch);
}

static void
on_choose_cf_versions_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                             gpointer user_data)
{
  RowVersionFetch *fetch = user_data;
  NuvashaLauncherContentPage *self = fetch->page;
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) cf_files =
    nuvashalauncher_curseforge_files_finish (result, &error);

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

  if (cf_files == NULL || cf_files->len == 0)
    {
      g_autofree char *msg = g_strdup_printf (
        _("No compatible version found for Minecraft %s."), self->minecraft_version);
      nuvashalauncher_modrinth_version_picker_show_empty (
        fetch->dialog, nuvashalauncher_content_type_icon (self->type), msg);
      row_version_fetch_free (fetch);
      return;
    }

  g_autoptr (GPtrArray) versions = g_ptr_array_new_with_free_func (
    (GDestroyNotify) nuvashalauncher_modrinth_version_free);
  for (guint i = 0; i < cf_files->len; i++)
    {
      NuvashaLauncherCurseforgeFile *f = g_ptr_array_index (cf_files, i);
      g_ptr_array_add (versions, nuvashalauncher_curseforge_file_to_modrinth_version (f));
    }

  ContentPickerState *state = g_new0 (ContentPickerState, 1);
  state->page = self;
  g_object_add_weak_pointer (G_OBJECT (self), (gpointer *) &state->page);
  state->dialog = fetch->dialog;
  state->project_title = g_strdup (fetch->project_title);

  NuvashaLauncherModrinthVersion *first = g_ptr_array_index (versions, 0);
  NuvashaLauncherContentFile *installed =
    installed_project_file (self, first->project_id);
  nuvashalauncher_modrinth_version_picker_populate (
    fetch->dialog, versions, installed != NULL ? installed->version_id : NULL, installed != NULL,
    build_content_version_row, on_picker_install, state, content_picker_state_free);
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
    GTK_WIDGET (self), project->title,
    cancellable, &self->browse.version_picker);
  if (dialog == NULL)
    return;

  RowVersionFetch *fetch = g_new0 (RowVersionFetch, 1);
  fetch->page = self;
  g_object_add_weak_pointer (G_OBJECT (self), (gpointer *) &fetch->page);
  fetch->project_title = g_strdup (project->title);
  fetch->dialog = g_object_ref (dialog);
  fetch->cancellable = g_object_ref (cancellable);

  if (self->browse.use_curseforge)
    {
      guint mod_id = (guint) g_ascii_strtoull (project->project_id, NULL, 10);
      const char *cf_loader = (self->type == NUVASHALAUNCHER_CONTENT_MOD) ? self->loader : NULL;
      fetch->operation = nuvashalauncher_curseforge_files_async (
        mod_id, self->minecraft_version, cf_loader,
        on_choose_cf_versions_ready, fetch);
    }
  else
    {
      fetch->operation = nuvashalauncher_modrinth_versions_async (
        project->project_id, self->type, self->minecraft_version, self->loader,
        on_choose_versions_ready, fetch);
    }
  nuvashalauncher_task_scope_follow_cancellable (fetch->operation, fetch->cancellable);
}
