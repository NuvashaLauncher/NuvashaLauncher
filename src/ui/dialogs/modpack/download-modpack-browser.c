/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Modrinth modpack browsing and search. */
#include "download-modpack-dialog-private.h"
#include "curseforge/curseforge.h"
#include "util/settings.h"
#include "content/content-format.h"
#include "download/downloads.h"
#include "download/download.h"
#include "widgets/ui-feedback.h"
#include "widgets/filter-entry.h"
#include "util/i18n.h"
#include "widgets/icons.h"
#include "widgets/modrinth-browser-ui.h"
#include "modpack/modpack.h"
#include "modrinth/modrinth.h"
#include "minecraft/minecraft-versions.h"
#include "util/task.h"
#include <json-glib/json-glib.h>
#include <string.h>

#define RESULTS_PER_PAGE 20
#define SEARCH_DELAY_MS 500

static void run_search (NuvashaLauncherDownloadModpackDialog *self, gboolean append);
static void on_search_done (GObject *, GAsyncResult *, gpointer);
static void on_modpack_filter_changed (GtkWidget *, gpointer);

typedef struct {
  NuvashaLauncherDownloadModpackDialog *dialog;
} VersionCatalogAsk;

static void
version_catalog_ask_free (VersionCatalogAsk *ask)
{
  g_object_unref (ask->dialog);
  g_free (ask);
}

static VersionCatalogAsk *
version_catalog_ask_new (NuvashaLauncherDownloadModpackDialog *dialog)
{
  VersionCatalogAsk *ask = g_new0 (VersionCatalogAsk, 1);
  ask->dialog = g_object_ref (dialog);
  return ask;
}

static void
on_version_catalog_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                          gpointer user_data)
{
  VersionCatalogAsk *ask = user_data;
  NuvashaLauncherDownloadModpackDialog *self = ask->dialog;
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherVersionManifest) manifest =
    nuvashalauncher_version_manifest_fetch_finish (result, &error);

  if (manifest != NULL && self->filter_version_model != NULL)
    {
      for (guint i = 0; i < manifest->entries->len; i++)
        {
          const NuvashaLauncherVersionEntry *entry =
            g_ptr_array_index (manifest->entries, i);

          if (entry->type == NUVASHALAUNCHER_MC_TYPE_RELEASE)
            gtk_string_list_append (self->filter_version_model, entry->id);
        }

    }

  g_clear_pointer (&self->version_catalog, nuvashalauncher_task_scope_unref);
  version_catalog_ask_free (ask);
}

static void
on_modpack_version_changed (GObject *object G_GNUC_UNUSED,
                            GParamSpec *pspec G_GNUC_UNUSED,
                            gpointer user_data)
{
  NuvashaLauncherDownloadModpackDialog *self = user_data;
  guint selected = gtk_drop_down_get_selected (self->filter_version_dropdown);

  g_ptr_array_set_size (self->filter_versions, 0);
  if (selected > 0)
    g_ptr_array_add (self->filter_versions, g_strdup (
      gtk_string_list_get_string (self->filter_version_model, selected)));

  on_modpack_filter_changed (NULL, self);
}

static void on_search_changed (GtkEditable *editable, gpointer user_data);

static void
on_modpack_filter_changed (GtkWidget *widget G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherDownloadModpackDialog *self = user_data;
  self->offset = 0;
  on_search_changed (NULL, self);
}

static void
on_modpack_sort_changed (GObject *object G_GNUC_UNUSED, GParamSpec *pspec G_GNUC_UNUSED,
                         gpointer user_data)
{
  NuvashaLauncherDownloadModpackDialog *self = user_data;
  GtkDropDown *drop = GTK_DROP_DOWN (object);
  /* API values follow the dropdown order, never its translated labels. */
  static const char *const sort_values[] = {
    "downloads", "relevance", "newest", "updated", "follows"
  };
  guint selected = gtk_drop_down_get_selected (drop);

  if (selected >= G_N_ELEMENTS (sort_values))
    return;
  g_free (self->sort);
  self->sort = g_strdup (sort_values[selected]);
  on_modpack_filter_changed (NULL, self);
}

static void
on_modpack_category_toggled (GtkCheckButton *button, gpointer user_data)
{
  NuvashaLauncherDownloadModpackDialog *self =
    NUVASHALAUNCHER_DOWNLOAD_MODPACK_DIALOG (user_data);
  const char *category =
    g_object_get_data (G_OBJECT (button), "nuvashalauncher-category");

  if (category == NULL || self->filter_categories == NULL)
    return;

  if (gtk_check_button_get_active (button))
    g_ptr_array_add (self->filter_categories, g_strdup (category));
  else
    {
      GPtrArray *kept = g_ptr_array_new_with_free_func (g_free);
      for (guint i = 0; i < self->filter_categories->len; i++)
        {
          const char *one = g_ptr_array_index (self->filter_categories, i);
          if (g_strcmp0 (one, category) != 0)
            g_ptr_array_add (kept, g_strdup (one));
        }
      g_clear_pointer (&self->filter_categories, g_ptr_array_unref);
      self->filter_categories = kept;
    }

  on_modpack_filter_changed (NULL, self);
}

static void on_modpack_filter_popover_show (GtkWidget *widget, gpointer user_data);

static void
show_modpack_categories_error (NuvashaLauncherDownloadModpackDialog *self, const GError *error)
{
  if (self->filter_categories_box == NULL)
    return;
  GtkWidget *child;
  while ((child = gtk_widget_get_first_child (GTK_WIDGET (self->filter_categories_box))))
    gtk_box_remove (self->filter_categories_box, child);

  GtkBox *box = GTK_BOX (gtk_box_new (GTK_ORIENTATION_VERTICAL, 6));
  GtkLabel *label = GTK_LABEL (gtk_label_new (
    error != NULL ? nuvashalauncher_error_message (error) : _("Could not load categories")));
  gtk_label_set_wrap (label, TRUE);
  gtk_widget_add_css_class (GTK_WIDGET (label), "dim-label");
  gtk_widget_set_size_request (GTK_WIDGET (box), 220, -1);
  gtk_widget_set_margin_top (GTK_WIDGET (box), 6);
  GtkButton *retry = GTK_BUTTON (gtk_button_new_with_label (_("Retry")));
  gtk_box_append (box, GTK_WIDGET (label));
  gtk_box_append (box, GTK_WIDGET (retry));
  gtk_box_append (self->filter_categories_box, GTK_WIDGET (box));
  g_signal_connect_object (retry, "clicked",
                           G_CALLBACK (on_modpack_filter_popover_show), self, 0);
}

static void
on_modpack_categories_ready (GObject *source G_GNUC_UNUSED,
                             GAsyncResult *result,
                             gpointer user_data)
{
  g_autoptr (NuvashaLauncherDownloadModpackDialog) self = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) categories =
    nuvashalauncher_modrinth_categories_finish (result, &error);

  if (self->use_curseforge)
    return;

  g_clear_pointer (&self->categories_op, nuvashalauncher_task_scope_unref);
  if (self->filter_categories_box == NULL)
    return;
  if (categories == NULL)
    {
      self->categories_loaded = FALSE;
      if (!nuvashalauncher_error_is_cancelled (error))
        show_modpack_categories_error (self, error);
      return;
    }

  self->categories_loaded = TRUE;
  GtkWidget *child;
  while ((child = gtk_widget_get_first_child (GTK_WIDGET (self->filter_categories_box))))
    gtk_box_remove (self->filter_categories_box, child);
  g_autofree char *current = NULL;
  for (guint i = 0; i < categories->len; i++)
    {
      NuvashaLauncherModrinthCategory *category = g_ptr_array_index (categories, i);
      if (g_strcmp0 (current, category->header) != 0)
        {
          g_autofree char *heading_label =
            category->header != NULL
              ? nuvashalauncher_modrinth_category_label (category->header)
              : g_strdup (_("Other"));
          GtkLabel *heading = GTK_LABEL (gtk_label_new (heading_label));
          g_free (current);
          current = g_strdup (category->header != NULL ? category->header : "other");
          gtk_label_set_xalign (heading, 0.0);
          gtk_widget_add_css_class (GTK_WIDGET (heading), "caption");
          gtk_widget_add_css_class (GTK_WIDGET (heading), "dim-label");
          gtk_widget_set_margin_top (GTK_WIDGET (heading), 6);
          gtk_widget_set_margin_start (GTK_WIDGET (heading), 6);
          gtk_box_append (self->filter_categories_box, GTK_WIDGET (heading));
        }
      g_autofree char *label_text =
        nuvashalauncher_modrinth_category_label (category->name);
      GtkWidget *button = gtk_check_button_new_with_label (label_text);
      gtk_widget_add_css_class (button, "flat");
      gtk_widget_set_hexpand (button, TRUE);
      gtk_widget_set_halign (button, GTK_ALIGN_FILL);
      g_object_set_data_full (G_OBJECT (button), "nuvashalauncher-category",
                              g_strdup (category->name), g_free);
      g_signal_connect_object (button, "toggled",
                               G_CALLBACK (on_modpack_category_toggled), self, 0);
      gtk_box_append (self->filter_categories_box, button);
    }
}

static void
on_modpack_cf_categories_ready (GObject *source G_GNUC_UNUSED,
                                GAsyncResult *result,
                                gpointer user_data)
{
  g_autoptr (NuvashaLauncherDownloadModpackDialog) self = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) cats =
    nuvashalauncher_curseforge_categories_finish (result, &error);

  if (!self->use_curseforge)
    return;

  g_clear_pointer (&self->categories_op, nuvashalauncher_task_scope_unref);
  if (self->filter_categories_box == NULL)
    return;
  if (cats == NULL)
    {
      self->categories_loaded = FALSE;
      if (!nuvashalauncher_error_is_cancelled (error))
        show_modpack_categories_error (self, error);
      return;
    }

  self->categories_loaded = TRUE;
  GtkWidget *child;
  while ((child = gtk_widget_get_first_child (GTK_WIDGET (self->filter_categories_box))))
    gtk_box_remove (self->filter_categories_box, child);

  if (cats->len > 0)
    {
      GtkLabel *heading = GTK_LABEL (gtk_label_new (_("Categories")));
      gtk_label_set_xalign (heading, 0.0);
      gtk_widget_add_css_class (GTK_WIDGET (heading), "caption");
      gtk_widget_add_css_class (GTK_WIDGET (heading), "dim-label");
      gtk_widget_set_margin_top (GTK_WIDGET (heading), 6);
      gtk_widget_set_margin_start (GTK_WIDGET (heading), 6);
      gtk_box_append (self->filter_categories_box, GTK_WIDGET (heading));

      for (guint i = 0; i < cats->len; i++)
        {
          NuvashaLauncherCurseforgeCategory *cat = g_ptr_array_index (cats, i);
          GtkWidget *button = gtk_check_button_new_with_label (cat->name);
          gtk_widget_add_css_class (button, "flat");
          gtk_widget_set_hexpand (button, TRUE);
          gtk_widget_set_halign (button, GTK_ALIGN_FILL);
          g_object_set_data_full (G_OBJECT (button), "nuvashalauncher-category",
                                  g_strdup_printf ("%u", cat->id), g_free);
          g_signal_connect_object (button, "toggled",
                                   G_CALLBACK (on_modpack_category_toggled), self, 0);
          gtk_box_append (self->filter_categories_box, button);
        }
    }
}

static void
on_modpack_filter_popover_show (GtkWidget *widget G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherDownloadModpackDialog *self =
    NUVASHALAUNCHER_DOWNLOAD_MODPACK_DIALOG (user_data);

  if (self->categories_loaded || self->categories_op != NULL)
    return;

  if (self->use_curseforge)
    self->categories_op = nuvashalauncher_curseforge_categories_async (
      NUVASHALAUNCHER_CONTENT_MODPACK, on_modpack_cf_categories_ready, g_object_ref (self));
  else
    self->categories_op = nuvashalauncher_modrinth_categories_async (
      "modpack", on_modpack_categories_ready, g_object_ref (self));
}

static void
on_modpack_provider_changed (GObject *object, GParamSpec *pspec G_GNUC_UNUSED,
                             gpointer user_data)
{
  NuvashaLauncherDownloadModpackDialog *self =
    NUVASHALAUNCHER_DOWNLOAD_MODPACK_DIALOG (user_data);
  gboolean want_cf = (gtk_drop_down_get_selected (GTK_DROP_DOWN (object)) == 1);

  if (want_cf == self->use_curseforge)
    return;

  self->use_curseforge = want_cf;
  nuvashalauncher_settings_set_prefer_curseforge (want_cf);
  modpack_dialog_clear_selection (self);
  g_ptr_array_set_size (self->filter_categories, 0);
  self->categories_loaded = FALSE;
  if (self->categories_op != NULL)
    {
      nuvashalauncher_task_scope_cancel (self->categories_op);
      g_clear_pointer (&self->categories_op, nuvashalauncher_task_scope_unref);
    }
  if (self->filter_categories_box != NULL)
    {
      GtkWidget *child;
      while ((child = gtk_widget_get_first_child (GTK_WIDGET (self->filter_categories_box))))
        gtk_box_remove (self->filter_categories_box, child);
      if (gtk_widget_get_mapped (GTK_WIDGET (self->filter_categories_box)))
        on_modpack_filter_popover_show (NULL, self);
    }

  run_search (self, FALSE);
}

static void
on_modpack_loader_toggled (GtkCheckButton *button, gpointer user_data)
{
  NuvashaLauncherDownloadModpackDialog *self =
    NUVASHALAUNCHER_DOWNLOAD_MODPACK_DIALOG (user_data);
  const char *loader =
    g_object_get_data (G_OBJECT (button), "nuvashalauncher-loader");

  if (loader == NULL || self->filter_loaders == NULL)
    return;

  if (gtk_check_button_get_active (button))
    {
      gboolean seen = FALSE;
      for (guint i = 0; i < self->filter_loaders->len; i++)
        if (g_strcmp0 (g_ptr_array_index (self->filter_loaders, i), loader) == 0)
          {
            seen = TRUE;
            break;
          }
      if (!seen)
        g_ptr_array_add (self->filter_loaders, g_strdup (loader));
    }
  else
    {
      GPtrArray *kept = g_ptr_array_new_with_free_func (g_free);
      for (guint i = 0; i < self->filter_loaders->len; i++)
        {
          const char *one = g_ptr_array_index (self->filter_loaders, i);
          if (g_strcmp0 (one, loader) != 0)
            g_ptr_array_add (kept, g_strdup (one));
        }
      g_clear_pointer (&self->filter_loaders, g_ptr_array_unref);
      self->filter_loaders = kept;
    }

  on_modpack_filter_changed (NULL, self);
}

/* ---------------------------------------------------------- *
 * The browser page
 * ---------------------------------------------------------- */

static gboolean
on_search_timeout (gpointer user_data)
{
  NuvashaLauncherDownloadModpackDialog *self = NUVASHALAUNCHER_DOWNLOAD_MODPACK_DIALOG (user_data);

  nuvashalauncher_task_scope_forget_source (self->scope, self->debounce);
  self->debounce = 0;
  run_search (self, FALSE);

  return G_SOURCE_REMOVE;
}

static void
on_search_changed (GtkEditable *editable G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherDownloadModpackDialog *self = NUVASHALAUNCHER_DOWNLOAD_MODPACK_DIALOG (user_data);

  if (self->debounce != 0)
    nuvashalauncher_task_scope_remove_source (self->scope, self->debounce);

  self->debounce = g_timeout_add (SEARCH_DELAY_MS, on_search_timeout, self);
  g_source_set_name_by_id (self->debounce, "nuvashalauncher-modpack-search-debounce");
  nuvashalauncher_task_scope_track_source (self->scope, self->debounce);
}

/* The list is scrolled to its end: ask for the next page. Only one page
 * is ever on its way and there is nothing to ask for once the total is
 * reached.
 *
 * GTK4 has no edge-reached signal on GtkScrolledWindow, so the adjustment
 * is watched instead. */
static void
on_scroll_changed (GtkAdjustment *adjustment, gpointer user_data)
{
  NuvashaLauncherDownloadModpackDialog *self = NUVASHALAUNCHER_DOWNLOAD_MODPACK_DIALOG (user_data);
  gdouble at_end;

  if (self->loading_page)
    return;

  if ((guint64) self->offset >= self->total)
    return;

  at_end = gtk_adjustment_get_upper (adjustment) -
           gtk_adjustment_get_page_size (adjustment) -
           gtk_adjustment_get_step_increment (adjustment);

  if (gtk_adjustment_get_value (adjustment) < at_end)
    return;

  run_search (self, TRUE);
}

/* Retry a failed results page. */
static void
on_retry_page (NuvashaLauncherDownloadModpackDialog *self)
{
  if (self->loading_page)
    return;

  gtk_widget_set_visible (GTK_WIDGET (self->retry_row), FALSE);
  run_search (self, TRUE);
}

/* ---------------------------------------------------------- *
 * Modpack Selection & Batch Install
 * ---------------------------------------------------------- */

static void
update_modpack_selection_ui (NuvashaLauncherDownloadModpackDialog *self)
{
  if (self->selection_bar == NULL)
    return;

  guint count = self->selected_projects != NULL
                  ? g_hash_table_size (self->selected_projects)
                  : 0;

  if (count == 0)
    {
      gtk_action_bar_set_revealed (self->selection_bar, FALSE);
      gtk_widget_set_sensitive (GTK_WIDGET (self->selection_bar), FALSE);
      return;
    }

  const char *format = ngettext ("%u modpack selected", "%u modpacks selected", count);
  g_autofree char *text = g_strdup_printf (format, count);
  gtk_label_set_text (self->selection_label, text);
  gtk_action_bar_set_revealed (self->selection_bar, TRUE);
  gtk_widget_set_sensitive (GTK_WIDGET (self->selection_bar), TRUE);
}

static void
on_modpack_row_toggled (NuvashaLauncherModrinthProject *project,
                        gboolean                        selected,
                        gpointer                        user_data)
{
  NuvashaLauncherDownloadModpackDialog *self =
    NUVASHALAUNCHER_DOWNLOAD_MODPACK_DIALOG (user_data);

  nuvashalauncher_modrinth_selection_set (&self->selected_projects, project, selected);
  update_modpack_selection_ui (self);
}

static void
on_modpack_row_versions (NuvashaLauncherModrinthProject *project,
                         gpointer                        user_data)
{
  modpack_choose_version (NUVASHALAUNCHER_DOWNLOAD_MODPACK_DIALOG (user_data), project);
}

void
modpack_dialog_clear_selection (NuvashaLauncherDownloadModpackDialog *self)
{
  if (self == NULL)
    return;

  nuvashalauncher_modrinth_selection_clear (self->selected_projects, self->results_store);
  update_modpack_selection_ui (self);
}

static void
on_modpack_batch_install_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherDownloadModpackDialog *self =
    NUVASHALAUNCHER_DOWNLOAD_MODPACK_DIALOG (user_data);
  GPtrArray *projects = nuvashalauncher_modrinth_selection_collect (self->selected_projects);

  if (projects != NULL)
    modpack_dialog_install_batch (self, projects);
}

static void
on_retry_initial_search (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherDownloadModpackDialog *self =
    NUVASHALAUNCHER_DOWNLOAD_MODPACK_DIALOG (user_data);

  if (self->loading_page)
    return;

  run_search (self, FALSE);
}

static GtkWidget *
make_search_retry_button (NuvashaLauncherDownloadModpackDialog *self)
{
  GtkWidget *btn = gtk_button_new_with_label (_("Retry"));
  gtk_widget_add_css_class (btn, "pill");
  gtk_widget_add_css_class (btn, "suggested-action");
  gtk_widget_set_halign (btn, GTK_ALIGN_CENTER);
  g_signal_connect_object (btn, "clicked", G_CALLBACK (on_retry_initial_search),
                           self, 0);
  return btn;
}

static void
results_arrived (NuvashaLauncherDownloadModpackDialog *self, NuvashaLauncherModrinthResults *results,
                 gboolean append)
{
  if (!append)
    {
      g_list_store_remove_all (self->results_store);
      g_clear_pointer (&self->hits, g_ptr_array_unref);
      self->hits = g_ptr_array_new_with_free_func (
          (GDestroyNotify) nuvashalauncher_modrinth_project_free);
      self->total = results != NULL ? results->total_hits : 0;
      g_hash_table_remove_all (self->seen_ids);

      /* A new search starts at the top of the list. */
      {
        GtkWidget *scroller =
          gtk_widget_get_ancestor (GTK_WIDGET (self->results_list_view),
                                   GTK_TYPE_SCROLLED_WINDOW);

        if (scroller != NULL)
          {
            GtkAdjustment *adjustment =
              gtk_scrolled_window_get_vadjustment (
                GTK_SCROLLED_WINDOW (scroller));

            gtk_adjustment_set_value (adjustment,
                                      gtk_adjustment_get_lower (adjustment));
          }
      }
    }

  if (results != NULL)
    {
      g_autoptr (GPtrArray) batch = g_ptr_array_new_with_free_func (g_object_unref);

      for (guint i = 0; i < results->projects->len; i++)
        {
          NuvashaLauncherModrinthProject *project =
              g_ptr_array_index (results->projects, i);

          if (g_hash_table_contains (self->seen_ids, project->project_id))
            continue;

          g_hash_table_add (self->seen_ids, g_strdup (project->project_id));
          NuvashaLauncherModrinthProject *stored =
            nuvashalauncher_modrinth_project_copy (project);
          g_ptr_array_add (self->hits, stored);

          gboolean selected = self->selected_projects != NULL &&
                              g_hash_table_contains (self->selected_projects,
                                                     stored->project_id);
          g_ptr_array_add (batch, nuvashalauncher_modrinth_row_item_new (stored, selected));
        }

      if (batch->len > 0)
        g_list_store_splice (self->results_store,
                             g_list_model_get_n_items (G_LIST_MODEL (self->results_store)),
                             0, batch->pdata, batch->len);
    }

  self->offset += results != NULL ? results->projects->len : 0;

  /* One state at a time: the list, the empty words, or the error. */
  if (self->results_list_view != NULL)
    {
      gboolean empty = self->hits == NULL || self->hits->len == 0;

      adw_view_stack_set_visible_child_name (
          self->results_stack, empty ? "empty" : "results");
    }

  gtk_widget_set_visible (GTK_WIDGET (self->loading_more), FALSE);
  gtk_widget_set_visible (GTK_WIDGET (self->retry_row), FALSE);

  self->loading_page = FALSE;
}

static void
run_search (NuvashaLauncherDownloadModpackDialog *self, gboolean append)
{
  const char *query =
    gtk_editable_get_text (GTK_EDITABLE (self->search_entry));
  g_autofree char *url = NULL;
  g_autoptr (NuvashaLauncherModrinthSearch) search =
    g_new0 (NuvashaLauncherModrinthSearch, 1);
  typedef struct {
    NuvashaLauncherDownloadModpackDialog *dialog;
    guint generation;
    gboolean use_curseforge;
  } SearchAsk;
  SearchAsk *ask = NULL;

  if (self->search != NULL)
    g_cancellable_cancel (self->search);

  g_clear_object (&self->search);
  self->search = g_cancellable_new ();

  if (self->debounce != 0)
    {
      /* The debounce source belongs to the dialog scope. Removing it
         through the scope also forgets its ID, so a later recycled GLib
         source ID cannot be removed during scope teardown. */
      nuvashalauncher_task_scope_remove_source (self->scope, self->debounce);
      self->debounce = 0;
    }

  if (!append)
    self->offset = 0;

  self->loading_page = TRUE;
  self->append = append;
  ask = g_new0 (SearchAsk, 1);
  ask->dialog = g_object_ref (self);
  ask->generation = ++self->search_generation;
  ask->use_curseforge = self->use_curseforge;

  /* Show the full loading state for the first page and an inline spinner for
     subsequent pages. */
  if (!append)
    adw_view_stack_set_visible_child_name (self->results_stack,
                                      "loading");
  else
    {
      gtk_widget_set_visible (GTK_WIDGET (self->loading_more), TRUE);
      gtk_widget_set_visible (GTK_WIDGET (self->retry_row), FALSE);
    }

  search->type = NUVASHALAUNCHER_CONTENT_MODPACK;
  search->query = g_strdup (query != NULL ? query : "");
  search->minecraft_versions = self->filter_versions != NULL
    ? g_ptr_array_ref (self->filter_versions) : NULL;
  search->loaders = self->filter_loaders != NULL
    ? g_ptr_array_ref (self->filter_loaders) : NULL;
  search->categories = self->filter_categories != NULL && self->filter_categories->len > 0
    ? g_ptr_array_ref (self->filter_categories) : NULL;
  search->sort = g_strdup (self->sort != NULL ? self->sort :
                           (query == NULL || *query == '\0' ? "downloads" : "relevance"));
  search->offset = self->offset;
  search->limit = RESULTS_PER_PAGE;
  url = nuvashalauncher_modrinth_search_url (search);

  /* The callback holds a reference, so closing the dialog while a search
   * is in flight finalizes it, and a callback that then reads self would
   * be reading freed memory. */
  if (self->use_curseforge)
    {
      const char *mc_ver = (self->filter_versions != NULL && self->filter_versions->len > 0)
        ? g_ptr_array_index (self->filter_versions, 0) : NULL;
      guint sort_field = (query != NULL && *query != '\0') ? 1 : 6; /* Featured or TotalDownloads */
      if (g_strcmp0 (self->sort, "downloads") == 0)
        sort_field = 6;
      else if (g_strcmp0 (self->sort, "relevance") == 0)
        sort_field = 1;
      else if (g_strcmp0 (self->sort, "updated") == 0)
        sort_field = 3;
      else if (g_strcmp0 (self->sort, "newest") == 0)
        sort_field = 11;
      else if (g_strcmp0 (self->sort, "follows") == 0)
        sort_field = 2;

      NuvashaLauncherCurseforgeSearchQuery cf_q = {
        .type = NUVASHALAUNCHER_CONTENT_MODPACK,
        .query = query != NULL ? query : "",
        .minecraft_version = mc_ver,
        .loaders = self->filter_loaders,
        .category_ids = self->filter_categories,
        .sort_field = sort_field,
        .index = self->offset,
        .page_size = RESULTS_PER_PAGE,
      };
      nuvashalauncher_task_scope_release_when_done (
        nuvashalauncher_curseforge_search_async (&cf_q, on_search_done, ask),
        self->search);
      return;
    }

  nuvashalauncher_task_scope_release_when_done (
    nuvashalauncher_download_json_cached_async (nuvashalauncher_downloads_get_service (), url, on_search_done, ask),
    self->search);
}

/* Every operation of this dialog hands its callback a reference it gives
   back here: the dialog may be closed, and finalized, while the work is
   still going on. */
void
operation_done (gpointer user_data)
{
  g_object_unref (user_data);
}

static void
on_search_done (GObject *source G_GNUC_UNUSED,
                GAsyncResult *result,
                gpointer user_data)
{
  typedef struct {
    NuvashaLauncherDownloadModpackDialog *dialog;
    guint generation;
    gboolean use_curseforge;
  } SearchAsk;
  SearchAsk *ask = user_data;
  NuvashaLauncherDownloadModpackDialog *self = ask->dialog;
  g_autoptr (GError) error = NULL;
  g_autoptr (JsonParser) parser = NULL;
  g_autoptr (NuvashaLauncherModrinthResults) results = NULL;

  if (ask->use_curseforge)
    {
      g_autoptr (NuvashaLauncherCurseforgeSearchResult) cf_res =
        nuvashalauncher_curseforge_search_finish (result, &error);
      if (ask->generation != self->search_generation ||
          self->closed || self->results_store == NULL)
        {
          g_object_unref (self);
          g_free (ask);
          return;
        }
      if (cf_res == NULL)
        {
          if (!nuvashalauncher_error_is_cancelled (error))
            {
              self->loading_page = FALSE;
              if (self->append)
                {
                  nuvashalauncher_ui_error_label (self->retry_label, error);
                  gtk_widget_set_visible (GTK_WIDGET (self->loading_more), FALSE);
                  gtk_widget_set_visible (GTK_WIDGET (self->retry_row), TRUE);
                }
              else
                {
                  g_autofree char *escaped =
                    g_markup_escape_text (nuvashalauncher_error_message (error), -1);
                  adw_status_page_set_child (self->error_status, make_search_retry_button (self));
                  adw_status_page_set_title (ADW_STATUS_PAGE (self->error_status),
                                             _("Could not search CurseForge"));
                  adw_status_page_set_description (ADW_STATUS_PAGE (self->error_status), escaped);
                  adw_view_stack_set_visible_child_name (self->results_stack, "error");
                }
            }
          g_object_unref (self);
          g_free (ask);
          return;
        }
      results = g_new0 (NuvashaLauncherModrinthResults, 1);
      results->total_hits = cf_res->total_count;
      results->projects = g_ptr_array_new_with_free_func (
        (GDestroyNotify) nuvashalauncher_modrinth_project_free);
      for (guint i = 0; i < cf_res->projects->len; i++)
        g_ptr_array_add (results->projects,
                         nuvashalauncher_curseforge_project_to_modrinth (
                           g_ptr_array_index (cf_res->projects, i)));
    }
  else
    {
      parser = nuvashalauncher_download_json_finish (result, &error);
    }

  if (ask->generation != self->search_generation ||
      self->closed || self->results_store == NULL)
    {
      g_object_unref (self);
      g_free (ask);
      return;
    }

  if (!ask->use_curseforge && parser == NULL)
    {
      if (!g_error_matches (error, NUVASHALAUNCHER_DOWNLOAD_ERROR,
                            NUVASHALAUNCHER_DOWNLOAD_ERROR_CANCELLED))
        {
          self->loading_page = FALSE;

          if (self->append)
            {
              /* A page that failed is offered again from the list. */
              nuvashalauncher_ui_error_label (self->retry_label, error);
              gtk_widget_set_visible (GTK_WIDGET (self->loading_more), FALSE);
              gtk_widget_set_visible (GTK_WIDGET (self->retry_row), TRUE);
            }
          else
            {
              g_autofree char *escaped =
                g_markup_escape_text (nuvashalauncher_error_message (error), -1);
              adw_status_page_set_child (self->error_status,
                                         make_search_retry_button (self));

              adw_status_page_set_title (
                ADW_STATUS_PAGE (self->error_status),
                 _("Could not search Modrinth"));
              adw_status_page_set_description (
                ADW_STATUS_PAGE (self->error_status), escaped);
              adw_view_stack_set_visible_child_name (self->results_stack,
                                                     "error");
            }
        }

      g_object_unref (self);
      g_free (ask);
      return;
    }

  if (results == NULL)
    results = nuvashalauncher_modrinth_results_from_node (
      json_parser_get_root (parser), &error);

  if (results == NULL)
    {
      self->loading_page = FALSE;

      if (self->append)
        {
          nuvashalauncher_ui_error_label (self->retry_label, error);
          gtk_widget_set_visible (GTK_WIDGET (self->loading_more), FALSE);
          gtk_widget_set_visible (GTK_WIDGET (self->retry_row), TRUE);
        }
      else
        {
          g_autofree char *escaped = g_markup_escape_text (nuvashalauncher_error_message (error), -1);
          adw_status_page_set_child (self->error_status,
                                     make_search_retry_button (self));

          adw_status_page_set_title (ADW_STATUS_PAGE (self->error_status),
                                      _("The service returned an invalid response. Try again later."));
          adw_status_page_set_description (
            ADW_STATUS_PAGE (self->error_status), escaped);
          adw_view_stack_set_visible_child_name (self->results_stack,
                                                 "error");
        }

      g_object_unref (self);
      g_free (ask);
      return;
    }

  results_arrived (self, results, self->append);
  g_object_unref (self);
  g_free (ask);
}

void
build_browse_page (NuvashaLauncherDownloadModpackDialog *self, gboolean start_search)
{
  g_type_ensure (NUVASHALAUNCHER_TYPE_FILTER_ENTRY);
  GtkWidget *page = NULL;
  GtkBox *root = GTK_BOX (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  GtkBox *box = GTK_BOX (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  g_autoptr (GtkBuilder) toolbar_builder = gtk_builder_new_from_resource (
    "/io/github/nuvashalauncher/nuvashalauncher/ui/modpack-browser-toolbar.ui");
  GtkBox *top = GTK_BOX (gtk_builder_get_object (toolbar_builder, "top"));
  GtkScrolledWindow *scroller = GTK_SCROLLED_WINDOW (gtk_scrolled_window_new ());
  g_autoptr (GtkBuilder) states_builder = gtk_builder_new_from_resource (
    "/io/github/nuvashalauncher/nuvashalauncher/ui/modpack-browser-states.ui");
  GtkBox *loading = GTK_BOX (gtk_builder_get_object (states_builder, "loading"));
  GtkBox *loading_more = GTK_BOX (gtk_builder_get_object (states_builder, "loading_more"));
  GtkBox *retry_row = GTK_BOX (gtk_builder_get_object (states_builder, "retry_row"));
  GtkLabel *retry_label = GTK_LABEL (gtk_builder_get_object (states_builder, "retry_label"));
  GtkButton *retry_button = GTK_BUTTON (gtk_builder_get_object (states_builder, "retry_button"));

  gtk_widget_set_hexpand (GTK_WIDGET (top), TRUE);

  /* Exactly one of these is shown at any moment: the list, the words for
     an empty answer, the error, or the spinner while the first page is
     on its way. A status page that stayed under the results was the bug
     this replaces. */
  self->results_stack = ADW_VIEW_STACK (adw_view_stack_new ());
  gtk_widget_set_vexpand (GTK_WIDGET (self->results_stack), TRUE);

  self->results_store = g_list_store_new (NUVASHALAUNCHER_TYPE_MODRINTH_ROW_ITEM);
  self->results_list_view = nuvashalauncher_modrinth_list_view_new (
    self->results_store, 0,
    on_modpack_row_toggled, on_modpack_row_versions, G_OBJECT (self));

  /* The list starts where the search row above it ends: its first row is
     not rounded at the top, so the two read as one piece. */

  NuvashaLauncherFilterEntry *search = NUVASHALAUNCHER_FILTER_ENTRY (
    gtk_builder_get_object (toolbar_builder, "search-entry"));
  self->search_entry = nuvashalauncher_filter_entry_get_entry (search);
  gtk_entry_set_placeholder_text (self->search_entry, _("Search modpacks"));
  g_signal_connect_object (self->search_entry, "changed",
                           G_CALLBACK (on_search_changed), self, 0);

  self->filter_versions = g_ptr_array_new_with_free_func (g_free);
  self->filter_loaders = g_ptr_array_new_with_free_func (g_free);
  self->filter_categories = g_ptr_array_new_with_free_func (g_free);
  self->sort = NULL;
  {
    GtkPopover *popover = GTK_POPOVER (gtk_popover_new ());
    GtkBox *filters = GTK_BOX (gtk_box_new (GTK_ORIENTATION_VERTICAL, 6));
    GtkStringList *version_model = gtk_string_list_new ((const char *[]) {
      _("All versions"), NULL });
    GtkDropDown *version_dropdown = GTK_DROP_DOWN (
      gtk_drop_down_new (G_LIST_MODEL (version_model), NULL));
    GtkStringList *sort_model = gtk_string_list_new ((const char *[]) {
      _("Downloads"), _("Relevance"), _("Newest"), _("Recently updated"),
      _("Followers"), NULL });
    GtkDropDown *sort = GTK_DROP_DOWN (gtk_drop_down_new (G_LIST_MODEL (sort_model), NULL));

    gtk_widget_set_hexpand (GTK_WIDGET (version_dropdown), TRUE);
    gtk_widget_set_hexpand (GTK_WIDGET (sort), TRUE);
    gtk_drop_down_set_enable_search (version_dropdown, TRUE);
    gtk_widget_set_margin_start (GTK_WIDGET (filters), 8);
    gtk_widget_set_margin_end (GTK_WIDGET (filters), 8);
    gtk_widget_set_margin_top (GTK_WIDGET (filters), 8);
    gtk_widget_set_margin_bottom (GTK_WIDGET (filters), 8);
    {
      self->use_curseforge = nuvashalauncher_settings_get_prefer_curseforge ();
      GtkStringList *provider_model = gtk_string_list_new ((const char *[]) {
        "Modrinth", "CurseForge", NULL });
      GtkDropDown *provider =
        GTK_DROP_DOWN (gtk_drop_down_new (G_LIST_MODEL (provider_model), NULL));
      gtk_drop_down_set_selected (provider, self->use_curseforge ? 1 : 0);
      gtk_widget_set_hexpand (GTK_WIDGET (provider), TRUE);
      g_signal_connect_object (provider, "notify::selected",
                               G_CALLBACK (on_modpack_provider_changed), self, 0);
      gtk_box_append (filters, GTK_WIDGET (provider));
    }
    gtk_box_append (filters, GTK_WIDGET (version_dropdown));
    gtk_box_append (filters, GTK_WIDGET (sort));
    {
      static const struct {
        const char *id;
        const char *label;
      } loaders[] = {
        { "fabric", "Fabric" },
        { "forge", "Forge" },
        { "neoforge", "NeoForge" },
        { "quilt", "Quilt" },
      };
      GtkLabel *heading = GTK_LABEL (gtk_label_new (_("Loader")));
      gtk_label_set_xalign (heading, 0.0);
      gtk_widget_add_css_class (GTK_WIDGET (heading), "caption");
      gtk_widget_add_css_class (GTK_WIDGET (heading), "dim-label");
      gtk_widget_set_margin_top (GTK_WIDGET (heading), 6);
      gtk_widget_set_margin_start (GTK_WIDGET (heading), 6);
      gtk_box_append (filters, GTK_WIDGET (heading));
      for (guint i = 0; i < G_N_ELEMENTS (loaders); i++)
        {
          GtkWidget *button = gtk_check_button_new_with_label (loaders[i].label);
          gtk_widget_add_css_class (button, "flat");
          gtk_widget_set_hexpand (button, TRUE);
          gtk_widget_set_halign (button, GTK_ALIGN_FILL);
          g_object_set_data (G_OBJECT (button), "nuvashalauncher-loader",
                             (gpointer) loaders[i].id);
          g_signal_connect_object (button, "toggled",
                                   G_CALLBACK (on_modpack_loader_toggled), self, 0);
          gtk_box_append (filters, button);
        }
    }
    {
      GtkBox *cat_box = GTK_BOX (gtk_box_new (GTK_ORIENTATION_VERTICAL, 2));
      gtk_box_append (filters, GTK_WIDGET (cat_box));
      self->filter_categories_box = cat_box;
    }
    {
      GtkScrolledWindow *scroll = GTK_SCROLLED_WINDOW (gtk_scrolled_window_new ());
      gtk_scrolled_window_set_policy (scroll, GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
      gtk_scrolled_window_set_max_content_height (scroll, 360);
      gtk_scrolled_window_set_propagate_natural_height (scroll, TRUE);
      gtk_scrolled_window_set_child (scroll, GTK_WIDGET (filters));
      nuvashalauncher_filter_entry_set_icon_name (search, "funnel-symbolic");
      nuvashalauncher_filter_entry_set_popover (
        search, popover, _("Filter modpacks"));
      gtk_popover_set_child (popover, GTK_WIDGET (scroll));
    }
    g_signal_connect_object (popover, "show",
                             G_CALLBACK (on_modpack_filter_popover_show), self, 0);
    g_signal_connect_object (sort, "notify::selected",
                             G_CALLBACK (on_modpack_sort_changed), self, 0);
    self->filter_popover = popover;
    self->filter_version_model = version_model;
    self->filter_version_dropdown = version_dropdown;
    g_signal_connect_object (version_dropdown, "notify::selected",
                             G_CALLBACK (on_modpack_version_changed), self, 0);

    self->version_catalog = nuvashalauncher_version_manifest_fetch_async (
      NUVASHALAUNCHER_VERSION_MANIFEST_URL, on_version_catalog_ready,
      version_catalog_ask_new (self));
  }

  gtk_box_append (GTK_BOX (root), GTK_WIDGET (top));

  /* The list. The bottom of it holds a spinner while the next page is on
     its way and a retry row when a page failed. */
  GtkBox *results_box = GTK_BOX (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  gtk_widget_set_vexpand (GTK_WIDGET (results_box), TRUE);

  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scroller),
                                  GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scroller),
                                 GTK_WIDGET (self->results_list_view));
  gtk_widget_set_vexpand (GTK_WIDGET (scroller), TRUE);
  gtk_box_append (results_box, GTK_WIDGET (scroller));

  gtk_widget_set_visible (GTK_WIDGET (loading_more), FALSE);
  gtk_box_append (results_box, GTK_WIDGET (loading_more));

  gtk_widget_add_css_class (GTK_WIDGET (retry_label), "dim-label");
  gtk_box_append (results_box, GTK_WIDGET (retry_row));

  self->loading_more = GTK_BOX (loading_more);
  self->retry_row = GTK_BOX (retry_row);
  self->retry_label = GTK_LABEL (retry_label);

  g_signal_connect_object (retry_button, "clicked",
                           G_CALLBACK (on_retry_page), self, G_CONNECT_SWAPPED);

  adw_view_stack_add_named (self->results_stack, GTK_WIDGET (results_box), "results");

  /* An empty answer. */
  self->results_status = ADW_STATUS_PAGE (g_object_ref (
    gtk_builder_get_object (states_builder, "empty")));
  gtk_widget_add_css_class (GTK_WIDGET (self->results_status), "nuvashalauncher-status-page");
  adw_view_stack_add_named (self->results_stack,
                       GTK_WIDGET (self->results_status), "empty");

  /* A search that could not be made. */
  self->error_status = ADW_STATUS_PAGE (g_object_ref (
    gtk_builder_get_object (states_builder, "error")));
  gtk_widget_add_css_class (GTK_WIDGET (self->error_status), "nuvashalauncher-status-page");
  adw_view_stack_add_named (self->results_stack,
                       GTK_WIDGET (self->error_status), "error");

  /* The first page is on its way. */
  adw_view_stack_add_named (self->results_stack, GTK_WIDGET (loading), "loading");

  adw_view_stack_set_visible_child_name (self->results_stack,
                                    "loading");
  gtk_box_append (box, GTK_WIDGET (self->results_stack));

  /* The list asks for the next page when it is scrolled to its end.
     GTK4 has no edge-reached signal, so the adjustment is watched. */
  {
    GtkAdjustment *adjustment =
      gtk_scrolled_window_get_vadjustment (GTK_SCROLLED_WINDOW (scroller));

    g_signal_connect_object (adjustment, "value-changed",
                             G_CALLBACK (on_scroll_changed), self, 0);
  }

  gtk_widget_set_vexpand (GTK_WIDGET (box), TRUE);
  gtk_box_append (root, GTK_WIDGET (box));

  {
    GtkActionBar *selection_bar = GTK_ACTION_BAR (gtk_action_bar_new ());
    GtkLabel *selection_label = GTK_LABEL (gtk_label_new (NULL));
    GtkButton *selection_button = GTK_BUTTON (gtk_button_new_with_label (_("Install")));

    gtk_widget_set_halign (GTK_WIDGET (selection_label), GTK_ALIGN_START);
    gtk_label_set_wrap (selection_label, TRUE);
    gtk_widget_set_margin_start (GTK_WIDGET (selection_label), 6);

    gtk_widget_add_css_class (GTK_WIDGET (selection_button), "suggested-action");
    gtk_widget_set_margin_end (GTK_WIDGET (selection_button), 6);

    gtk_action_bar_pack_start (selection_bar, GTK_WIDGET (selection_label));
    gtk_action_bar_pack_end (selection_bar, GTK_WIDGET (selection_button));
    gtk_action_bar_set_revealed (selection_bar, FALSE);
    gtk_widget_set_sensitive (GTK_WIDGET (selection_bar), FALSE);

    self->selection_bar = selection_bar;
    self->selection_label = selection_label;
    self->selection_button = selection_button;

    g_signal_connect_object (selection_button, "clicked",
                             G_CALLBACK (on_modpack_batch_install_clicked),
                             self, 0);

    gtk_box_append (root, GTK_WIDGET (selection_bar));
  }

  page = GTK_WIDGET (adw_navigation_page_new (GTK_WIDGET (root), _("Browse modpacks")));
  adw_navigation_page_set_tag (ADW_NAVIGATION_PAGE (page), "browse");

  adw_navigation_view_add (ADW_NAVIGATION_VIEW (self->nav),
                           ADW_NAVIGATION_PAGE (page));

  /* The page lands on the popular packs rather than on nothing. Local
   * imports keep the shared navigation structure but do not request an
   * unrelated list of popular packs. */
  if (start_search)
    {
      gtk_widget_set_focusable (GTK_WIDGET (self->results_stack), TRUE);
      adw_dialog_set_focus (ADW_DIALOG (self), GTK_WIDGET (self->results_stack));
      run_search (self, FALSE);
    }
}
