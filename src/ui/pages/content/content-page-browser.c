/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "content-page-private.h"
#include "content/content-index.h"
#include "widgets/icons.h"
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
      return;
    }

  const char *format = NULL;
  switch (self->type)
    {
    case NUVASHALAUNCHER_CONTENT_MOD:
      format = ngettext ("%u mod selected", "%u mods selected", count);
      break;
    case NUVASHALAUNCHER_CONTENT_RESOURCE_PACK:
      format = ngettext ("%u resource pack selected", "%u resource packs selected", count);
      break;
    case NUVASHALAUNCHER_CONTENT_SHADER_PACK:
      format = ngettext ("%u shader selected", "%u shaders selected", count);
      break;
    case NUVASHALAUNCHER_CONTENT_DATAPACK:
      format = ngettext ("%u datapack selected", "%u datapacks selected", count);
      break;
    default:
      format = ngettext ("%u item selected", "%u items selected", count);
      break;
    }

  g_autofree char *text = g_strdup_printf (format, count);
  gtk_label_set_text (self->browse.selection_label, text);
  gtk_action_bar_set_revealed (self->browse.selection_bar, TRUE);
}

/* ---------------------------------------------------------- *
 * Virtualized Browse Row Item & Factory
 * ---------------------------------------------------------- */

typedef struct _ContentProjectRowItem ContentProjectRowItem;
typedef struct _ContentProjectRowItemClass ContentProjectRowItemClass;

struct _ContentProjectRowItem
{
  GObject parent_instance;
  NuvashaLauncherModrinthProject *project; /* owned by browse.model->results */
  gboolean selected;
};

struct _ContentProjectRowItemClass
{
  GObjectClass parent_class;
};

G_DEFINE_AUTOPTR_CLEANUP_FUNC (ContentProjectRowItem, g_object_unref)

enum {
  PROJECT_ITEM_SIGNAL_CHANGED,
  PROJECT_ITEM_N_SIGNALS
};

static guint project_item_signals[PROJECT_ITEM_N_SIGNALS];

GType content_project_row_item_get_type (void);
G_DEFINE_TYPE (ContentProjectRowItem, content_project_row_item, G_TYPE_OBJECT)

static void
content_project_row_item_class_init (ContentProjectRowItemClass *klass)
{
  project_item_signals[PROJECT_ITEM_SIGNAL_CHANGED] =
    g_signal_new ("changed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0,
                  NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void
content_project_row_item_init (ContentProjectRowItem *self G_GNUC_UNUSED)
{
}

static ContentProjectRowItem *
content_project_row_item_new (NuvashaLauncherModrinthProject *project,
                              gboolean selected)
{
  ContentProjectRowItem *item = g_object_new (content_project_row_item_get_type (), NULL);
  item->project = project;
  item->selected = selected;
  return item;
}

typedef struct {
  NuvashaLauncherContentPage *page; /* weak/borrowed while page lives */
  GtkWidget *icon;
  GtkLabel *title;
  GtkLabel *subtitle;
  GtkCheckButton *check;
  GtkButton *versions_btn;
  ContentProjectRowItem *item;
  gulong changed_handler;
  gulong check_handler;
  GCancellable *icon_cancellable;
} BrowseRowWidgets;

static void
browse_row_widgets_free (gpointer data)
{
  BrowseRowWidgets *rw = data;
  if (rw == NULL)
    return;
  if (rw->icon_cancellable != NULL)
    {
      g_cancellable_cancel (rw->icon_cancellable);
      g_clear_object (&rw->icon_cancellable);
    }
  g_clear_signal_handler (&rw->changed_handler, rw->item);
  g_clear_object (&rw->item);
  g_free (rw);
}

static void
on_row_check_toggled (GtkCheckButton *check, gpointer user_data)
{
  BrowseRowWidgets *rw = user_data;
  NuvashaLauncherContentPage *self = rw->page;

  if (self == NULL || rw->item == NULL || rw->item->project == NULL ||
      rw->item->project->project_id == NULL)
    return;

  NuvashaLauncherModrinthProject *project = rw->item->project;
  gboolean active = gtk_check_button_get_active (check);
  rw->item->selected = active;

  if (self->browse.selected_projects == NULL)
    self->browse.selected_projects =
      g_hash_table_new_full (g_str_hash, g_str_equal, g_free,
                             (GDestroyNotify) nuvashalauncher_modrinth_project_free);

  if (active)
    {
      if (!g_hash_table_contains (self->browse.selected_projects, project->project_id))
        g_hash_table_insert (self->browse.selected_projects,
                             g_strdup (project->project_id),
                             nuvashalauncher_modrinth_project_copy (project));
    }
  else
    {
      g_hash_table_remove (self->browse.selected_projects, project->project_id);
    }

  update_selection_ui (self);
}

static void
on_row_card_released (GtkGestureClick *gesture G_GNUC_UNUSED,
                      int n_press G_GNUC_UNUSED,
                      double x G_GNUC_UNUSED, double y G_GNUC_UNUSED,
                      gpointer user_data)
{
  BrowseRowWidgets *rw = user_data;
  if (rw->check != NULL)
    gtk_check_button_set_active (rw->check, !gtk_check_button_get_active (rw->check));
}

void
nuvashalauncher_content_page_clear_selection (NuvashaLauncherContentPage *self)
{
  if (self == NULL)
    return;

  if (self->browse.selected_projects != NULL)
    g_hash_table_remove_all (self->browse.selected_projects);
  update_selection_ui (self);

  if (self->browse.store != NULL)
    {
      guint n = g_list_model_get_n_items (G_LIST_MODEL (self->browse.store));
      for (guint i = 0; i < n; i++)
        {
          g_autoptr (ContentProjectRowItem) item =
            g_list_model_get_item (G_LIST_MODEL (self->browse.store), i);
          if (item != NULL && item->selected)
            {
              item->selected = FALSE;
              g_signal_emit (item, project_item_signals[PROJECT_ITEM_SIGNAL_CHANGED], 0);
            }
        }
    }
}

void
nuvashalauncher_content_page_on_batch_install_clicked (GtkButton *button G_GNUC_UNUSED,
                                                      gpointer user_data)
{
  NuvashaLauncherContentPage *self = NUVASHALAUNCHER_CONTENT_PAGE (user_data);
  if (self->browse.selected_projects == NULL ||
      g_hash_table_size (self->browse.selected_projects) == 0)
    return;

  GPtrArray *projects = g_ptr_array_new_with_free_func (
    (GDestroyNotify) nuvashalauncher_modrinth_project_free);

  GHashTableIter iter;
  gpointer key, value;
  g_hash_table_iter_init (&iter, self->browse.selected_projects);
  while (g_hash_table_iter_next (&iter, &key, &value))
    g_ptr_array_add (projects, nuvashalauncher_modrinth_project_copy (value));

  nuvashalauncher_content_page_start_batch_plan (self, projects);
}

static void
on_row_versions_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  BrowseRowWidgets *rw = user_data;
  if (rw->page != NULL && rw->item != NULL && rw->item->project != NULL)
    nuvashalauncher_content_page_choose_version (rw->page, rw->item->project);
}

static void
on_project_item_changed (ContentProjectRowItem *item, gpointer user_data)
{
  BrowseRowWidgets *rw = user_data;
  if (rw->check != NULL)
    {
      g_signal_handler_block (rw->check, rw->check_handler);
      gtk_check_button_set_active (rw->check, item->selected);
      g_signal_handler_unblock (rw->check, rw->check_handler);
    }
}

static void
browse_factory_setup (GtkSignalListItemFactory *factory G_GNUC_UNUSED,
                      GtkListItem *list_item,
                      gpointer user_data)
{
  NuvashaLauncherContentPage *self = NUVASHALAUNCHER_CONTENT_PAGE (user_data);
  BrowseRowWidgets *rw = g_new0 (BrowseRowWidgets, 1);
  rw->page = self;

  AdwClamp *clamp = ADW_CLAMP (adw_clamp_new ());
  adw_clamp_set_maximum_size (clamp, 800);
  gtk_widget_set_hexpand (GTK_WIDGET (clamp), TRUE);

  GtkBox *card = GTK_BOX (gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12));
  gtk_widget_add_css_class (GTK_WIDGET (card), "card");
  gtk_widget_add_css_class (GTK_WIDGET (card), "nuvashalauncher-virtual-row");
  gtk_widget_set_hexpand (GTK_WIDGET (card), TRUE);

  rw->icon = nuvashalauncher_icon_widget_new_pack_placeholder ();
  gtk_widget_set_valign (rw->icon, GTK_ALIGN_CENTER);
  gtk_box_append (card, rw->icon);

  GtkBox *labels = GTK_BOX (gtk_box_new (GTK_ORIENTATION_VERTICAL, 2));
  gtk_widget_set_hexpand (GTK_WIDGET (labels), TRUE);
  gtk_widget_set_valign (GTK_WIDGET (labels), GTK_ALIGN_CENTER);

  rw->title = GTK_LABEL (gtk_label_new (NULL));
  gtk_label_set_xalign (rw->title, 0.0f);
  gtk_label_set_ellipsize (rw->title, PANGO_ELLIPSIZE_END);
  gtk_widget_add_css_class (GTK_WIDGET (rw->title), "heading");

  rw->subtitle = GTK_LABEL (gtk_label_new (NULL));
  gtk_label_set_xalign (rw->subtitle, 0.0f);
  gtk_label_set_lines (rw->subtitle, 2);
  gtk_label_set_wrap (rw->subtitle, TRUE);
  gtk_label_set_ellipsize (rw->subtitle, PANGO_ELLIPSIZE_END);
  gtk_widget_add_css_class (GTK_WIDGET (rw->subtitle), "caption");
  gtk_widget_add_css_class (GTK_WIDGET (rw->subtitle), "dim-label");

  gtk_box_append (labels, GTK_WIDGET (rw->title));
  gtk_box_append (labels, GTK_WIDGET (rw->subtitle));
  gtk_box_append (card, GTK_WIDGET (labels));

  rw->check = GTK_CHECK_BUTTON (gtk_check_button_new ());
  gtk_widget_set_valign (GTK_WIDGET (rw->check), GTK_ALIGN_CENTER);
  gtk_widget_set_tooltip_text (GTK_WIDGET (rw->check), _("Select"));
  rw->check_handler = g_signal_connect (rw->check, "toggled",
                                        G_CALLBACK (on_row_check_toggled), rw);
  gtk_box_append (card, GTK_WIDGET (rw->check));

  rw->versions_btn = GTK_BUTTON (gtk_button_new_from_icon_name ("pan-down-symbolic"));
  gtk_widget_add_css_class (GTK_WIDGET (rw->versions_btn), "flat");
  gtk_widget_set_valign (GTK_WIDGET (rw->versions_btn), GTK_ALIGN_CENTER);
  gtk_widget_set_tooltip_text (GTK_WIDGET (rw->versions_btn), _("Install"));
  gtk_accessible_update_property (GTK_ACCESSIBLE (rw->versions_btn),
                                  GTK_ACCESSIBLE_PROPERTY_LABEL, _("Install"), -1);
  g_signal_connect (rw->versions_btn, "clicked",
                    G_CALLBACK (on_row_versions_clicked), rw);
  gtk_box_append (card, GTK_WIDGET (rw->versions_btn));

  GtkGesture *click = gtk_gesture_click_new ();
  g_signal_connect (click, "released", G_CALLBACK (on_row_card_released), rw);
  gtk_widget_add_controller (GTK_WIDGET (labels), GTK_EVENT_CONTROLLER (click));

  adw_clamp_set_child (clamp, GTK_WIDGET (card));
  gtk_list_item_set_child (list_item, GTK_WIDGET (clamp));
  gtk_list_item_set_activatable (list_item, FALSE);
  g_object_set_data_full (G_OBJECT (list_item), "nuvashalauncher-browse-rw",
                          rw, browse_row_widgets_free);
}

static void
browse_factory_bind (GtkSignalListItemFactory *factory G_GNUC_UNUSED,
                     GtkListItem *list_item,
                     gpointer user_data G_GNUC_UNUSED)
{
  BrowseRowWidgets *rw = g_object_get_data (G_OBJECT (list_item), "nuvashalauncher-browse-rw");
  ContentProjectRowItem *item = gtk_list_item_get_item (list_item);
  if (rw == NULL || item == NULL || item->project == NULL)
    return;

  rw->item = g_object_ref (item);
  rw->changed_handler = g_signal_connect (item, "changed",
                                          G_CALLBACK (on_project_item_changed), rw);

  gtk_label_set_text (rw->title, item->project->title != NULL ? item->project->title : "");
  g_autofree char *line = description_line (item->project->description, 0);
  gtk_label_set_text (rw->subtitle, line != NULL ? line : "");

  g_signal_handler_block (rw->check, rw->check_handler);
  gtk_check_button_set_active (rw->check, item->selected);
  g_signal_handler_unblock (rw->check, rw->check_handler);

  g_cancellable_cancel (rw->icon_cancellable);
  g_clear_object (&rw->icon_cancellable);
  rw->icon_cancellable = g_cancellable_new ();
  nuvashalauncher_icon_widget_bind_url (rw->icon, item->project->icon_url,
                                        rw->icon_cancellable);
}

static void
browse_factory_unbind (GtkSignalListItemFactory *factory G_GNUC_UNUSED,
                       GtkListItem *list_item,
                       gpointer user_data G_GNUC_UNUSED)
{
  BrowseRowWidgets *rw = g_object_get_data (G_OBJECT (list_item), "nuvashalauncher-browse-rw");
  if (rw == NULL)
    return;

  g_cancellable_cancel (rw->icon_cancellable);
  g_clear_object (&rw->icon_cancellable);
  nuvashalauncher_icon_widget_clear (rw->icon);
  g_clear_signal_handler (&rw->changed_handler, rw->item);
  g_clear_object (&rw->item);
}

GtkListView *
nuvashalauncher_content_page_create_browse_list_view (NuvashaLauncherContentPage *self)
{
  self->browse.store = g_list_store_new (content_project_row_item_get_type ());
  g_autoptr (GtkNoSelection) selection =
    gtk_no_selection_new (G_LIST_MODEL (g_object_ref (self->browse.store)));
  g_autoptr (GtkListItemFactory) factory = gtk_signal_list_item_factory_new ();

  g_signal_connect_object (factory, "setup", G_CALLBACK (browse_factory_setup), self, 0);
  g_signal_connect_object (factory, "bind", G_CALLBACK (browse_factory_bind), self, 0);
  g_signal_connect_object (factory, "unbind", G_CALLBACK (browse_factory_unbind), self, 0);

  GtkListView *list_view = GTK_LIST_VIEW (
    gtk_list_view_new (GTK_SELECTION_MODEL (g_steal_pointer (&selection)),
                       g_steal_pointer (&factory)));
  gtk_widget_add_css_class (GTK_WIDGET (list_view), "nuvashalauncher-virtual-list");
  return list_view;
}

static void
results_arrived (NuvashaLauncherContentPage *self, NuvashaLauncherModrinthResults *results,
                 gboolean append)
{
  guint shown = 0;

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
      NuvashaLauncherModrinthProject *project = g_ptr_array_index (results->projects, i);
      NuvashaLauncherModrinthProject *stored =
        (NuvashaLauncherModrinthProject *)
        nuvashalauncher_content_browser_model_accept_project (self->browse.model, project);

      if (stored == NULL)
        continue;

      gboolean selected = self->browse.selected_projects != NULL &&
                          g_hash_table_contains (self->browse.selected_projects,
                                                 stored->project_id);
      g_ptr_array_add (batch, content_project_row_item_new (stored, selected));
      shown++;
    }

  if (batch->len > 0)
    g_list_store_splice (self->browse.store,
                         g_list_model_get_n_items (G_LIST_MODEL (self->browse.store)),
                         0, batch->pdata, batch->len);

  nuvashalauncher_content_browser_model_advance_offset (self->browse.model, shown);

  {
    gboolean empty = self->browse.model->results->len == 0;

    if (self->browse.results_loading != NULL)
      gtk_widget_set_visible (GTK_WIDGET (self->browse.results_loading), FALSE);
    adw_status_page_set_description (ADW_STATUS_PAGE (self->browse.results_status), NULL);
    gtk_widget_set_visible (GTK_WIDGET (self->browse.results_status), empty);
    gtk_widget_set_visible (GTK_WIDGET (self->browse.results_scroller), !empty);
    gtk_widget_set_visible (GTK_WIDGET (self->browse.loading_more), FALSE);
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

  if (results == NULL)
    {
      append = nuvashalauncher_content_browser_model_fail_page (self->browse.model);

      if (nuvashalauncher_error_is_cancelled (error))
        {
          page_watch_free (watch);
          return;
        }

      gtk_widget_set_visible (GTK_WIDGET (self->browse.loading_more), FALSE);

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
              !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
            {
              g_autofree char *escaped = g_markup_escape_text (nuvashalauncher_error_message (error), -1);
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

void
nuvashalauncher_content_page_run_search (NuvashaLauncherContentPage *self, gboolean append)
{
  g_autoptr (NuvashaLauncherModrinthSearch) search = g_new0 (NuvashaLauncherModrinthSearch, 1);

  search->type = self->type;
  search->query = g_strdup (self->browse.model->query != NULL ? self->browse.model->query : "");
  search->minecraft_version = g_strdup (self->minecraft_version);
  search->loader = self->loader != NULL ? g_strdup (self->loader) : NULL;
  search->categories = self->browse.model->categories != NULL
                           ? g_ptr_array_ref (self->browse.model->categories)
                           : NULL;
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

  /* Show a spinner while loading the next page. */
  gtk_widget_set_visible (GTK_WIDGET (self->browse.loading_more), TRUE);
  gtk_widget_set_visible (GTK_WIDGET (self->browse.retry_row), FALSE);

  {
    PageWatch *watch = page_watch_new (self);

    watch->operation = nuvashalauncher_modrinth_search_async (search, search_ready, watch);
    nuvashalauncher_task_scope_follow_cancellable (watch->operation, cancellable);
  }
}

static gboolean
on_search_timeout (gpointer user_data)
{
  NuvashaLauncherContentPage *self = NUVASHALAUNCHER_CONTENT_PAGE (user_data);
  const char *text = gtk_editable_get_text (GTK_EDITABLE (self->browse.search_entry));
  gboolean filter_dirty = GPOINTER_TO_INT (
    g_object_get_data (G_OBJECT (self), "nuvashalauncher-filter-dirty"));

  nuvashalauncher_task_scope_forget_source (self->browse.model->scope,
                                self->browse.model->debounce_source);
  self->browse.model->debounce_source = 0;
  g_object_set_data (G_OBJECT (self), "nuvashalauncher-filter-dirty", NULL);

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
      !gtk_widget_get_visible (GTK_WIDGET (self->installed.search_entry)))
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

static void
load_categories (NuvashaLauncherContentPage *self)
{
  g_autofree char *project_type =
    nuvashalauncher_modrinth_project_type_for_content (self->type);

  self->browse.model->categories_loaded = TRUE;
  {
    PageWatch *watch = page_watch_new (self);

    watch->operation = nuvashalauncher_modrinth_categories_async (project_type,
                                                      categories_ready, watch);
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

  if (self->browse.filter_box == NULL)
    {
      page_watch_free (watch);
      return;
    }

  /* A failed request is said so, with a way to try again: an empty list
   * of check buttons reads as "no categories", not as a failure. */
  if (categories == NULL)
    {
      GtkWidget *child = gtk_widget_get_first_child (GTK_WIDGET (self->browse.filter_box));

      while (child != NULL)
        {
          GtkWidget *next = gtk_widget_get_next_sibling (child);

          gtk_box_remove (GTK_BOX (self->browse.filter_box), child);
          child = next;
        }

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

  if (self->browse.model->categories_loaded)
    return;

  load_categories (self);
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
  g_object_set_data (G_OBJECT (self), "nuvashalauncher-filter-dirty",
                     GINT_TO_POINTER (1));
  nuvashalauncher_content_page_on_search_changed (NULL, self);
}
