/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Update discovery and batch installation for the content page. */
#include "content-page-private.h"
#include "util/errors.h"
#include "pages/instance/instance-page-private.h"
#include "content/content-install-model.h"
#include "modrinth/modrinth.h"
#include "curseforge/curseforge.h"
#include "util/i18n.h"
#include "util/settings.h"
#include "util/task.h"

#define UPDATE_CHECK_BATCH_SIZE 200
#define CF_UPDATE_CONCURRENCY 8

/* One file with an available update. */
typedef ContentUpdateItem UpdateItem;

/* One installed file eligible for a batch update check. */
typedef struct {
  char *sha1;
  char *filename;
  char *path;
  gboolean enabled;
} UpdateCandidate;

/* One CurseForge installed file eligible for an update check. */
typedef struct {
  guint mod_id;
  guint file_id;
  char *title;
  char *filename;
  char *path;
  gboolean enabled;
} CfUpdateCandidate;

/* State for an update check. */
typedef struct {
  NuvashaLauncherContentPage *page; /* weakly held */
  guint index;
  guint batch_end;
  guint cf_index;
  guint cf_in_flight;
  gboolean allow_unstable;
  GCancellable *cancellable;
  gboolean had_error;
  guint skipped_cf_no_key;
  guint blocked_cf_updates;
  GPtrArray *candidates;    /* UpdateCandidate* */
  GPtrArray *cf_candidates; /* CfUpdateCandidate* */
  GPtrArray *items;         /* UpdateItem* */
} UpdateRun;

static void update_check_next (UpdateRun *run);
static void update_check_cf_next (UpdateRun *run);

static void
cf_update_candidate_free (CfUpdateCandidate *candidate)
{
  if (candidate == NULL)
    return;

  g_free (candidate->title);
  g_free (candidate->filename);
  g_free (candidate->path);
  g_free (candidate);
}

static void
update_candidate_free (UpdateCandidate *candidate)
{
  if (candidate == NULL)
    return;

  g_free (candidate->sha1);
  g_free (candidate->filename);
  g_free (candidate->path);
  g_free (candidate);
}

static void
update_run_free (UpdateRun *run)
{
  if (run == NULL)
    return;

  if (run->page != NULL)
    g_object_remove_weak_pointer (G_OBJECT (run->page),
                                  (gpointer *) &run->page);
  g_cancellable_cancel (run->cancellable);
  g_clear_object (&run->cancellable);
  g_clear_pointer (&run->candidates, g_ptr_array_unref);
  g_clear_pointer (&run->cf_candidates, g_ptr_array_unref);
  g_clear_pointer (&run->items, g_ptr_array_unref);
  g_free (run);
}
  /* Update All: collect updates, confirm once, then install them. */

static void
start_sidebar_spinner (NuvashaLauncherContentPage *self)
{
  GtkWidget *ancestor = gtk_widget_get_ancestor (GTK_WIDGET (self),
                                                 NUVASHALAUNCHER_TYPE_INSTANCE_PAGE);
  if (ancestor == NULL || self->installed.sidebar_spinner != NULL)
    return;

  NuvashaLauncherInstancePage *instance = NUVASHALAUNCHER_INSTANCE_PAGE (ancestor);
  GtkListBoxRow *row = gtk_list_box_get_selected_row (instance->sidebar_list);
  if (row == NULL)
    return;

  /* Capture the row when Update is clicked, before the user can switch tabs. */
  GtkWidget *spinner = adw_spinner_new ();
  gtk_widget_set_size_request (spinner, 16, 16);
  gtk_widget_set_valign (spinner, GTK_ALIGN_CENTER);
  gtk_widget_set_tooltip_text (spinner, _("Fetching updates"));
  gtk_box_append (GTK_BOX (gtk_list_box_row_get_child (row)), spinner);
  watch_widget (&self->installed.sidebar_spinner, spinner);
}

static void
remove_sidebar_spinner (NuvashaLauncherContentPage *self)
{
  GtkWidget *spinner = self->installed.sidebar_spinner;
  if (spinner == NULL)
    return;

  watch_widget (&self->installed.sidebar_spinner, NULL);
  gtk_box_remove (GTK_BOX (gtk_widget_get_parent (spinner)), spinner);
}

void
nuvashalauncher_content_page_stop_update_check (NuvashaLauncherContentPage *self)
{
  remove_sidebar_spinner (self);
  UpdateRun *run = g_steal_pointer (&self->installed.update_run);
  update_run_free (run);
}

static void
update_item_free (UpdateItem *item)
{
  if (item == NULL)
    return;

  nuvashalauncher_modrinth_version_free (item->version);
  g_free (item->title);
  g_free (item->path);
  g_free (item);
}

void
nuvashalauncher_content_page_update_failed (NuvashaLauncherContentPage *self,
                                            gboolean reload)
{
  if (self == NULL)
    return;

  remove_sidebar_spinner (self);
  nuvashalauncher_content_install_model_finish_updates (self->install_model);
  g_clear_object (&self->installed.update_cancellable);
  if (reload)
    reload_installed (self);
}

/* Starts the confirmed update batch in parallel, or finishes when all items
 * have been consumed. */
void
update_batch_next (NuvashaLauncherContentPage *self)
{
  UpdateItem *item =
    nuvashalauncher_content_install_model_next_update (self->install_model,
                                                       NULL, NULL);

  if (item == NULL)
    {
      remove_sidebar_spinner (self);
      guint done = nuvashalauncher_content_install_model_finish_updates (self->install_model);

      g_clear_object (&self->installed.update_cancellable);

      if (done > 0)
        {
          g_autofree char *message = g_strdup_printf (
            ngettext ("Updated %u item", "Updated %u items", done), done);

          show_toast (self, message);
          reload_installed (self);
        }

      return;
    }

  g_autoptr (GPtrArray) batch = g_ptr_array_new ();
  g_ptr_array_add (batch, item);
  while ((item = nuvashalauncher_content_install_model_next_update (
                    self->install_model, NULL, NULL)) != NULL)
    g_ptr_array_add (batch, item);

  nuvashalauncher_content_page_start_update_batch (self, batch);
}

void
plan_stopped (NuvashaLauncherContentPage *self)
{
  if (self->install_model->updating)
    update_batch_next (self);
}

/* Handle the update confirmation result. */
static void
on_update_chosen (GObject *source, GAsyncResult *result, gpointer user_data)
{
  NuvashaLauncherContentPage *self = NUVASHALAUNCHER_CONTENT_PAGE (user_data);
  UpdateRun *run = g_object_get_data (G_OBJECT (source), "nuvashalauncher-update-run");
  const char *response =
    adw_alert_dialog_choose_finish (ADW_ALERT_DIALOG (source), result);

  if (run == NULL || self == NULL)
    {
      g_object_unref (self);
      return;
    }

  if (g_strcmp0 (response, "update") != 0)
    {
      remove_sidebar_spinner (self);
      self->installed.update_run = NULL;
      update_run_free (run);
      g_object_unref (self);
      return;
    }

  if (self->installed.sidebar_spinner != NULL)
    {
      gtk_widget_set_tooltip_text (self->installed.sidebar_spinner, _("Installing"));
      gtk_widget_set_visible (self->installed.sidebar_spinner, TRUE);
    }

  /* The whole list was confirmed: install each one. */
  g_cancellable_cancel (self->installed.update_cancellable);
  g_clear_object (&self->installed.update_cancellable);
  self->installed.update_cancellable = g_cancellable_new ();
  nuvashalauncher_content_install_model_start_updates (self->install_model,
                                                       g_steal_pointer (&run->items));
  self->installed.update_run = NULL;
  update_run_free (run);
  update_batch_next (self);

  g_object_unref (self);
}

/* Finish the update check and show the confirmation dialog or an up-to-date
 * message. */
static void
update_check_done (NuvashaLauncherContentPage *self, UpdateRun *run)
{
  self->installed.update_run = NULL;

  if (run->items->len == 0)
    {
      remove_sidebar_spinner (self);
      if (run->had_error)
        show_toast (self, _("Could not load versions. Try again."));
      else if (run->skipped_cf_no_key > 0)
        show_toast (self, _("Configure a CurseForge API key in Preferences to check CurseForge updates."));
      else if (run->blocked_cf_updates > 0)
        show_toast (self, _("Updates are available on CurseForge but require manual download."));
      else
        show_toast (self, _("Everything is up to date"));
      update_run_free (run);
      return;
    }

  if (self->installed.sidebar_spinner != NULL)
    gtk_widget_set_visible (self->installed.sidebar_spinner, FALSE);

  {
    guint count = run->items->len;
    const char *heading_str = NULL;
    switch (self->type)
      {
      case NUVASHALAUNCHER_CONTENT_MOD:
        heading_str = ngettext ("Update the following mod?", "Update the following mods?", count);
        break;
      case NUVASHALAUNCHER_CONTENT_RESOURCE_PACK:
        heading_str = ngettext ("Update the following resource pack?", "Update the following resource packs?", count);
        break;
      case NUVASHALAUNCHER_CONTENT_DATAPACK:
        heading_str = ngettext ("Update the following datapack?", "Update the following datapacks?", count);
        break;
      case NUVASHALAUNCHER_CONTENT_SHADER_PACK:
        heading_str = ngettext ("Update the following shader pack?", "Update the following shader packs?", count);
        break;
      default:
        heading_str = ngettext ("Update the following item?", "Update the following items?", count);
        break;
      }
    g_autofree char *heading = g_strdup (heading_str);
    g_autoptr (GString) body = g_string_new (NULL);
    AdwAlertDialog *alert = NULL;

    for (guint i = 0; i < run->items->len; i++)
      {
        UpdateItem *item = g_ptr_array_index (run->items, i);

        if (i > 0)
          g_string_append_c (body, '\n');

        g_string_append (body, item->title);
      }

    alert = ADW_ALERT_DIALOG (adw_alert_dialog_new (heading, body->str));
    adw_alert_dialog_set_heading_use_markup (alert, FALSE);
    adw_alert_dialog_set_body_use_markup (alert, FALSE);
    adw_alert_dialog_add_response (alert, "cancel", _("Cancel"));
    adw_alert_dialog_add_response (alert, "update", _("Confirm"));
    adw_alert_dialog_set_response_appearance (alert, "update",
                                              ADW_RESPONSE_SUGGESTED);
    adw_alert_dialog_set_default_response (alert, "cancel");
    adw_alert_dialog_set_close_response (alert, "cancel");
    g_object_set_data (G_OBJECT (alert), "nuvashalauncher-update-run", run);
    adw_alert_dialog_choose (alert, GTK_WIDGET (self), NULL, on_update_chosen,
                             g_object_ref (self));
  }
}

typedef struct
{
  GWeakRef page;
  GCancellable *cancellable;
  GHashTable *installed;
} UpdateLookup;

static UpdateLookup *
update_lookup_new (UpdateRun *run)
{
  UpdateLookup *lookup = g_new0 (UpdateLookup, 1);
  g_weak_ref_init (&lookup->page, run->page);
  lookup->cancellable = g_object_ref (run->cancellable);
  return lookup;
}

static void
update_lookup_free (UpdateLookup *lookup)
{
  g_weak_ref_clear (&lookup->page);
  g_clear_object (&lookup->cancellable);
  g_clear_pointer (&lookup->installed, g_hash_table_unref);
  g_free (lookup);
}

static void
update_check_finish_batch (UpdateRun *run)
{
  run->index = run->batch_end;
  update_check_next (run);
}

static void
on_updates_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                          gpointer user_data)
{
  UpdateLookup *lookup = user_data;
  g_autoptr (NuvashaLauncherContentPage) self = g_weak_ref_get (&lookup->page);
  g_autoptr (GError) error = NULL;
  g_autoptr (GHashTable) updates = nuvashalauncher_modrinth_updates_by_hashes_finish (result, &error);
  UpdateRun *run = self != NULL ? self->installed.update_run : NULL;

  if (run != NULL && run->cancellable == lookup->cancellable)
    {
      if (updates == NULL)
        run->had_error = TRUE;

      for (guint i = run->index; updates != NULL && i < run->batch_end; i++)
        {
          UpdateCandidate *candidate = g_ptr_array_index (run->candidates, i);
          NuvashaLauncherModrinthVersion *current = g_hash_table_lookup (lookup->installed, candidate->sha1);
          NuvashaLauncherModrinthVersion *version = g_hash_table_lookup (updates, candidate->sha1);
          if (current == NULL || version == NULL ||
              (!run->allow_unstable && g_strcmp0 (version->version_type, "release") != 0) ||
              nuvashalauncher_modrinth_version_has_hash (version, candidate->sha1))
            continue;

          g_autoptr (GDateTime) installed_date = current->date_published != NULL
            ? g_date_time_new_from_iso8601 (current->date_published, NULL) : NULL;
          g_autoptr (GDateTime) published = version->date_published != NULL
            ? g_date_time_new_from_iso8601 (version->date_published, NULL) : NULL;
          if (installed_date == NULL || published == NULL ||
              g_date_time_compare (published, installed_date) <= 0)
            continue;

          const char *title = current->project_id != NULL
            ? g_hash_table_lookup (self->browse.model->project_titles, current->project_id) : NULL;
          UpdateItem *item = g_new0 (UpdateItem, 1);
          item->version = nuvashalauncher_modrinth_version_copy (version);
          item->title = g_strdup (title != NULL ? title : candidate->filename);
          item->path = g_strdup (candidate->path);
          item->disabled = !candidate->enabled;
          g_ptr_array_add (run->items, item);
        }

      update_check_finish_batch (run);
    }

  update_lookup_free (lookup);
}

static void
on_installed_versions_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                             gpointer user_data)
{
  UpdateLookup *lookup = user_data;
  g_autoptr (NuvashaLauncherContentPage) self = g_weak_ref_get (&lookup->page);
  g_autoptr (GError) error = NULL;
  g_autoptr (GHashTable) installed = nuvashalauncher_modrinth_versions_by_hashes_finish (result, &error);
  UpdateRun *run = self != NULL ? self->installed.update_run : NULL;

  if (run != NULL && run->cancellable == lookup->cancellable)
    {
      if (installed == NULL)
        {
          run->had_error = TRUE;
          if (error != NULL && !nuvashalauncher_error_is_cancelled (error))
            show_toast (self, nuvashalauncher_error_message (error));
        }

      if (installed == NULL || g_hash_table_size (installed) == 0)
        update_check_finish_batch (run);
      else
        {
          g_autoptr (GPtrArray) hashes = g_ptr_array_new ();
          g_autoptr (GHashTable) seen = g_hash_table_new (g_str_hash, g_str_equal);
          for (guint i = run->index; i < run->batch_end; i++)
            {
              UpdateCandidate *candidate = g_ptr_array_index (run->candidates, i);
              if (g_hash_table_contains (installed, candidate->sha1) &&
                  g_hash_table_add (seen, candidate->sha1))
                g_ptr_array_add (hashes, candidate->sha1);
            }

          UpdateLookup *update = update_lookup_new (run);
          update->installed = g_steal_pointer (&installed);
          nuvashalauncher_task_scope_release_when_done (
            nuvashalauncher_modrinth_channel_updates_async (
              self->type, hashes, self->minecraft_version, self->loader,
              run->allow_unstable ? NULL : "release", on_updates_ready, update),
            run->cancellable);
        }
    }

  update_lookup_free (lookup);
}

typedef struct {
  GWeakRef page;
  GCancellable *cancellable;
  CfUpdateCandidate *candidate; /* borrowed from run->cf_candidates while run alive */
} CfUpdateLookup;

static void
cf_update_lookup_free (CfUpdateLookup *lookup)
{
  g_weak_ref_clear (&lookup->page);
  g_clear_object (&lookup->cancellable);
  g_free (lookup);
}

static void
on_cf_update_files_ready (GObject *source G_GNUC_UNUSED,
                          GAsyncResult *result, gpointer user_data)
{
  CfUpdateLookup *lookup = user_data;
  g_autoptr (NuvashaLauncherContentPage) self = g_weak_ref_get (&lookup->page);
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) files = nuvashalauncher_curseforge_files_finish (result, &error);
  UpdateRun *run = self != NULL ? self->installed.update_run : NULL;

  if (run != NULL && run->cancellable == lookup->cancellable)
    {
      if (run->cf_in_flight > 0)
        run->cf_in_flight--;

      if (files == NULL)
        {
          if (error != NULL && !nuvashalauncher_error_is_cancelled (error))
            run->had_error = TRUE;
        }
      else
        {
          CfUpdateCandidate *cand = lookup->candidate;
          NuvashaLauncherCurseforgeFile *best = NULL;
          gboolean has_blocked_newer = FALSE;

          for (guint i = 0; i < files->len; i++)
            {
              NuvashaLauncherCurseforgeFile *f = g_ptr_array_index (files, i);
              if (!run->allow_unstable && f->release_type != 1)
                continue;
              if (f->file_id <= cand->file_id)
                continue;
              if (f->download_url == NULL || f->download_url[0] == '\0')
                {
                  has_blocked_newer = TRUE;
                  continue;
                }
              if (best == NULL || f->file_id > best->file_id)
                best = f;
            }

          if (best != NULL)
            {
              UpdateItem *item = g_new0 (UpdateItem, 1);
              item->version = nuvashalauncher_curseforge_file_to_modrinth_version (best);
              item->title = g_strdup (cand->title != NULL ? cand->title : cand->filename);
              item->path = g_strdup (cand->path);
              item->disabled = !cand->enabled;
              g_ptr_array_add (run->items, item);
            }
          else if (has_blocked_newer)
            {
              run->blocked_cf_updates++;
            }
        }

      update_check_cf_next (run);
    }

  cf_update_lookup_free (lookup);
}

static void
update_check_cf_next (UpdateRun *run)
{
  NuvashaLauncherContentPage *self = run->page;

  if (self == NULL)
    {
      update_run_free (run);
      return;
    }

  while (run->cf_index < run->cf_candidates->len &&
         run->cf_in_flight < CF_UPDATE_CONCURRENCY)
    {
      CfUpdateCandidate *cand = g_ptr_array_index (run->cf_candidates, run->cf_index++);
      CfUpdateLookup *lookup = g_new0 (CfUpdateLookup, 1);
      g_weak_ref_init (&lookup->page, self);
      lookup->cancellable = g_object_ref (run->cancellable);
      lookup->candidate = cand;
      run->cf_in_flight++;

      const char *cf_loader = (self->type == NUVASHALAUNCHER_CONTENT_MOD) ? self->loader : NULL;
      nuvashalauncher_task_scope_release_when_done (
        nuvashalauncher_curseforge_files_async (
          cand->mod_id, self->minecraft_version, cf_loader,
          on_cf_update_files_ready, lookup),
        run->cancellable);
    }

  if (run->cf_index >= run->cf_candidates->len && run->cf_in_flight == 0)
    update_check_done (self, run);
}

static void
update_check_next (UpdateRun *run)
{
  NuvashaLauncherContentPage *self = run->page;

  if (self == NULL)
    {
      update_run_free (run);
      return;
    }

  if (run->index >= run->candidates->len)
    {
      update_check_cf_next (run);
      return;
    }

  run->batch_end = MIN (run->index + UPDATE_CHECK_BATCH_SIZE, run->candidates->len);
  g_autoptr (GPtrArray) hashes = g_ptr_array_new ();
  g_autoptr (GHashTable) seen = g_hash_table_new (g_str_hash, g_str_equal);

  for (guint i = run->index; i < run->batch_end; i++)
    {
      UpdateCandidate *candidate = g_ptr_array_index (run->candidates, i);
      if (g_hash_table_add (seen, candidate->sha1))
        g_ptr_array_add (hashes, candidate->sha1);
    }

  nuvashalauncher_task_scope_release_when_done (
    nuvashalauncher_modrinth_versions_by_hashes_async (
      hashes, on_installed_versions_ready, update_lookup_new (run)), run->cancellable);
}

void
nuvashalauncher_content_page_on_update_all_clicked (GtkButton *button G_GNUC_UNUSED,
                                                    gpointer user_data)
{
  NuvashaLauncherContentPage *self = NUVASHALAUNCHER_CONTENT_PAGE (user_data);
  if (self->installed.update_run != NULL || self->install_model->updating)
    return;

  UpdateRun *run = g_new0 (UpdateRun, 1);
  run->page = self;
  g_autoptr (GSettings) settings = nuvashalauncher_settings_open_gsettings ();
  run->allow_unstable = settings != NULL && g_settings_get_boolean (
    settings, NUVASHALAUNCHER_SETTINGS_ALLOW_UNSTABLE_CONTENT_UPDATES_KEY);
  run->cancellable = g_cancellable_new ();
  g_object_add_weak_pointer (G_OBJECT (self), (gpointer *) &run->page);
  run->candidates =
    g_ptr_array_new_with_free_func ((GDestroyNotify) update_candidate_free);
  run->cf_candidates =
    g_ptr_array_new_with_free_func ((GDestroyNotify) cf_update_candidate_free);
  run->items =
    g_ptr_array_new_with_free_func ((GDestroyNotify) update_item_free);

  if (self->installed.files != NULL)
    {
      gboolean has_cf_key = nuvashalauncher_curseforge_has_api_key ();
      for (guint i = 0; i < self->installed.files->len; i++)
        {
          NuvashaLauncherContentFile *file =
            g_ptr_array_index (self->installed.files, i);

          if (file->update_locked)
            continue;

          gint64 cf_pid = 0;
          gint64 cf_fid = 0;
          gboolean is_cf = FALSE;
          if (file->project_id != NULL && file->project_id[0] != '\0' &&
              file->version_id != NULL && file->version_id[0] != '\0')
            {
              char *end1 = NULL;
              char *end2 = NULL;
              cf_pid = g_ascii_strtoll (file->project_id, &end1, 10);
              cf_fid = g_ascii_strtoll (file->version_id, &end2, 10);
              if (end1 != file->project_id && *end1 == '\0' && cf_pid > 0 &&
                  end2 != file->version_id && *end2 == '\0' && cf_fid > 0 &&
                  (g_strcmp0 (file->provider, "CurseForge") == 0 ||
                   file->provider == NULL || file->provider[0] == '\0'))
                is_cf = TRUE;
            }

          if (is_cf)
            {
              if (has_cf_key)
                {
                  CfUpdateCandidate *cand = g_new0 (CfUpdateCandidate, 1);
                  cand->mod_id = (guint) cf_pid;
                  cand->file_id = (guint) cf_fid;
                  cand->title = g_strdup (file->project_name != NULL && *file->project_name != '\0'
                                            ? file->project_name : file->filename);
                  cand->filename = g_strdup (file->filename);
                  cand->path = g_strdup (file->path);
                  cand->enabled = file->enabled;
                  g_ptr_array_add (run->cf_candidates, cand);
                }
              else
                {
                  run->skipped_cf_no_key++;
                }
              continue;
            }

          if (file->sha1 == NULL || *file->sha1 == '\0')
            continue;

          {
            UpdateCandidate *cand = g_new0 (UpdateCandidate, 1);

            cand->sha1 = g_strdup (file->sha1);
            cand->filename = g_strdup (file->filename);
            cand->path = g_strdup (file->path);
            cand->enabled = file->enabled;
            g_ptr_array_add (run->candidates, cand);
          }
        }
    }

  start_sidebar_spinner (self);
  self->installed.update_run = run;
  update_check_next (run);
}
