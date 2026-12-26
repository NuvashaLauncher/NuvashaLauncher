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
#include "widgets/icons.h"
#include "widgets/modrinth-browser-ui.h"
#include "modrinth/modrinth.h"
#include "util/task.h"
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
  gboolean use_curseforge;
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

  nuvashalauncher_downloads_unmark_active_key ("modpack", job->version_id);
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
  start_modpack_direct_install (state->dialog, state->project, version,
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

  if (fetch->use_curseforge)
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
        push_failure (self, _("Could not load versions. Try again."), error, NULL);
      modpack_version_fetch_free (fetch);
      return;
    }

  if (!fetch->use_curseforge && versions == NULL && parser != NULL)
    versions = versions_of_answer (json_parser_get_root (parser),
                                   self->filter_loaders, self->filter_versions, &error);
  if (versions == NULL)
    {
      adw_dialog_close (fetch->picker);
      push_failure (self, _("Could not load versions. Try again."), error, NULL);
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
  fetch->use_curseforge = (project->provider == NUVASHALAUNCHER_PROVIDER_CURSEFORGE);

  if (project->provider == NUVASHALAUNCHER_PROVIDER_CURSEFORGE)
    {
      guint mod_id = (guint) g_ascii_strtoull (project->project_id, NULL, 10);
      const char *mc_ver = (self->filter_versions != NULL && self->filter_versions->len > 0)
        ? g_ptr_array_index (self->filter_versions, 0) : NULL;
      const char *loader = (self->filter_loaders != NULL && self->filter_loaders->len == 1)
        ? g_ptr_array_index (self->filter_loaders, 0) : NULL;
      nuvashalauncher_task_scope_release_when_done (
        nuvashalauncher_curseforge_files_async (
          mod_id, mc_ver, loader, on_modpack_choose_versions_ready, fetch),
        fetch->cancellable);
      return;
    }

  g_autofree char *escaped_id = g_uri_escape_string (project->project_id, NULL, FALSE);
  g_autofree char *url =
    g_strdup_printf (NUVASHALAUNCHER_MODRINTH_URL "/project/%s/version", escaped_id);

  nuvashalauncher_task_scope_release_when_done (
    nuvashalauncher_download_json_cached_async (
      nuvashalauncher_downloads_get_service (), url,
      on_modpack_choose_versions_ready, fetch),
    fetch->cancellable);
}

typedef struct {
  NuvashaLauncherInstanceManager *manager;
  GPtrArray *filter_loaders;
  GPtrArray *filter_versions;
  NuvashaLauncherCatalogProject *project;
  gboolean use_curseforge;
} BatchModpackVersionFetch;

static void
on_batch_single_modpack_versions_ready (GObject *source G_GNUC_UNUSED,
                                        GAsyncResult *result,
                                        gpointer user_data)
{
  BatchModpackVersionFetch *fetch = user_data;
  g_autoptr (GError) error = NULL;

  if (fetch->use_curseforge)
    {
      g_autoptr (GPtrArray) cf_files =
        nuvashalauncher_curseforge_files_finish (result, &error);
      if (cf_files != NULL && cf_files->len > 0)
        {
          NuvashaLauncherCurseforgeFile *cf = NULL;
          NuvashaLauncherCurseforgeFile *any_dl = NULL;
          for (guint i = 0; i < cf_files->len; i++)
            {
              NuvashaLauncherCurseforgeFile *cand = g_ptr_array_index (cf_files, i);
              if (fetch->filter_loaders != NULL && fetch->filter_loaders->len > 1)
                {
                  g_autoptr (NuvashaLauncherCatalogVersion) v =
                    nuvashalauncher_curseforge_file_to_modrinth_version (cand);
                  if (!version_matches_filter_list (v->loaders, fetch->filter_loaders))
                    continue;
                }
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
            cf = any_dl;
          if (cf != NULL)
            {
              g_autoptr (NuvashaLauncherCatalogVersion) latest =
                nuvashalauncher_curseforge_file_to_modrinth_version (cf);
              start_modpack_direct_install_with_manager (
                fetch->manager, fetch->project, latest, NULL, NULL, NULL);
            }
        }
    }
  else
    {
      g_autoptr (JsonParser) parser =
        nuvashalauncher_download_json_finish (result, &error);

      if (parser != NULL && error == NULL)
        {
          g_autoptr (GPtrArray) versions =
            versions_of_answer (json_parser_get_root (parser),
                                fetch->filter_loaders, fetch->filter_versions,
                                NULL);
          if (versions != NULL && versions->len > 0)
            {
              NuvashaLauncherCatalogVersion *latest = g_ptr_array_index (versions, 0);
              start_modpack_direct_install_with_manager (
                fetch->manager, fetch->project, latest, NULL, NULL, NULL);
            }
        }
    }

  g_clear_object (&fetch->manager);
  g_clear_pointer (&fetch->filter_loaders, g_ptr_array_unref);
  g_clear_pointer (&fetch->filter_versions, g_ptr_array_unref);
  g_clear_pointer (&fetch->project, nuvashalauncher_catalog_project_free);
  g_free (fetch);
}

typedef struct {
  NuvashaLauncherDownloadModpackDialog *dialog;
  GPtrArray *projects;
} BatchModpackConfirm;

static void
batch_modpack_confirm_free (BatchModpackConfirm *confirm)
{
  if (confirm == NULL)
    return;
  g_clear_object (&confirm->dialog);
  g_clear_pointer (&confirm->projects, g_ptr_array_unref);
  g_free (confirm);
}

static void
on_modpack_batch_confirmed (GObject *source, GAsyncResult *result, gpointer user_data)
{
  NuvashaLauncherDownloadModpackDialog *self =
    NUVASHALAUNCHER_DOWNLOAD_MODPACK_DIALOG (user_data);
  BatchModpackConfirm *confirm =
    g_object_get_data (G_OBJECT (source), "nuvashalauncher-modpack-batch-confirm");
  const char *response =
    adw_alert_dialog_choose_finish (ADW_ALERT_DIALOG (source), result);

  if (confirm == NULL)
    {
      g_object_unref (self);
      return;
    }

  if (g_strcmp0 (response, "install") == 0 && !self->closed)
    {
      modpack_dialog_clear_selection (self);
      for (guint i = 0; i < confirm->projects->len; i++)
        {
          NuvashaLauncherCatalogProject *p = g_ptr_array_index (confirm->projects, i);
          BatchModpackVersionFetch *fetch = g_new0 (BatchModpackVersionFetch, 1);
          fetch->manager = self->manager != NULL ? g_object_ref (self->manager) : NULL;
          if (self->filter_loaders != NULL)
            fetch->filter_loaders = g_ptr_array_ref (self->filter_loaders);
          if (self->filter_versions != NULL)
            fetch->filter_versions = g_ptr_array_ref (self->filter_versions);
          fetch->project = nuvashalauncher_catalog_project_copy (p);
          fetch->use_curseforge = (p->provider == NUVASHALAUNCHER_PROVIDER_CURSEFORGE);

          if (p->provider == NUVASHALAUNCHER_PROVIDER_CURSEFORGE)
            {
              guint mod_id = (guint) g_ascii_strtoull (p->project_id, NULL, 10);
              const char *mc_ver = (self->filter_versions != NULL && self->filter_versions->len > 0)
                ? g_ptr_array_index (self->filter_versions, 0) : NULL;
              const char *loader = (self->filter_loaders != NULL && self->filter_loaders->len == 1)
                ? g_ptr_array_index (self->filter_loaders, 0) : NULL;
              nuvashalauncher_task_scope_release_when_done (
                nuvashalauncher_curseforge_files_async (
                  mod_id, mc_ver, loader,
                  on_batch_single_modpack_versions_ready, fetch),
                NULL);
            }
          else
            {
              g_autofree char *escaped_id = g_uri_escape_string (p->project_id, NULL, FALSE);
              g_autofree char *url =
                g_strdup_printf (NUVASHALAUNCHER_MODRINTH_URL "/project/%s/version", escaped_id);

              nuvashalauncher_task_scope_release_when_done (
                nuvashalauncher_download_json_cached_async (
                  nuvashalauncher_downloads_get_service (), url,
                  on_batch_single_modpack_versions_ready, fetch),
                NULL);
            }
        }
    }

  batch_modpack_confirm_free (confirm);
  g_object_unref (self);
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

  guint count = projects->len;
  const char *heading_format =
    ngettext ("Install the following modpack?", "Install the following modpacks?", count);
  g_autofree char *heading = g_strdup (heading_format);

  g_autoptr (GString) body = g_string_new (NULL);
  for (guint i = 0; i < projects->len; i++)
    {
      NuvashaLauncherCatalogProject *p = g_ptr_array_index (projects, i);
      g_string_append_printf (body, "%s\n", p->title != NULL ? p->title : p->project_id);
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

  BatchModpackConfirm *confirm = g_new0 (BatchModpackConfirm, 1);
  confirm->dialog = g_object_ref (self);
  confirm->projects = projects;

  g_object_set_data (G_OBJECT (alert), "nuvashalauncher-modpack-batch-confirm", confirm);
  adw_alert_dialog_choose (alert, GTK_WIDGET (self), NULL,
                           on_modpack_batch_confirmed, g_object_ref (self));
}
