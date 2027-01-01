/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Modrinth modpack quick-install and version selection. */
#include "download-modpack-dialog-private.h"
#include "curseforge/curseforge.h"
#include "widgets/icons.h"
#include "download/downloads.h"
#include "download/download.h"
#include "widgets/ui-feedback.h"
#include "util/i18n.h"
#include "widgets/modrinth-browser-ui.h"
#include "modrinth/modrinth.h"
#include "util/task.h"
#include "util/settings.h"
#include <json-glib/json-glib.h>

static gint
by_date_desc (gconstpointer a, gconstpointer b)
{
  const NuvashaLauncherCatalogVersion *va = *(const NuvashaLauncherCatalogVersion *const *) a;
  const NuvashaLauncherCatalogVersion *vb = *(const NuvashaLauncherCatalogVersion *const *) b;

  return g_strcmp0 (vb->date_published, va->date_published);
}

static gboolean
version_matches_filter_list (GPtrArray *haystack, GPtrArray *needles)
{
  if (needles == NULL || needles->len == 0)
    return TRUE;

  if (haystack == NULL || haystack->len == 0)
    return FALSE;

  for (guint i = 0; i < haystack->len; i++)
    {
      const char *item = g_ptr_array_index (haystack, i);

      for (guint j = 0; j < needles->len; j++)
        {
          const char *wanted = g_ptr_array_index (needles, j);

          if (g_strcmp0 (item, wanted) == 0)
            return TRUE;
        }
    }

  return FALSE;
}

static GPtrArray *
versions_of_answer (JsonNode *root, GPtrArray *filter_loaders,
                    GPtrArray *filter_versions, GError **error)
{
  JsonArray *array = NULL;
  GPtrArray *versions = NULL;

  if (!JSON_NODE_HOLDS_ARRAY (root))
    {
      g_set_error_literal (error, NUVASHALAUNCHER_MODRINTH_ERROR,
                           NUVASHALAUNCHER_MODRINTH_ERROR_PARSE,
                           "the answer is not a list of versions");
      return NULL;
    }

  versions = g_ptr_array_new_with_free_func ((GDestroyNotify)
    nuvashalauncher_catalog_version_free);

  array = json_node_get_array (root);

  for (guint i = 0; i < json_array_get_length (array); i++)
    {
      JsonNode *element = json_array_get_element (array, i);
      NuvashaLauncherCatalogVersion *version =
        nuvashalauncher_modrinth_version_from_node (element, NULL);

      if (version == NULL)
        continue;

      {
        gboolean is_a_pack = FALSE;

        for (guint j = 0;
             version->files != NULL && j < version->files->len;
             j++)
          {
            NuvashaLauncherCatalogFile *file = g_ptr_array_index (version->files, j);

            if (file->filename != NULL &&
                g_str_has_suffix (file->filename, ".mrpack"))
              is_a_pack = TRUE;
          }

        if (!is_a_pack ||
            !version_matches_filter_list (version->loaders, filter_loaders) ||
            !version_matches_filter_list (version->game_versions, filter_versions))
          {
            nuvashalauncher_catalog_version_free (version);
            continue;
          }
      }

      g_ptr_array_add (versions, version);
    }

  g_ptr_array_sort (versions, by_date_desc);

  return versions;
}

typedef struct {
  NuvashaLauncherDownloadModpackDialog *dialog;
  NuvashaLauncherCatalogProject *project;
  AdwDialog *picker;
  GCancellable *cancellable;
} ModpackVersionFetch;

static void
modpack_version_fetch_free (ModpackVersionFetch *fetch)
{
  if (fetch == NULL)
    return;
  g_clear_object (&fetch->dialog);
  g_clear_pointer (&fetch->project, nuvashalauncher_catalog_project_free);
  g_clear_object (&fetch->picker);
  g_clear_object (&fetch->cancellable);
  g_free (fetch);
}

typedef struct {
  NuvashaLauncherDownloadModpackDialog *dialog; /* weak */
  NuvashaLauncherCatalogProject *project;
  AdwDialog *picker;
} ModpackPickerState;

static void
modpack_picker_state_free (gpointer data)
{
  ModpackPickerState *state = data;

  if (state == NULL)
    return;
  if (state->dialog != NULL)
    g_object_remove_weak_pointer (G_OBJECT (state->dialog), (gpointer *) &state->dialog);
  g_clear_pointer (&state->project, nuvashalauncher_catalog_project_free);
  g_free (state);
}

typedef struct {
  char *version_id;
  GWeakRef picker;
} ModpackPickerDownloadJob;

static void
modpack_picker_download_job_free (gpointer data)
{
  ModpackPickerDownloadJob *job = data;
  g_free (job->version_id);
  g_weak_ref_clear (&job->picker);
  g_free (job);
}

static void
on_modpack_picker_download_finished (gboolean success, gpointer user_data)
{
  ModpackPickerDownloadJob *job = user_data;
  g_autoptr (AdwDialog) picker = g_weak_ref_get (&job->picker);

  if (picker != NULL)
    {
      if (success)
        nuvashalauncher_modrinth_version_picker_mark_installed (picker, job->version_id, FALSE);
      nuvashalauncher_modrinth_version_picker_set_working (picker, FALSE);
    }
}

static void
on_modpack_picker_install (GtkButton *button, NuvashaLauncherCatalogVersion *version,
                           gpointer user_data)
{
  ModpackPickerState *state = user_data;
  if (state->dialog == NULL || state->project == NULL)
    return;

  const char *id = version->version_id;
  if (nuvashalauncher_downloads_has_active_key ("modpack", id))
    {
      nuvashalauncher_ui_confirm_cancel_download (GTK_WIDGET (button), "modpack", id);
      return;
    }

  if (version->provider == NUVASHALAUNCHER_PROVIDER_CURSEFORGE)
    {
      NuvashaLauncherCatalogFile *pf = nuvashalauncher_catalog_version_primary_file (version);
      if (pf == NULL || pf->url == NULL || pf->url[0] == '\0')
        {
          const char *title = state->project->title != NULL ? state->project->title : version->name;
          g_autofree char *body = g_strdup_printf (
            _("The author of \"%s\" disabled third-party downloads on CurseForge. "
              "Download the modpack zip manually from CurseForge and import it in Nuvasha Launcher."),
            title != NULL ? title : "");
          AdwDialog *alert = adw_alert_dialog_new (_("Manual Download Required"), body);
          adw_alert_dialog_add_response (ADW_ALERT_DIALOG (alert), "close", _("Close"));
          adw_alert_dialog_set_default_response (ADW_ALERT_DIALOG (alert), "close");
          adw_dialog_present (alert, GTK_WIDGET (state->picker));
          return;
        }
    }

  nuvashalauncher_modrinth_version_picker_set_working (state->picker, TRUE);
  ModpackPickerDownloadJob *job = g_new0 (ModpackPickerDownloadJob, 1);
  job->version_id = g_strdup (id);
  g_weak_ref_init (&job->picker, state->picker);
  start_modpack_direct_install_with_manager (state->dialog->manager, state->project, version,
                                on_modpack_picker_download_finished,
                                job, modpack_picker_download_job_free);
}

static GtkWidget *
build_modpack_version_row (NuvashaLauncherCatalogVersion *version)
{
  AdwActionRow *row = ADW_ACTION_ROW (adw_action_row_new ());
  nuvashalauncher_modrinth_add_version_badge (row, version->version_type);
  g_autofree char *label = nuvashalauncher_modrinth_modpack_version_title (version);
  adw_preferences_row_set_use_markup (ADW_PREFERENCES_ROW (row), FALSE);
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row), label);
  if (version->name != NULL && *version->name != '\0' &&
      g_strcmp0 (version->name, version->version_number) != 0)
    adw_action_row_set_subtitle (row, version->name);
  return GTK_WIDGET (row);
}

static void
on_modpack_choose_versions_ready (GObject *source G_GNUC_UNUSED,
                                  GAsyncResult *result,
                                  gpointer user_data)
{
  ModpackVersionFetch *fetch = user_data;
  NuvashaLauncherDownloadModpackDialog *self = fetch->dialog;
  g_autoptr (GError) error = NULL;
  g_autoptr (JsonParser) parser = NULL;
  g_autoptr (GPtrArray) versions = NULL;

  if (fetch->project->provider == NUVASHALAUNCHER_PROVIDER_CURSEFORGE)
    {
      g_autoptr (GPtrArray) cf_files =
        nuvashalauncher_curseforge_files_finish (result, &error);
      if (cf_files != NULL)
        {
          versions = g_ptr_array_new_with_free_func (
            (GDestroyNotify) nuvashalauncher_catalog_version_free);
          for (guint i = 0; i < cf_files->len; i++)
            {
              NuvashaLauncherCatalogVersion *v =
                nuvashalauncher_curseforge_file_to_modrinth_version (
                  g_ptr_array_index (cf_files, i));
              if (self->filter_loaders != NULL && self->filter_loaders->len > 1 &&
                  !version_matches_filter_list (v->loaders, self->filter_loaders))
                {
                  nuvashalauncher_catalog_version_free (v);
                  continue;
                }
              g_ptr_array_add (versions, v);
            }
        }
    }
  else
    {
      parser = nuvashalauncher_download_json_finish (result, &error);
    }

  if (fetch->picker == NULL || g_cancellable_is_cancelled (fetch->cancellable) ||
      self == NULL || self->closed)
    {
      modpack_version_fetch_free (fetch);
      return;
    }

  if (error != NULL)
    {
      adw_dialog_close (fetch->picker);
      if (!nuvashalauncher_error_is_cancelled (error))
        push_failure (self, error);
      modpack_version_fetch_free (fetch);
      return;
    }

  if (fetch->project->provider != NUVASHALAUNCHER_PROVIDER_CURSEFORGE && versions == NULL && parser != NULL)
    versions = versions_of_answer (json_parser_get_root (parser),
                                   self->filter_loaders, self->filter_versions, &error);
  if (versions == NULL)
    {
      adw_dialog_close (fetch->picker);
      push_failure (self, error);
      modpack_version_fetch_free (fetch);
      return;
    }

  if (versions->len == 0)
    {
      nuvashalauncher_modrinth_version_picker_show_empty (
        fetch->picker, "package-x-generic-symbolic",
        _("The requested file, project, or compatible version was not found."));
      modpack_version_fetch_free (fetch);
      return;
    }

  ModpackPickerState *state = g_new0 (ModpackPickerState, 1);
  state->picker = fetch->picker;
  state->dialog = self;
  g_object_add_weak_pointer (G_OBJECT (self), (gpointer *) &state->dialog);
  state->project = nuvashalauncher_catalog_project_copy (fetch->project);

  nuvashalauncher_modrinth_version_picker_populate (
    fetch->picker, versions, NULL, FALSE,
    build_modpack_version_row, on_modpack_picker_install, state, modpack_picker_state_free);
  modpack_version_fetch_free (fetch);
}

static void
request_modpack_versions (NuvashaLauncherDownloadModpackDialog *self,
                          NuvashaLauncherCatalogProject *project,
                          GAsyncReadyCallback callback,
                          gpointer data,
                          GCancellable *cancellable)
{
  if (project->provider == NUVASHALAUNCHER_PROVIDER_CURSEFORGE)
    {
      guint mod_id = (guint) g_ascii_strtoull (project->project_id, NULL, 10);
      const char *mc_ver = (self->filter_versions != NULL && self->filter_versions->len > 0)
        ? g_ptr_array_index (self->filter_versions, 0) : NULL;
      const char *loader = (self->filter_loaders != NULL && self->filter_loaders->len == 1)
        ? g_ptr_array_index (self->filter_loaders, 0) : NULL;
      nuvashalauncher_task_scope_release_when_done (
        nuvashalauncher_curseforge_files_async (
          mod_id, mc_ver, loader, callback, data),
        cancellable);
      return;
    }

  g_autofree char *escaped_id = g_uri_escape_string (project->project_id, NULL, FALSE);
  g_autofree char *url =
    g_strdup_printf ("%s/project/%s/version", nuvashalauncher_modrinth_get_base_url (), escaped_id);

  nuvashalauncher_task_scope_release_when_done (
    nuvashalauncher_download_json_api_cached_async (
      nuvashalauncher_downloads_get_service (),
      NUVASHALAUNCHER_CACHE_PROVIDER_MODRINTH, url, NULL, NULL, NULL, NULL,
      callback, data),
    cancellable);
}

void
modpack_choose_version (NuvashaLauncherDownloadModpackDialog *self,
                        NuvashaLauncherCatalogProject *project)
{
  if (self == NULL || project == NULL || project->project_id == NULL)
    return;

  g_autoptr (GCancellable) cancellable = g_cancellable_new ();
  AdwDialog *picker = nuvashalauncher_modrinth_version_picker_open (
    GTK_WIDGET (self), project->title,
    cancellable, &self->version_picker);
  if (picker == NULL)
    return;

  ModpackVersionFetch *fetch = g_new0 (ModpackVersionFetch, 1);
  fetch->dialog = g_object_ref (self);
  fetch->project = nuvashalauncher_catalog_project_copy (project);
  fetch->picker = g_object_ref (picker);
  fetch->cancellable = g_object_ref (cancellable);
  request_modpack_versions (self, project, on_modpack_choose_versions_ready,
                            fetch, fetch->cancellable);
}

typedef struct
{
  NuvashaLauncherDownloadModpackDialog *dialog;
  GPtrArray *projects;
  GPtrArray *choices;
  GPtrArray *loaders;
  GPtrArray *versions;
  GString *skipped;
  guint pending;
} PackReview;

typedef struct
{
  PackReview *review;
  guint index;
} VersionRequest;

static void
pack_review_free (PackReview *review)
{
  g_object_unref (review->dialog);
  g_ptr_array_unref (review->projects);
  g_ptr_array_unref (review->choices);
  g_ptr_array_unref (review->loaders);
  g_ptr_array_unref (review->versions);
  g_string_free (review->skipped, TRUE);
  g_free (review);
}

static gboolean
stable_version (NuvashaLauncherCatalogVersion *version)
{
  return g_strcmp0 (version->version_type, "release") == 0;
}

static void
finish_pack_request (PackReview *review)
{
  if (--review->pending)
    return;
  if (review->skipped->len)
    {
      GApplication *app = g_application_get_default ();
      GtkWindow *window = GTK_IS_APPLICATION (app) ? gtk_application_get_active_window (GTK_APPLICATION (app)) : NULL;
      if (window)
        {
          AdwAlertDialog *dialog = ADW_ALERT_DIALOG (adw_alert_dialog_new (
            _("Modpacks Not Installed"), review->skipped->str));
          adw_alert_dialog_add_response (dialog, "close", _("Close"));
          adw_dialog_present (ADW_DIALOG (dialog), GTK_WIDGET (window));
        }
    }
  pack_review_free (review);
}

static void
batch_install_finished (gboolean success, gpointer data)
{
  g_autofree VersionRequest *request = data;
  PackReview *review = request->review;
  NuvashaLauncherCatalogProject *project = g_ptr_array_index (review->projects, request->index);
  if (!success)
    g_string_append_printf (review->skipped, _("%s — installation failed or was cancelled\n"),
                            project->title ? project->title : project->project_id);
  finish_pack_request (review);
}

static void
on_modpack_batch_confirmed (GObject *source, GAsyncResult *result, gpointer data)
{
  PackReview *review = data;
  const char *response = adw_alert_dialog_choose_finish (ADW_ALERT_DIALOG (source), result);
  gboolean stable_only = g_str_equal (response, "stable");
  if (!review->dialog->closed && (stable_only || g_str_equal (response, "install")))
    {
      modpack_dialog_clear_selection (review->dialog);
      /* Immediate failures can finish synchronously during dispatch. */
      review->pending = 1;
      for (guint i = 0; i < review->projects->len; i++)
        {
          NuvashaLauncherCatalogVersion *choice = g_ptr_array_index (review->choices, i);
          if (!choice)
            continue;
          NuvashaLauncherCatalogProject *project = g_ptr_array_index (review->projects, i);
          if (stable_only && !stable_version (choice))
            {
              g_string_append_printf (review->skipped, _("%s — early release skipped\n"),
                                      project->title ? project->title : project->project_id);
              continue;
            }
          VersionRequest *request = g_new0 (VersionRequest, 1);
          request->review = review;
          request->index = i;
          review->pending++;
          start_modpack_direct_install_with_manager (review->dialog->manager, project, choice,
                                                     batch_install_finished, request, NULL);
        }
      finish_pack_request (review);
      return;
    }
  pack_review_free (review);
}

static void
show_pack_review (PackReview *review)
{
  if (review->dialog->closed)
    {
      pack_review_free (review);
      return;
    }
  g_autoptr (GString) body = g_string_new (NULL);
  guint stable = 0, early = 0;
  for (guint i = 0; i < review->choices->len; i++)
    {
      NuvashaLauncherCatalogProject *project = g_ptr_array_index (review->projects, i);
      NuvashaLauncherCatalogVersion *choice = g_ptr_array_index (review->choices, i);
      if (choice == NULL)
        continue;
      gboolean release = stable_version (choice);
      if (release)
        stable++;
      else
        early++;
      g_string_append_printf (body, "%s — %s%s\n", project->title ? project->title : project->project_id,
                              choice->version_number ? choice->version_number : choice->version_id,
                              release ? "" : _(" (early release)"));
    }
  if (review->skipped->len)
    g_string_append_printf (body, _("\nSkipped\n%s"), review->skipped->str);
  AdwAlertDialog *dialog = ADW_ALERT_DIALOG (adw_alert_dialog_new (
    stable + early ? _("Install Modpacks?") : _("No Compatible Modpacks"), body->str));
  adw_alert_dialog_add_response (dialog, "cancel", stable + early ? _("Cancel") : _("Close"));
  adw_alert_dialog_set_close_response (dialog, "cancel");
  g_autoptr (GSettings) settings = nuvashalauncher_settings_open_gsettings ();
  gboolean allow_early = settings && g_settings_get_boolean (
    settings, NUVASHALAUNCHER_SETTINGS_ALLOW_UNSTABLE_CONTENT_UPDATES_KEY);
  if (stable && early)
    adw_alert_dialog_add_response (dialog, "stable", _("Install Stable Only"));
  if (stable + early)
    adw_alert_dialog_add_response (dialog, "install", early ? _("Include Early Releases") : _("Install"));
  if (stable)
    adw_alert_dialog_set_default_response (dialog, early && !allow_early ? "stable" : "install");
  adw_alert_dialog_choose (dialog, GTK_WIDGET (review->dialog), NULL, on_modpack_batch_confirmed, review);
}

static NuvashaLauncherCatalogVersion *
choose_pack_release (PackReview *review, GPtrArray *versions)
{
  NuvashaLauncherCatalogVersion *first = NULL;
  for (guint i = 0; versions && i < versions->len; i++)
    {
      NuvashaLauncherCatalogVersion *version = g_ptr_array_index (versions, i);
      NuvashaLauncherCatalogFile *file = nuvashalauncher_catalog_version_primary_file (version);
      if (!file || !file->url || !*file->url ||
          !version_matches_filter_list (version->loaders, review->loaders) ||
          !version_matches_filter_list (version->game_versions, review->versions))
        continue;
      if (stable_version (version))
        return nuvashalauncher_catalog_version_copy (version);
      if (first == NULL)
        first = version;
    }
  return first ? nuvashalauncher_catalog_version_copy (first) : NULL;
}

static void
on_batch_single_modpack_versions_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                                        gpointer user_data)
{
  g_autofree VersionRequest *request = user_data;
  PackReview *review = request->review;
  NuvashaLauncherCatalogProject *project = g_ptr_array_index (review->projects, request->index);
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) versions = NULL;
  if (project->provider == NUVASHALAUNCHER_PROVIDER_CURSEFORGE)
    {
      g_autoptr (GPtrArray) files = nuvashalauncher_curseforge_files_finish (result, &error);
      versions = g_ptr_array_new_with_free_func ((GDestroyNotify) nuvashalauncher_catalog_version_free);
      for (guint i = 0; files && i < files->len; i++)
        g_ptr_array_add (versions, nuvashalauncher_curseforge_file_to_modrinth_version (
          g_ptr_array_index (files, i)));
    }
  else
    {
      g_autoptr (JsonParser) parser = nuvashalauncher_download_json_finish (result, &error);
      if (parser)
        versions = versions_of_answer (json_parser_get_root (parser), review->loaders,
                                       review->versions, &error);
    }
  review->choices->pdata[request->index] = choose_pack_release (review, versions);
  if (review->choices->pdata[request->index] == NULL)
    g_string_append_printf (review->skipped, "%s — %s\n",
                            project->title ? project->title : project->project_id,
                            error ? _("Could not load versions") : _("No compatible download"));
  if (--review->pending == 0)
    show_pack_review (review);
}

static GPtrArray *
copy_filters (GPtrArray *filters)
{
  GPtrArray *copy = g_ptr_array_new_with_free_func (g_free);
  for (guint i = 0; i < filters->len; i++)
    g_ptr_array_add (copy, g_strdup (g_ptr_array_index (filters, i)));
  return copy;
}

void
modpack_dialog_install_batch (NuvashaLauncherDownloadModpackDialog *self,
                              GPtrArray *projects)
{
  if (self == NULL || self->closed || projects == NULL || projects->len == 0)
    {
      if (projects != NULL)
        g_ptr_array_unref (projects);
      return;
    }

  PackReview *review = g_new0 (PackReview, 1);
  review->dialog = g_object_ref (self);
  review->projects = projects;
  review->pending = projects->len;
  review->skipped = g_string_new (NULL);
  review->loaders = copy_filters (self->filter_loaders);
  review->versions = copy_filters (self->filter_versions);
  review->choices = g_ptr_array_new_with_free_func ((GDestroyNotify) nuvashalauncher_catalog_version_free);
  g_ptr_array_set_size (review->choices, projects->len);
  for (guint i = 0; i < projects->len; i++)
    {
      VersionRequest *request = g_new0 (VersionRequest, 1);
      request->review = review;
      request->index = i;
      request_modpack_versions (self, g_ptr_array_index (projects, i),
                                on_batch_single_modpack_versions_ready, request, NULL);
    }
}
