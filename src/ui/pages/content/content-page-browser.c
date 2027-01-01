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

static const char *const sort_values[] = {
  "downloads", "relevance", "newest", "updated", "follows"
};

/* Internal Browse/search workflow for NuvashaLauncherContentPage. */

/* ---------------------------------------------------------- *
 * Browse
 * ---------------------------------------------------------- */

static void on_category_toggled (GtkCheckButton *button, gpointer user_data);

/* Prefetch when the list is within one scroll step of the end. */
void
nuvashalauncher_content_page_on_scroll_changed (GtkAdjustment *adjustment, gpointer user_data)
{
  NuvashaLauncherContentPage *self = NUVASHALAUNCHER_CONTENT_PAGE (user_data);
  gdouble at_end;

  if (self->browse.model->loading_page || self->browse.filter_dirty)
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

  if (self->browse.model->loading_page || self->browse.filter_dirty)
    return;

  nuvashalauncher_content_page_run_search (self, !self->browse.stale_results);
}

static char *
selection_text (NuvashaLauncherContentType type, guint count)
{
  switch (type)
    {
    case NUVASHALAUNCHER_CONTENT_MOD:
      return g_strdup_printf (ngettext ("%u mod selected", "%u mods selected", count), count);
    case NUVASHALAUNCHER_CONTENT_RESOURCE_PACK:
      return g_strdup_printf (ngettext ("%u resource pack selected", "%u resource packs selected", count), count);
    case NUVASHALAUNCHER_CONTENT_SHADER_PACK:
      return g_strdup_printf (ngettext ("%u shader selected", "%u shaders selected", count), count);
    case NUVASHALAUNCHER_CONTENT_DATAPACK:
      return g_strdup_printf (ngettext ("%u datapack selected", "%u datapacks selected", count), count);
    default:
      return g_strdup_printf (ngettext ("%u item selected", "%u items selected", count), count);
    }
}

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

  g_autofree char *text = selection_text (self->type, count);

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

/* The rows of a page of results. @append is FALSE for a new search or a
 * new filter, which starts the list over, and TRUE for the next page,
 * which is added to what is already there. */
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
    adw_status_page_set_title (self->browse.results_status, _("Nothing to show yet"));
    adw_status_page_set_description (self->browse.results_status, NULL);
    gtk_widget_set_visible (GTK_WIDGET (self->browse.results_status), empty);
    gtk_widget_set_visible (GTK_WIDGET (self->browse.results_scroller), !empty);
    gtk_widget_set_visible (GTK_WIDGET (self->browse.retry_row), FALSE);
  }
}

static NuvashaLauncherModrinthResults *
finish_search (GAsyncResult *result, gboolean curseforge, GError **error)
{
  if (!curseforge)
    return nuvashalauncher_modrinth_search_finish (result, error);

  g_autoptr (NuvashaLauncherCurseforgeSearchResult) response =
    nuvashalauncher_curseforge_search_finish (result, error);
  if (response == NULL)
    return NULL;

  NuvashaLauncherModrinthResults *results = g_new0 (NuvashaLauncherModrinthResults, 1);
  results->total_hits = response->total_count;
  results->projects = g_ptr_array_new_with_free_func (
    (GDestroyNotify) nuvashalauncher_catalog_project_free);
  for (guint i = 0; i < response->projects->len; i++)
    g_ptr_array_add (results->projects, nuvashalauncher_curseforge_project_to_modrinth (
      g_ptr_array_index (response->projects, i)));
  return results;
}

static void
search_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer user_data)
{
  g_autoptr (PageWatch) watch = user_data;
  NuvashaLauncherContentPage *self = watch->page;
  if (self == NULL || watch->generation != self->browse.search_generation)
    return;

  /* Changing providers starts a new generation before its response can arrive. */
  gboolean curseforge = self->browse.use_curseforge;
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherModrinthResults) results = finish_search (result, curseforge, &error);
  if (results != NULL)
    {
      gboolean append = nuvashalauncher_content_browser_model_finish_page (
        self->browse.model, results->total_hits);
      results_arrived (self, results, append);
      self->browse.stale_results = results->saved_at > 0;
      if (self->browse.stale_results)
        {
          g_autoptr (GDateTime) date = g_date_time_new_from_unix_local (results->saved_at);
          g_autofree char *when = g_date_time_format (date, "%x %X");
          g_autofree char *saved = g_strdup_printf (_("Showing results saved on %s. Retry to refresh."), when);
          gtk_label_set_text (self->browse.retry_label, saved);
          gtk_widget_set_tooltip_text (GTK_WIDGET (self->browse.retry_label), saved);
          gtk_widget_set_visible (GTK_WIDGET (self->browse.retry_row), TRUE);
        }
      return;
    }

  self->browse.stale_results = FALSE;
  gboolean append = nuvashalauncher_content_browser_model_fail_page (self->browse.model);
  if (nuvashalauncher_error_is_cancelled (error))
    return;

  const char *message = nuvashalauncher_error_message (error);
  if (append)
    {
      gtk_label_set_text (self->browse.retry_label, message);
      gtk_widget_set_tooltip_text (GTK_WIDGET (self->browse.retry_label), message);
      gtk_widget_set_visible (GTK_WIDGET (self->browse.retry_row), TRUE);
      return;
    }

  const char *title = curseforge ? _("Could not search CurseForge") : _("Could not search Modrinth");
  g_autofree char *escaped = g_markup_escape_text (message, -1);
  g_list_store_remove_all (self->browse.store);
  gtk_widget_set_visible (GTK_WIDGET (self->browse.results_loading), FALSE);
  gtk_widget_set_visible (GTK_WIDGET (self->browse.results_status), TRUE);
  adw_status_page_set_title (self->browse.results_status, title);
  adw_status_page_set_description (self->browse.results_status, escaped);
  show_error (self, title, error);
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
  NuvashaLauncherContentBrowserModel *model = self->browse.model;
  GCancellable *cancellable = nuvashalauncher_content_browser_model_begin_search (model, append);
  GPtrArray *loaders = self->type == NUVASHALAUNCHER_CONTENT_MOD &&
                       self->browse.loaders != NULL && self->browse.loaders->len > 0
                         ? self->browse.loaders : NULL;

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

  PageWatch *watch = page_watch_new (self);
  watch->generation = ++self->browse.search_generation;
  if (self->browse.use_curseforge)
    {
      NuvashaLauncherCurseforgeSearchQuery query = {
        .type = self->type,
        .query = model->query,
        .minecraft_version = self->minecraft_version,
        .loader = self->type == NUVASHALAUNCHER_CONTENT_MOD ? self->loader : NULL,
        .loaders = loaders,
        .category_ids = model->categories,
        .sort_field = cf_sort_field_from_string (self->browse.sort),
        .index = model->offset,
        .page_size = RESULTS_PER_PAGE,
      };
      watch->operation = nuvashalauncher_curseforge_search_async (&query, search_ready, watch);
    }
  else
    {
      NuvashaLauncherModrinthSearch search = {
        .type = self->type,
        .query = model->query,
        .minecraft_version = self->minecraft_version,
        .loader = loaders == NULL ? self->loader : NULL,
        .loaders = loaders,
        .categories = model->categories,
        .sort = self->browse.sort,
        .offset = model->offset,
        .limit = RESULTS_PER_PAGE,
      };
      watch->operation = nuvashalauncher_modrinth_search_async (&search, search_ready, watch);
    }
  nuvashalauncher_task_scope_follow_cancellable (watch->operation, cancellable);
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

  load_categories (self);
}

static void on_loader_toggled (GtkCheckButton *button, gpointer user_data);

static void
switch_provider (NuvashaLauncherContentPage *self, gboolean want_cf)
{
  if (self->browse.model->debounce_source != 0)
    {
      nuvashalauncher_task_scope_remove_source (self->browse.model->scope,
                                                self->browse.model->debounce_source);
      self->browse.model->debounce_source = 0;
    }

  self->browse.use_curseforge = want_cf;
  nuvashalauncher_content_browser_model_set_query (
    self->browse.model, gtk_editable_get_text (GTK_EDITABLE (self->browse.search_entry)));
  nuvashalauncher_content_page_clear_selection (self);
  g_ptr_array_set_size (self->browse.model->categories, 0);
  self->browse.model->categories_loaded = FALSE;
  self->browse.filter_dirty = FALSE;

  /* Reload categories for the newly selected provider and re-run search. */
  load_categories (self);
  nuvashalauncher_content_page_run_search (self, FALSE);
}

static void
on_content_provider_changed (GObject *object, GParamSpec *pspec G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherContentPage *self = user_data;
  gboolean want_cf = gtk_drop_down_get_selected (GTK_DROP_DOWN (object)) == 1;
  if (want_cf == self->browse.use_curseforge)
    return;

  nuvashalauncher_settings_set_prefer_curseforge (want_cf);
  switch_provider (self, want_cf);
}

static void
on_content_sort_changed (GObject *object, GParamSpec *pspec G_GNUC_UNUSED,
                         gpointer user_data)
{
  NuvashaLauncherContentPage *self = NUVASHALAUNCHER_CONTENT_PAGE (user_data);
  GtkDropDown *drop = GTK_DROP_DOWN (object);
  guint selected = gtk_drop_down_get_selected (drop);

  if (selected >= G_N_ELEMENTS (sort_values))
    return;
  g_free (self->browse.sort);
  self->browse.sort = g_strdup (sort_values[selected]);
  self->browse.filter_dirty = TRUE;
  nuvashalauncher_content_page_on_search_changed (NULL, self);
}

static void
fill_filter_controls (NuvashaLauncherContentPage *self)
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

      nuvashalauncher_browser_append_heading (GTK_BOX (self->browse.filter_box), _("Loader"));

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
}

static void
finish_categories (PageWatch *request, GAsyncResult *result, gboolean curseforge)
{
  g_autoptr (PageWatch) watch = request;
  NuvashaLauncherContentPage *self = watch->page;
  if (self == NULL)
    return;

  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) categories = curseforge
    ? nuvashalauncher_curseforge_categories_finish (result, &error)
    : nuvashalauncher_modrinth_categories_finish (result, &error);
  if (self->browse.use_curseforge != curseforge || self->browse.filter_box == NULL)
    return;

  /* Keep the provider selector available even when loading fails. */
  fill_filter_controls (self);
  GtkBox *filters = GTK_BOX (self->browse.filter_box);
  if (categories != NULL)
    {
      nuvashalauncher_browser_append_categories (filters, categories, curseforge,
                                                G_CALLBACK (on_category_toggled), self);
      return;
    }

  self->browse.model->categories_loaded = FALSE;
  if (nuvashalauncher_error_is_cancelled (error) ||
      g_error_matches (error, NUVASHALAUNCHER_CURSEFORGE_ERROR,
                       NUVASHALAUNCHER_CURSEFORGE_ERROR_NO_API_KEY))
    return;
  const char *message = error != NULL ? nuvashalauncher_error_message (error) : NULL;
  GtkBox *box = GTK_BOX (gtk_box_new (GTK_ORIENTATION_VERTICAL, 6));
  GtkWidget *label = gtk_label_new (message != NULL ? message : _("Could not load categories"));
  gtk_widget_set_tooltip_text (label, message);
  gtk_label_set_wrap (GTK_LABEL (label), TRUE);
  gtk_widget_set_size_request (GTK_WIDGET (box), 220, -1);
  if (curseforge)
    gtk_widget_set_margin_top (GTK_WIDGET (box), 6);
  GtkWidget *retry = gtk_button_new_with_label (_("Retry"));
  gtk_box_append (box, label);
  gtk_box_append (box, retry);
  gtk_box_append (filters, GTK_WIDGET (box));
  g_signal_connect_object (retry, "clicked", G_CALLBACK (load_categories_again), self, 0);
}

static void
cf_categories_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer user_data)
{
  finish_categories (user_data, result, TRUE);
}

static void
categories_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer user_data)
{
  finish_categories (user_data, result, FALSE);
}

void
nuvashalauncher_content_page_on_filter_clicked (GtkWidget *widget G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherContentPage *self = NUVASHALAUNCHER_CONTENT_PAGE (user_data);
  gboolean pref_cf = nuvashalauncher_settings_get_prefer_curseforge ();

  if (pref_cf != self->browse.use_curseforge)
    switch_provider (self, pref_cf);
  else if (!self->browse.model->categories_loaded)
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

  nuvashalauncher_browser_set_filter (self->browse.loaders, loader,
                                      gtk_check_button_get_active (button));
  self->browse.filter_dirty = TRUE;
  nuvashalauncher_content_page_on_search_changed (NULL, self);
}

static void
on_category_toggled (GtkCheckButton *button, gpointer user_data)
{
  NuvashaLauncherContentPage *self = NUVASHALAUNCHER_CONTENT_PAGE (user_data);
  if (!nuvashalauncher_browser_toggle_category (button, self->browse.model->categories))
    return;
  self->browse.filter_dirty = TRUE;
  nuvashalauncher_content_page_on_search_changed (NULL, self);
}
