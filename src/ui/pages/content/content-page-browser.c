/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "content-page-private.h"
#include "app/errors.h"
#include "curseforge/curseforge.h"
#include "util/settings.h"
#include "content/content-index.h"
#include "widgets/icons.h"
#include "widgets/modrinth-browser-ui.h"
#include "util/i18n.h"
#include "modrinth/modrinth.h"
#include "util/task.h"

#define RESULTS_PER_PAGE 20
#define SEARCH_DELAY_MS 300

/* Internal Browse/search workflow for NuvashaLauncherContentPage. */

/* ---------------------------------------------------------- *
 * Browse
 * ---------------------------------------------------------- */

static void on_category_toggled (GtkCheckButton *button, gpointer user_data);

/* The list is scrolled to its end: ask for the next page. Only one page
 * is ever on its way, and there is nothing to ask for once the total is
 * reached, so the signal is answered with a flag rather than by
 * counting.
 *
 * GTK4 has no edge-reached signal on GtkScrolledWindow, so the adjustment
 * is watched instead: a scroll to the bottom puts the value at the upper
 * bound. */
void
nuvashalauncher_content_page_on_scroll_changed (GtkAdjustment *adjustment, gpointer user_data)
{
  NuvashaLauncherContentPage *self = NUVASHALAUNCHER_CONTENT_PAGE (user_data);
  gdouble at_end;

  if (self->browse.model->loading_page)
    return;

  if (!nuvashalauncher_content_browser_model_has_more (self->browse.model))
    return;

  at_end = gtk_adjustment_get_upper (adjustment) -
           gtk_adjustment_get_page_size (adjustment) -
           gtk_adjustment_get_step_increment (adjustment);

  if (gtk_adjustment_get_value (adjustment) < at_end)
    return;

  nuvashalauncher_content_page_run_search (self, TRUE);
}

/* Retry the failed page using the existing pagination offset. */
void
nuvashalauncher_content_page_on_retry_page_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherContentPage *self = NUVASHALAUNCHER_CONTENT_PAGE (user_data);

  if (self->browse.model->loading_page)
    return;

  gtk_widget_set_visible (GTK_WIDGET (self->browse.retry_row), FALSE);
  nuvashalauncher_content_page_run_search (self, TRUE);
}

/* The rows of a page of results. @append is FALSE for a new search or a
 * new filter, which starts the list over, and TRUE for the next page,
 * which is added to what is already there. */
static void
update_selection_ui (NuvashaLauncherContentPage *self)
{
  if (self->browse.selection_bar == NULL)
    return;

  guint count = self->browse.selected_projects != NULL
                  ? g_hash_table_size (self->browse.selected_projects)
                  : 0;

  if (count == 0)
    {
      gtk_action_bar_set_revealed (self->browse.selection_bar, FALSE);
      gtk_widget_set_sensitive (GTK_WIDGET (self->browse.selection_bar), FALSE);
      return;
    }

  g_autofree char *text = NULL;
  switch (self->type)
    {
    case NUVASHALAUNCHER_CONTENT_MOD:
      text = g_strdup_printf (ngettext ("%u mod selected", "%u mods selected", count), count);
      break;
    case NUVASHALAUNCHER_CONTENT_RESOURCE_PACK:
      text = g_strdup_printf (ngettext ("%u resource pack selected", "%u resource packs selected", count), count);
      break;
    case NUVASHALAUNCHER_CONTENT_SHADER_PACK:
      text = g_strdup_printf (ngettext ("%u shader selected", "%u shaders selected", count), count);
      break;
    case NUVASHALAUNCHER_CONTENT_DATAPACK:
      text = g_strdup_printf (ngettext ("%u datapack selected", "%u datapacks selected", count), count);
      break;
    default:
      text = g_strdup_printf (ngettext ("%u item selected", "%u items selected", count), count);
      break;
    }

  gtk_label_set_text (self->browse.selection_label, text);
  gtk_action_bar_set_revealed (self->browse.selection_bar, TRUE);
  gtk_widget_set_sensitive (GTK_WIDGET (self->browse.selection_bar), TRUE);
}

/* ---------------------------------------------------------- *
 * Browse Selection & Virtualized List View
 * ---------------------------------------------------------- */

static void
on_browse_row_toggled (NuvashaLauncherCatalogProject *project,
                       gboolean                        selected,
                       gpointer                        user_data)
{
  NuvashaLauncherContentPage *self = NUVASHALAUNCHER_CONTENT_PAGE (user_data);

  nuvashalauncher_modrinth_selection_set (&self->browse.selected_projects, project, selected);
  update_selection_ui (self);
}

static void
on_browse_row_versions (NuvashaLauncherCatalogProject *project,
                        gpointer                        user_data)
{
  nuvashalauncher_content_page_choose_version (
    NUVASHALAUNCHER_CONTENT_PAGE (user_data), project);
}

void
nuvashalauncher_content_page_clear_selection (NuvashaLauncherContentPage *self)
{
  if (self == NULL)
    return;

  nuvashalauncher_modrinth_selection_clear (self->browse.selected_projects, self->browse.store);
  update_selection_ui (self);
}

void
nuvashalauncher_content_page_on_batch_install_clicked (GtkButton *button G_GNUC_UNUSED,
                                                      gpointer user_data)
{
  NuvashaLauncherContentPage *self = NUVASHALAUNCHER_CONTENT_PAGE (user_data);
  GPtrArray *projects = nuvashalauncher_modrinth_selection_collect (
    self->browse.selected_projects);

  if (projects != NULL)
    nuvashalauncher_content_page_start_batch_plan (self, projects);
}

GtkListView *
nuvashalauncher_content_page_create_browse_list_view (NuvashaLauncherContentPage *self)
{
  self->browse.store = g_list_store_new (NUVASHALAUNCHER_TYPE_MODRINTH_ROW_ITEM);
  return nuvashalauncher_modrinth_list_view_new (
    self->browse.store, 800,
    on_browse_row_toggled, on_browse_row_versions, G_OBJECT (self));
}

static void
results_arrived (NuvashaLauncherContentPage *self, NuvashaLauncherModrinthResults *results,
                 gboolean append)
{
  if (!append)
    {
      g_list_store_remove_all (self->browse.store);

      /* A new search starts at the top of the list. */
      {
        GtkAdjustment *adjustment =
          gtk_scrolled_window_get_vadjustment (GTK_SCROLLED_WINDOW (
            self->browse.results_scroller));

        gtk_adjustment_set_value (adjustment, gtk_adjustment_get_lower (adjustment));
      }
    }

  g_autoptr (GPtrArray) batch = g_ptr_array_new_with_free_func (g_object_unref);

  for (guint i = 0; i < results->projects->len; i++)
    {
      NuvashaLauncherCatalogProject *project = g_ptr_array_index (results->projects, i);
      NuvashaLauncherCatalogProject *stored =
        (NuvashaLauncherCatalogProject *)
        nuvashalauncher_content_browser_model_accept_project (self->browse.model, project);

      if (stored == NULL)
        continue;

      gboolean selected = self->browse.selected_projects != NULL &&
                          g_hash_table_contains (self->browse.selected_projects,
                                                 stored->project_id);
      g_ptr_array_add (batch, nuvashalauncher_modrinth_row_item_new (stored, selected));
    }

  if (batch->len > 0)
    g_list_store_splice (self->browse.store,
                         g_list_model_get_n_items (G_LIST_MODEL (self->browse.store)),
                         0, batch->pdata, batch->len);

  nuvashalauncher_content_browser_model_advance_offset (self->browse.model,
                                                      results->projects->len);

  {
    gboolean empty = self->browse.model->results->len == 0;

    if (self->browse.results_loading != NULL)
      gtk_widget_set_visible (GTK_WIDGET (self->browse.results_loading), FALSE);
    adw_status_page_set_description (ADW_STATUS_PAGE (self->browse.results_status), NULL);
    gtk_widget_set_visible (GTK_WIDGET (self->browse.results_status), empty);
    gtk_widget_set_visible (GTK_WIDGET (self->browse.results_scroller), !empty);
    gtk_widget_set_visible (GTK_WIDGET (self->browse.retry_row), FALSE);
  }
}

static void
search_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
              gpointer user_data)
{
  PageWatch *watch = user_data;
  NuvashaLauncherContentPage *self = watch->page;
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherModrinthResults) results = NULL;
  gboolean append = FALSE;

  if (self == NULL)
    {
      page_watch_free (watch);
      return;
    }

  results = nuvashalauncher_modrinth_search_finish (result, &error);

  if (watch->generation != self->browse.search_generation)
    {
      page_watch_free (watch);
      return;
    }

  if (results == NULL)
    {
      if (nuvashalauncher_error_is_cancelled (error))
        {
          page_watch_free (watch);
          return;
        }

      append = nuvashalauncher_content_browser_model_fail_page (self->browse.model);

      /* A page that failed is offered again from the list itself. */
      if (append)
        {
          g_autofree char *message =
            error != NULL ? g_strdup (nuvashalauncher_error_message (error))
                   : g_strdup (_("the next page could not be loaded"));

          gtk_label_set_text (GTK_LABEL (self->browse.retry_label), message);
          gtk_widget_set_tooltip_text (GTK_WIDGET (self->browse.retry_label),
                                       error != NULL ? nuvashalauncher_error_message (error) : NULL);
          gtk_widget_set_visible (GTK_WIDGET (self->browse.retry_row), TRUE);
        }
      else
        {
          g_list_store_remove_all (self->browse.store);
          if (self->browse.results_loading != NULL)
            gtk_widget_set_visible (GTK_WIDGET (self->browse.results_loading), FALSE);
          gtk_widget_set_visible (GTK_WIDGET (self->browse.results_status), TRUE);
          gtk_widget_set_visible (GTK_WIDGET (self->browse.results_scroller), FALSE);

          if (error != NULL &&
              !nuvashalauncher_error_is_cancelled (error))
            {
              g_autofree char *escaped = g_markup_escape_text (nuvashalauncher_error_message (error), -1);
              adw_status_page_set_title (ADW_STATUS_PAGE (self->browse.results_status),
                                         _("Could not search Modrinth"));
              show_error (self, _("Could not search Modrinth"), error);

              adw_status_page_set_description (ADW_STATUS_PAGE (self->browse.results_status),
                                               escaped);
            }
        }

      page_watch_free (watch);
      return;
    }

  append = nuvashalauncher_content_browser_model_finish_page (self->browse.model,
                                                              results->total_hits);
  results_arrived (self, results, append);
  page_watch_free (watch);
}

static void
cf_search_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                 gpointer user_data)
{
  PageWatch *watch = user_data;
  NuvashaLauncherContentPage *self = watch->page;
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherCurseforgeSearchResult) cf_res = NULL;
  gboolean append;

  if (self == NULL || watch->generation != self->browse.search_generation)
    {
      page_watch_free (watch);
      return;
    }

  cf_res = nuvashalauncher_curseforge_search_finish (result, &error);
  if (cf_res == NULL)
    {
      if (nuvashalauncher_error_is_cancelled (error))
        {
          page_watch_free (watch);
          return;
        }
      append = nuvashalauncher_content_browser_model_fail_page (self->browse.model);
      if (append)
        {
          const char *msg = nuvashalauncher_error_message (error);
          gtk_label_set_text (self->browse.retry_label, msg);
          gtk_widget_set_tooltip_text (GTK_WIDGET (self->browse.retry_label), msg);
          gtk_widget_set_visible (GTK_WIDGET (self->browse.retry_row), TRUE);
        }
      else
        {
          g_list_store_remove_all (self->browse.store);
          if (self->browse.results_loading != NULL)
            gtk_widget_set_visible (GTK_WIDGET (self->browse.results_loading), FALSE);
          gtk_widget_set_visible (GTK_WIDGET (self->browse.results_scroller), FALSE);
          gtk_widget_set_visible (GTK_WIDGET (self->browse.results_status), TRUE);
          adw_status_page_set_title (ADW_STATUS_PAGE (self->browse.results_status),
                                     _("Could not search CurseForge"));
          g_autofree char *escaped =
            g_markup_escape_text (nuvashalauncher_error_message (error), -1);
          show_error (self, _("Could not search CurseForge"), error);
          adw_status_page_set_description (ADW_STATUS_PAGE (self->browse.results_status),
                                           escaped);
        }
      page_watch_free (watch);
      return;
    }

  g_autoptr (NuvashaLauncherModrinthResults) wrapped =
    g_new0 (NuvashaLauncherModrinthResults, 1);
  wrapped->total_hits = cf_res->total_count;
  wrapped->projects = g_ptr_array_new_with_free_func (
    (GDestroyNotify) nuvashalauncher_catalog_project_free);
  for (guint i = 0; i < cf_res->projects->len; i++)
    {
      NuvashaLauncherCurseforgeProject *p = g_ptr_array_index (cf_res->projects, i);
      g_ptr_array_add (wrapped->projects,
                       nuvashalauncher_curseforge_project_to_modrinth (p));
    }

  append = nuvashalauncher_content_browser_model_finish_page (self->browse.model,
                                                              wrapped->total_hits);
  results_arrived (self, wrapped, append);
  page_watch_free (watch);
}

static guint
cf_sort_field_from_string (const char *sort)
{
  if (sort == NULL || g_strcmp0 (sort, "downloads") == 0)
    return 6; /* TotalDownloads (matches dropdown index 0) */
  if (g_strcmp0 (sort, "updated") == 0)
    return 3; /* LastUpdated */
  if (g_strcmp0 (sort, "newest") == 0)
    return 11; /* ReleasedDate */
  if (g_strcmp0 (sort, "follows") == 0)
    return 2; /* Popularity */
  return 1; /* Featured / Relevance */
}

void
nuvashalauncher_content_page_run_search (NuvashaLauncherContentPage *self, gboolean append)
{
  g_autoptr (NuvashaLauncherModrinthSearch) search = g_new0 (NuvashaLauncherModrinthSearch, 1);

  search->type = self->type;
  search->query = g_strdup (self->browse.model->query != NULL ? self->browse.model->query : "");
  search->minecraft_version = g_strdup (self->minecraft_version);
  if (self->type == NUVASHALAUNCHER_CONTENT_MOD &&
      self->browse.loaders != NULL && self->browse.loaders->len > 0)
    search->loaders = g_ptr_array_ref (self->browse.loaders);
  else
    search->loader = self->loader != NULL ? g_strdup (self->loader) : NULL;
  search->categories = self->browse.model->categories != NULL
                           ? g_ptr_array_ref (self->browse.model->categories)
                           : NULL;
  search->sort = self->browse.sort != NULL ? g_strdup (self->browse.sort) : NULL;
  search->offset = self->browse.model->offset;
  search->limit = RESULTS_PER_PAGE;

  /* A new search or a new filter cancels the page that was on its way
   * and starts the list over. */
  GCancellable *cancellable =
    nuvashalauncher_content_browser_model_begin_search (self->browse.model, append);
  search->offset = self->browse.model->offset;

  if (!append)
    {
      if (self->browse.results_loading != NULL)
        gtk_widget_set_visible (GTK_WIDGET (self->browse.results_loading), TRUE);
      if (self->browse.results_status != NULL)
        gtk_widget_set_visible (GTK_WIDGET (self->browse.results_status), FALSE);
      if (self->browse.results_scroller != NULL)
        gtk_widget_set_visible (GTK_WIDGET (self->browse.results_scroller), FALSE);
    }

  gtk_widget_set_visible (GTK_WIDGET (self->browse.retry_row), FALSE);

  {
    PageWatch *watch = page_watch_new (self);

    watch->generation = ++self->browse.search_generation;
    if (self->browse.use_curseforge)
      {
        NuvashaLauncherCurseforgeSearchQuery cf_query = {
          .type = self->type,
          .query = search->query,
          .minecraft_version = self->minecraft_version,
          .loader = (self->type == NUVASHALAUNCHER_CONTENT_MOD) ? self->loader : NULL,
          .loaders = (self->type == NUVASHALAUNCHER_CONTENT_MOD &&
                      self->browse.loaders != NULL && self->browse.loaders->len > 0)
                       ? self->browse.loaders
                       : NULL,
          .category_ids = self->browse.model->categories,
          .sort_field = cf_sort_field_from_string (self->browse.sort),
          .index = search->offset,
          .page_size = RESULTS_PER_PAGE,
        };
        watch->operation =
          nuvashalauncher_curseforge_search_async (&cf_query, cf_search_ready, watch);
      }
    else
      {
        watch->operation = nuvashalauncher_modrinth_search_async (search, search_ready, watch);
      }
    nuvashalauncher_task_scope_follow_cancellable (watch->operation, cancellable);
  }
}

static gboolean
on_search_timeout (gpointer user_data)
{
  NuvashaLauncherContentPage *self = NUVASHALAUNCHER_CONTENT_PAGE (user_data);
  const char *text = gtk_editable_get_text (GTK_EDITABLE (self->browse.search_entry));
  gboolean filter_dirty = self->browse.filter_dirty;

  nuvashalauncher_task_scope_forget_source (self->browse.model->scope,
                                self->browse.model->debounce_source);
  self->browse.model->debounce_source = 0;
  self->browse.filter_dirty = FALSE;

  if (!filter_dirty && g_strcmp0 (text, self->browse.model->query) == 0)
    return G_SOURCE_REMOVE;

  nuvashalauncher_content_browser_model_set_query (self->browse.model, text);
  nuvashalauncher_content_page_run_search (self, FALSE);

  return G_SOURCE_REMOVE;
}

void
nuvashalauncher_content_page_on_search_changed (GtkEditable *editable G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherContentPage *self = NUVASHALAUNCHER_CONTENT_PAGE (user_data);

  if (self->browse.model->debounce_source != 0)
    nuvashalauncher_task_scope_remove_source (self->browse.model->scope,
                                  self->browse.model->debounce_source);

  self->browse.model->debounce_source =
    g_timeout_add (SEARCH_DELAY_MS, on_search_timeout, self);
  g_source_set_name_by_id (self->browse.model->debounce_source,
                           "nuvashalauncher-content-search-debounce");
  nuvashalauncher_task_scope_track_source (self->browse.model->scope,
                               self->browse.model->debounce_source);
}

/* Escape clears the search field. The search bar is always visible, so
 * Escape is not used to close it.
 *
 * The key is handled by a controller on the entry.
 *
 * Clearing the text emits "changed" and reloads the unfiltered results. */
gboolean
nuvashalauncher_content_page_on_search_key (GtkEventControllerKey *controller G_GNUC_UNUSED,
               guint keyval, guint keycode G_GNUC_UNUSED,
               GdkModifierType state G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherContentPage *self = NUVASHALAUNCHER_CONTENT_PAGE (user_data);

  if (keyval != GDK_KEY_Escape)
    return GDK_EVENT_PROPAGATE;

  if (*gtk_editable_get_text (
        GTK_EDITABLE (self->browse.search_entry)) != '\0')
    gtk_editable_set_text (GTK_EDITABLE (self->browse.search_entry), "");

  return GDK_EVENT_STOP;
}

static GtkWidget *
active_search_entry (NuvashaLauncherContentPage *self)
{
  const char *visible = self->stack != NULL
    ? adw_view_stack_get_visible_child_name (ADW_VIEW_STACK (self->stack))
    : NULL;

  return g_strcmp0 (visible, "browse") == 0
           ? GTK_WIDGET (self->browse.search_entry)
           : GTK_WIDGET (self->installed.search_entry);
}

static void
close_installed_search (NuvashaLauncherContentPage *self)
{
  if (self->installed.search_entry == NULL ||
      !gtk_widget_get_visible (self->installed.search_bar))
    return;

  nuvashalauncher_content_page_set_installed_search_visible (self, FALSE);
}

gboolean
nuvashalauncher_content_page_on_content_search_key (GtkEventControllerKey *controller G_GNUC_UNUSED,
                       guint keyval, guint keycode G_GNUC_UNUSED,
                       GdkModifierType state, gpointer user_data)
{
  NuvashaLauncherContentPage *self = NUVASHALAUNCHER_CONTENT_PAGE (user_data);
  GtkWidget *entry;

  if (keyval == GDK_KEY_Escape &&
      nuvashalauncher_content_page_is_browsing (self) &&
      self->browse.search_bar != NULL &&
      gtk_widget_get_visible (GTK_WIDGET (self->browse.search_bar)))
    {
      nuvashalauncher_content_page_set_installed_search_visible (self, FALSE);
      return GDK_EVENT_STOP;
    }

  if (keyval == GDK_KEY_Escape &&
      g_strcmp0 (adw_view_stack_get_visible_child_name (self->stack), "installed") == 0)
    {
      close_installed_search (self);
      return GDK_EVENT_STOP;
    }

  if (keyval != GDK_KEY_f || !(state & GDK_CONTROL_MASK))
    return GDK_EVENT_PROPAGATE;

  entry = active_search_entry (self);
  if (entry != NULL)
    nuvashalauncher_content_page_set_installed_search_visible (self, TRUE);

  return GDK_EVENT_STOP;
}

static void categories_ready (GObject *source, GAsyncResult *result,
                              gpointer user_data);
static void fill_categories (NuvashaLauncherContentPage *self, GPtrArray *categories);

static void cf_categories_ready (GObject *source, GAsyncResult *result,
                                 gpointer user_data);

static void
load_categories (NuvashaLauncherContentPage *self)
{
  self->browse.model->categories_loaded = TRUE;
  {
    PageWatch *watch = page_watch_new (self);

    if (self->browse.use_curseforge)
      {
        watch->operation = nuvashalauncher_curseforge_categories_async (
          self->type, cf_categories_ready, watch);
      }
    else
      {
        g_autofree char *project_type =
          nuvashalauncher_modrinth_project_type_for_content (self->type);
        watch->operation = nuvashalauncher_modrinth_categories_async (
          project_type, categories_ready, watch);
      }
    nuvashalauncher_task_scope_follow_cancellable (watch->operation,
                                       self->browse.model->cancellable);
  }
}

static void
load_categories_again (GtkWidget *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherContentPage *self = NUVASHALAUNCHER_CONTENT_PAGE (user_data);

  self->browse.model->categories_loaded = FALSE;
  load_categories (self);
}

/* Fills the popover with the categories, grouped under the heading
 * Modrinth puts them under, with readable labels. */
static void on_loader_toggled (GtkCheckButton *button, gpointer user_data);

static void
on_content_provider_changed (GObject *object, GParamSpec *pspec G_GNUC_UNUSED,
                             gpointer user_data)
{
  NuvashaLauncherContentPage *self = NUVASHALAUNCHER_CONTENT_PAGE (user_data);
  GtkDropDown *drop = GTK_DROP_DOWN (object);
  gboolean want_cf = (gtk_drop_down_get_selected (drop) == 1);

  if (want_cf == self->browse.use_curseforge)
    return;

  if (self->browse.model->debounce_source != 0)
    {
      nuvashalauncher_task_scope_remove_source (self->browse.model->scope,
                                                self->browse.model->debounce_source);
      self->browse.model->debounce_source = 0;
    }

  self->browse.use_curseforge = want_cf;
  nuvashalauncher_settings_set_prefer_curseforge (want_cf);
  nuvashalauncher_content_page_clear_selection (self);
  g_ptr_array_set_size (self->browse.model->categories, 0);
  self->browse.model->categories_loaded = FALSE;
  self->browse.model->offset = 0;
  self->browse.filter_dirty = FALSE;

  /* Reload categories for the newly selected provider and re-run search. */
  load_categories (self);
  nuvashalauncher_content_page_run_search (self, FALSE);
}

static void
on_content_sort_changed (GObject *object, GParamSpec *pspec G_GNUC_UNUSED,
                         gpointer user_data)
{
  NuvashaLauncherContentPage *self = NUVASHALAUNCHER_CONTENT_PAGE (user_data);
  GtkDropDown *drop = GTK_DROP_DOWN (object);
  static const char *const sort_values[] = {
    "downloads", "relevance", "newest", "updated", "follows"
  };
  guint selected = gtk_drop_down_get_selected (drop);

  if (selected >= G_N_ELEMENTS (sort_values))
    return;
  g_free (self->browse.sort);
  self->browse.sort = g_strdup (sort_values[selected]);
  self->browse.model->offset = 0;
  self->browse.filter_dirty = TRUE;
  nuvashalauncher_content_page_on_search_changed (NULL, self);
}

static void
fill_categories (NuvashaLauncherContentPage *self, GPtrArray *categories)
{
  GtkWidget *child = gtk_widget_get_first_child (GTK_WIDGET (self->browse.filter_box));

  while (child != NULL)
    {
      GtkWidget *next = gtk_widget_get_next_sibling (child);

      gtk_box_remove (GTK_BOX (self->browse.filter_box), child);
      child = next;
    }

  /* Provider selector at the top of the filter popover. */
  {
    GtkStringList *provider_model = gtk_string_list_new ((const char *[]) {
      "Modrinth", "CurseForge", NULL });
    GtkDropDown *provider =
      GTK_DROP_DOWN (gtk_drop_down_new (G_LIST_MODEL (provider_model), NULL));
    gtk_drop_down_set_selected (provider, self->browse.use_curseforge ? 1 : 0);
    gtk_widget_set_hexpand (GTK_WIDGET (provider), TRUE);
    gtk_widget_set_margin_bottom (GTK_WIDGET (provider), 4);
    g_signal_connect_object (provider, "notify::selected",
                             G_CALLBACK (on_content_provider_changed), self, 0);
    gtk_box_append (GTK_BOX (self->browse.filter_box), GTK_WIDGET (provider));
  }

  {
    static const char *const sort_values[] = {
      "downloads", "relevance", "newest", "updated", "follows"
    };
    GtkStringList *sort_model = gtk_string_list_new ((const char *[]) {
      _("Downloads"), _("Relevance"), _("Newest"), _("Recently updated"),
      _("Followers"), NULL });
    GtkDropDown *sort = GTK_DROP_DOWN (gtk_drop_down_new (G_LIST_MODEL (sort_model), NULL));
    guint active = 0;
    if (self->browse.sort != NULL)
      for (guint i = 0; i < G_N_ELEMENTS (sort_values); i++)
        if (g_strcmp0 (self->browse.sort, sort_values[i]) == 0)
          {
            active = i;
            break;
          }
    gtk_drop_down_set_selected (sort, active);
    gtk_widget_set_hexpand (GTK_WIDGET (sort), TRUE);
    gtk_widget_set_margin_bottom (GTK_WIDGET (sort), 4);
    g_signal_connect_object (sort, "notify::selected",
                             G_CALLBACK (on_content_sort_changed), self, 0);
    gtk_box_append (GTK_BOX (self->browse.filter_box), GTK_WIDGET (sort));
  }

  if (self->type == NUVASHALAUNCHER_CONTENT_MOD)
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

      if (self->browse.loaders == NULL)
        {
          self->browse.loaders = g_ptr_array_new_with_free_func (g_free);
          if (self->loader != NULL && *self->loader != '\0')
            g_ptr_array_add (self->browse.loaders, g_strdup (self->loader));
        }

      GtkLabel *heading = GTK_LABEL (gtk_label_new (_("Loader")));
      gtk_label_set_xalign (heading, 0.0);
      gtk_widget_add_css_class (GTK_WIDGET (heading), "caption");
      gtk_widget_add_css_class (GTK_WIDGET (heading), "dim-label");
      gtk_widget_set_margin_top (GTK_WIDGET (heading), 6);
      gtk_widget_set_margin_start (GTK_WIDGET (heading), 6);
      gtk_box_append (GTK_BOX (self->browse.filter_box), GTK_WIDGET (heading));

      for (guint i = 0; i < G_N_ELEMENTS (loaders); i++)
        {
          GtkWidget *button = gtk_check_button_new_with_label (loaders[i].label);
          gboolean active = FALSE;
          for (guint j = 0; j < self->browse.loaders->len; j++)
            if (g_strcmp0 (g_ptr_array_index (self->browse.loaders, j), loaders[i].id) == 0)
              {
                active = TRUE;
                break;
              }
          gtk_check_button_set_active (GTK_CHECK_BUTTON (button), active);
          gtk_widget_add_css_class (button, "flat");
          gtk_widget_set_hexpand (button, TRUE);
          gtk_widget_set_halign (button, GTK_ALIGN_FILL);
          g_object_set_data (G_OBJECT (button), "nuvashalauncher-loader",
                             (gpointer) loaders[i].id);
          g_signal_connect_object (button, "toggled", G_CALLBACK (on_loader_toggled),
                                   self, 0);
          gtk_box_append (GTK_BOX (self->browse.filter_box), button);
        }
    }

  {
    g_autofree char *current = NULL;

    for (guint i = 0; i < categories->len; i++)
      {
        NuvashaLauncherModrinthCategory *category = g_ptr_array_index (categories, i);
        GtkWidget *button = NULL;

        if (g_strcmp0 (current, category->header) != 0)
          {
            g_autofree char *heading_label =
              category->header != NULL
                  ? nuvashalauncher_modrinth_category_label (category->header)
                   : g_strdup (_("Other"));
            GtkLabel *heading = GTK_LABEL (gtk_label_new (heading_label));

            g_free (current);
            current = g_strdup (category->header != NULL ? category->header
                                                        : "other");

            gtk_label_set_xalign (GTK_LABEL (heading), 0.0);
            gtk_widget_add_css_class (GTK_WIDGET (heading), "caption");
            gtk_widget_add_css_class (GTK_WIDGET (heading), "dim-label");
            gtk_widget_set_margin_top (GTK_WIDGET (heading), 6);
            gtk_widget_set_margin_start (GTK_WIDGET (heading), 6);
            gtk_box_append (GTK_BOX (self->browse.filter_box), GTK_WIDGET (heading));
          }

        {
          g_autofree char *label_text =
            nuvashalauncher_modrinth_category_label (category->name);

          button = gtk_check_button_new_with_label (label_text);
        }

        gtk_widget_add_css_class (GTK_WIDGET (button), "flat");

        gtk_widget_set_hexpand (GTK_WIDGET (button), TRUE);
        gtk_widget_set_halign (GTK_WIDGET (button), GTK_ALIGN_FILL);
        g_object_set_data_full (G_OBJECT (button), "nuvashalauncher-category",
                                g_strdup (category->name), g_free);
        g_signal_connect_object (button, "toggled", G_CALLBACK (on_category_toggled),
                                 self, 0);
        gtk_box_append (GTK_BOX (self->browse.filter_box), GTK_WIDGET (button));
      }
  }
}

static void
cf_categories_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                     gpointer user_data)
{
  PageWatch *watch = user_data;
  NuvashaLauncherContentPage *self = watch->page;
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) cf_cats = NULL;

  if (self == NULL)
    {
      page_watch_free (watch);
      return;
    }

  cf_cats = nuvashalauncher_curseforge_categories_finish (result, &error);
  if (!self->browse.use_curseforge || self->browse.filter_box == NULL)
    {
      page_watch_free (watch);
      return;
    }

  if (cf_cats == NULL)
    {
      self->browse.model->categories_loaded = FALSE;
      /* Still render the provider + sort dropdowns so the user can switch back. */
      g_autoptr (GPtrArray) empty = g_ptr_array_new ();
      fill_categories (self, empty);

      GtkBox *box = GTK_BOX (gtk_box_new (GTK_ORIENTATION_VERTICAL, 6));
      GtkLabel *label = GTK_LABEL (gtk_label_new (
        error != NULL ? nuvashalauncher_error_message (error) : _("Could not load categories")));
      gtk_widget_set_tooltip_text (GTK_WIDGET (label),
                                   error != NULL ? nuvashalauncher_error_message (error) : NULL);
      GtkButton *retry = GTK_BUTTON (gtk_button_new_with_label (_("Retry")));

      gtk_label_set_wrap (label, TRUE);
      gtk_widget_set_size_request (GTK_WIDGET (box), 220, -1);
      gtk_widget_set_margin_top (GTK_WIDGET (box), 6);
      gtk_box_append (box, GTK_WIDGET (label));
      gtk_box_append (box, GTK_WIDGET (retry));
      gtk_box_append (GTK_BOX (self->browse.filter_box), GTK_WIDGET (box));
      g_signal_connect_object (retry, "clicked",
                               G_CALLBACK (load_categories_again), self, 0);
      page_watch_free (watch);
      return;
    }

  /* Render provider + sort + loader controls, then append CurseForge categories. */
  g_autoptr (GPtrArray) empty = g_ptr_array_new ();
  fill_categories (self, empty);

  if (cf_cats->len > 0)
    {
      GtkLabel *heading = GTK_LABEL (gtk_label_new (_("Categories")));
      gtk_label_set_xalign (heading, 0.0);
      gtk_widget_add_css_class (GTK_WIDGET (heading), "caption");
      gtk_widget_add_css_class (GTK_WIDGET (heading), "dim-label");
      gtk_widget_set_margin_top (GTK_WIDGET (heading), 6);
      gtk_widget_set_margin_start (GTK_WIDGET (heading), 6);
      gtk_box_append (GTK_BOX (self->browse.filter_box), GTK_WIDGET (heading));

      for (guint i = 0; i < cf_cats->len; i++)
        {
          NuvashaLauncherCurseforgeCategory *cat = g_ptr_array_index (cf_cats, i);
          GtkWidget *button = gtk_check_button_new_with_label (cat->name);
          gtk_widget_add_css_class (button, "flat");
          gtk_widget_set_hexpand (button, TRUE);
          gtk_widget_set_halign (button, GTK_ALIGN_FILL);
          g_object_set_data_full (G_OBJECT (button), "nuvashalauncher-category",
                                  g_strdup_printf ("%u", cat->id), g_free);
          g_signal_connect_object (button, "toggled", G_CALLBACK (on_category_toggled),
                                   self, 0);
          gtk_box_append (GTK_BOX (self->browse.filter_box), button);
        }
    }

  page_watch_free (watch);
}

static void
categories_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                  gpointer user_data)
{
  PageWatch *watch = user_data;
  NuvashaLauncherContentPage *self = watch->page;
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) categories = NULL;

  if (self == NULL)
    {
      page_watch_free (watch);
      return;
    }

  categories = nuvashalauncher_modrinth_categories_finish (result, &error);

  if (self->browse.use_curseforge || self->browse.filter_box == NULL)
    {
      page_watch_free (watch);
      return;
    }

  /* A failed request is said so, with a way to try again: an empty list
   * of check buttons reads as "no categories", not as a failure. */
  if (categories == NULL)
    {
      self->browse.model->categories_loaded = FALSE;
      /* Still render the provider + sort dropdowns so the user can switch providers. */
      g_autoptr (GPtrArray) empty = g_ptr_array_new ();
      fill_categories (self, empty);

      {
        GtkBox *box = GTK_BOX (gtk_box_new (GTK_ORIENTATION_VERTICAL, 6));
        GtkLabel *label = GTK_LABEL (gtk_label_new (
            error != NULL ? nuvashalauncher_error_message (error) : _("Could not load categories")));
          gtk_widget_set_tooltip_text (GTK_WIDGET (label),
                                       error != NULL ? nuvashalauncher_error_message (error) : NULL);
        GtkButton *retry = GTK_BUTTON (gtk_button_new_with_label (_("Retry")));

        gtk_label_set_wrap (GTK_LABEL (label), TRUE);
        gtk_widget_set_size_request (GTK_WIDGET (box), 220, -1);
        gtk_box_append (GTK_BOX (box), GTK_WIDGET (label));
        gtk_box_append (GTK_BOX (box), GTK_WIDGET (retry));

        gtk_box_append (GTK_BOX (self->browse.filter_box), GTK_WIDGET (box));
        g_signal_connect_object (retry, "clicked",
                                 G_CALLBACK (load_categories_again), self, 0);
      }

      page_watch_free (watch);
      return;
    }

  fill_categories (self, categories);
  page_watch_free (watch);
}

void
nuvashalauncher_content_page_on_filter_clicked (GtkWidget *widget G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherContentPage *self = NUVASHALAUNCHER_CONTENT_PAGE (user_data);
  gboolean pref_cf = nuvashalauncher_settings_get_prefer_curseforge ();

  if (pref_cf != self->browse.use_curseforge)
    {
      self->browse.use_curseforge = pref_cf;
      nuvashalauncher_content_page_clear_selection (self);
      g_ptr_array_set_size (self->browse.model->categories, 0);
      self->browse.model->categories_loaded = FALSE;
      self->browse.model->offset = 0;
      load_categories (self);
      nuvashalauncher_content_page_run_search (self, FALSE);
      return;
    }

  if (self->browse.model->categories_loaded)
    return;

  load_categories (self);
}

static void
on_loader_toggled (GtkCheckButton *button, gpointer user_data)
{
  NuvashaLauncherContentPage *self = NUVASHALAUNCHER_CONTENT_PAGE (user_data);
  const char *loader =
    g_object_get_data (G_OBJECT (button), "nuvashalauncher-loader");

  if (loader == NULL || self->browse.loaders == NULL)
    return;

  if (gtk_check_button_get_active (button))
    {
      gboolean seen = FALSE;
      for (guint i = 0; i < self->browse.loaders->len; i++)
        if (g_strcmp0 (g_ptr_array_index (self->browse.loaders, i), loader) == 0)
          {
            seen = TRUE;
            break;
          }
      if (!seen)
        g_ptr_array_add (self->browse.loaders, g_strdup (loader));
    }
  else
    {
      GPtrArray *kept = g_ptr_array_new_with_free_func (g_free);
      for (guint i = 0; i < self->browse.loaders->len; i++)
        {
          const char *one = g_ptr_array_index (self->browse.loaders, i);
          if (g_strcmp0 (one, loader) != 0)
            g_ptr_array_add (kept, g_strdup (one));
        }
      g_clear_pointer (&self->browse.loaders, g_ptr_array_unref);
      self->browse.loaders = kept;
    }

  self->browse.model->offset = 0;
  self->browse.filter_dirty = TRUE;
  nuvashalauncher_content_page_on_search_changed (NULL, self);
}

static void
on_category_toggled (GtkCheckButton *button, gpointer user_data)
{
  NuvashaLauncherContentPage *self = NUVASHALAUNCHER_CONTENT_PAGE (user_data);
  const char *category =
    g_object_get_data (G_OBJECT (button), "nuvashalauncher-category");

  if (category == NULL)
    return;

  if (gtk_check_button_get_active (button))
    g_ptr_array_add (self->browse.model->categories, g_strdup (category));
  else
    {

      GPtrArray *kept = g_ptr_array_new_with_free_func (g_free);

      for (guint i = 0; i < self->browse.model->categories->len; i++)
        {
          const char *one = g_ptr_array_index (self->browse.model->categories, i);

          if (g_strcmp0 (one, category) != 0)
            g_ptr_array_add (kept, g_strdup (one));
        }

      g_clear_pointer (&self->browse.model->categories, g_ptr_array_unref);
      self->browse.model->categories = kept;
    }

  self->browse.model->offset = 0;
  self->browse.filter_dirty = TRUE;
  nuvashalauncher_content_page_on_search_changed (NULL, self);
}
