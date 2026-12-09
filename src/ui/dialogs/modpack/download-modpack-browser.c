/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Modrinth modpack browsing and search. */
#include "download-modpack-dialog-private.h"
#include "content/content-format.h"
#include "download/downloads.h"
#include "download/download.h"
#include "widgets/ui-feedback.h"
#include "widgets/filter-entry.h"
#include "util/i18n.h"
#include "widgets/icons.h"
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
on_modpack_loader_changed (GObject *object, GParamSpec *pspec G_GNUC_UNUSED,
                           gpointer user_data)
{
  NuvashaLauncherDownloadModpackDialog *self = user_data;
  GtkDropDown *drop = GTK_DROP_DOWN (object);
  /* API values follow the dropdown order, never its translated labels. */
  static const char *const loader_values[] = {
    NULL, "fabric", "forge", "neoforge", "quilt"
  };
  guint selected = gtk_drop_down_get_selected (drop);

  g_ptr_array_set_size (self->filter_loaders, 0);
  if (selected > 0 && selected < G_N_ELEMENTS (loader_values))
    g_ptr_array_add (self->filter_loaders, g_strdup (loader_values[selected]));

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
 * Virtualized Modpack Row Item & Factory
 * ---------------------------------------------------------- */

typedef struct _ModpackProjectRowItem ModpackProjectRowItem;
typedef struct _ModpackProjectRowItemClass ModpackProjectRowItemClass;

struct _ModpackProjectRowItem
{
  GObject parent_instance;
  NuvashaLauncherModrinthProject *project; /* owned by self->hits */
  gboolean selected;
};

struct _ModpackProjectRowItemClass
{
  GObjectClass parent_class;
};

G_DEFINE_AUTOPTR_CLEANUP_FUNC (ModpackProjectRowItem, g_object_unref)

enum {
  MODPACK_ITEM_SIGNAL_CHANGED,
  MODPACK_ITEM_N_SIGNALS
};

static guint modpack_item_signals[MODPACK_ITEM_N_SIGNALS];

GType modpack_project_row_item_get_type (void);
G_DEFINE_TYPE (ModpackProjectRowItem, modpack_project_row_item, G_TYPE_OBJECT)

static void
modpack_project_row_item_class_init (ModpackProjectRowItemClass *klass)
{
  modpack_item_signals[MODPACK_ITEM_SIGNAL_CHANGED] =
    g_signal_new ("changed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0,
                  NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void
modpack_project_row_item_init (ModpackProjectRowItem *self G_GNUC_UNUSED)
{
}

static ModpackProjectRowItem *
modpack_project_row_item_new (NuvashaLauncherModrinthProject *project,
                              gboolean selected)
{
  ModpackProjectRowItem *item = g_object_new (modpack_project_row_item_get_type (), NULL);
  item->project = project;
  item->selected = selected;
  return item;
}

typedef struct {
  NuvashaLauncherDownloadModpackDialog *dialog; /* weak/borrowed */
  GtkWidget *icon;
  GtkLabel *title;
  GtkLabel *subtitle;
  GtkCheckButton *check;
  GtkButton *versions_btn;
  ModpackProjectRowItem *item;
  gulong changed_handler;
  gulong check_handler;
  GCancellable *icon_cancellable;
} ModpackRowWidgets;

static void
modpack_row_widgets_free (gpointer data)
{
  ModpackRowWidgets *rw = data;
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
      return;
    }

  const char *format = ngettext ("%u modpack selected", "%u modpacks selected", count);
  g_autofree char *text = g_strdup_printf (format, count);
  gtk_label_set_text (self->selection_label, text);
  gtk_action_bar_set_revealed (self->selection_bar, TRUE);
}

static void
on_modpack_row_check_toggled (GtkCheckButton *check, gpointer user_data)
{
  ModpackRowWidgets *rw = user_data;
  NuvashaLauncherDownloadModpackDialog *self = rw->dialog;

  if (self == NULL || rw->item == NULL || rw->item->project == NULL ||
      rw->item->project->project_id == NULL)
    return;

  NuvashaLauncherModrinthProject *project = rw->item->project;
  gboolean active = gtk_check_button_get_active (check);
  rw->item->selected = active;

  if (self->selected_projects == NULL)
    self->selected_projects =
      g_hash_table_new_full (g_str_hash, g_str_equal, g_free,
                             (GDestroyNotify) nuvashalauncher_modrinth_project_free);

  if (active)
    {
      if (!g_hash_table_contains (self->selected_projects, project->project_id))
        g_hash_table_insert (self->selected_projects,
                             g_strdup (project->project_id),
                             nuvashalauncher_modrinth_project_copy (project));
    }
  else
    {
      g_hash_table_remove (self->selected_projects, project->project_id);
    }

  update_modpack_selection_ui (self);
}

static void
on_modpack_card_released (GtkGestureClick *gesture G_GNUC_UNUSED,
                          int n_press G_GNUC_UNUSED,
                          double x G_GNUC_UNUSED, double y G_GNUC_UNUSED,
                          gpointer user_data)
{
  ModpackRowWidgets *rw = user_data;
  if (rw->check != NULL)
    gtk_check_button_set_active (rw->check, !gtk_check_button_get_active (rw->check));
}

void
modpack_dialog_clear_selection (NuvashaLauncherDownloadModpackDialog *self)
{
  if (self == NULL)
    return;

  if (self->selected_projects != NULL)
    g_hash_table_remove_all (self->selected_projects);
  update_modpack_selection_ui (self);

  if (self->results_store != NULL)
    {
      guint n = g_list_model_get_n_items (G_LIST_MODEL (self->results_store));
      for (guint i = 0; i < n; i++)
        {
          g_autoptr (ModpackProjectRowItem) item =
            g_list_model_get_item (G_LIST_MODEL (self->results_store), i);
          if (item != NULL && item->selected)
            {
              item->selected = FALSE;
              g_signal_emit (item, modpack_item_signals[MODPACK_ITEM_SIGNAL_CHANGED], 0);
            }
        }
    }
}

static void
on_modpack_item_changed (ModpackProjectRowItem *item, gpointer user_data)
{
  ModpackRowWidgets *rw = user_data;
  if (rw->check != NULL)
    {
      g_signal_handler_block (rw->check, rw->check_handler);
      gtk_check_button_set_active (rw->check, item->selected);
      g_signal_handler_unblock (rw->check, rw->check_handler);
    }
}

static void
on_modpack_row_versions_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  ModpackRowWidgets *rw = user_data;
  if (rw->dialog != NULL && rw->item != NULL && rw->item->project != NULL)
    modpack_choose_version (rw->dialog, rw->item->project);
}

static void
modpack_factory_setup (GtkSignalListItemFactory *factory G_GNUC_UNUSED,
                       GtkListItem *list_item,
                       gpointer user_data)
{
  NuvashaLauncherDownloadModpackDialog *self =
    NUVASHALAUNCHER_DOWNLOAD_MODPACK_DIALOG (user_data);
  ModpackRowWidgets *rw = g_new0 (ModpackRowWidgets, 1);
  rw->dialog = self;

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
                                        G_CALLBACK (on_modpack_row_check_toggled), rw);
  gtk_box_append (card, GTK_WIDGET (rw->check));

  rw->versions_btn = GTK_BUTTON (gtk_button_new_from_icon_name ("pan-down-symbolic"));
  gtk_widget_add_css_class (GTK_WIDGET (rw->versions_btn), "flat");
  gtk_widget_set_valign (GTK_WIDGET (rw->versions_btn), GTK_ALIGN_CENTER);
  gtk_widget_set_tooltip_text (GTK_WIDGET (rw->versions_btn), _("Install"));
  gtk_accessible_update_property (GTK_ACCESSIBLE (rw->versions_btn),
                                  GTK_ACCESSIBLE_PROPERTY_LABEL, _("Install"), -1);
  g_signal_connect (rw->versions_btn, "clicked",
                    G_CALLBACK (on_modpack_row_versions_clicked), rw);
  gtk_box_append (card, GTK_WIDGET (rw->versions_btn));

  GtkGesture *click = gtk_gesture_click_new ();
  g_signal_connect (click, "released", G_CALLBACK (on_modpack_card_released), rw);
  gtk_widget_add_controller (GTK_WIDGET (labels), GTK_EVENT_CONTROLLER (click));

  gtk_list_item_set_child (list_item, GTK_WIDGET (card));
  gtk_list_item_set_activatable (list_item, FALSE);
  g_object_set_data_full (G_OBJECT (list_item), "nuvashalauncher-modpack-rw",
                          rw, modpack_row_widgets_free);
}

static char *one_line (const char *text);

static void
modpack_factory_bind (GtkSignalListItemFactory *factory G_GNUC_UNUSED,
                      GtkListItem *list_item,
                      gpointer user_data G_GNUC_UNUSED)
{
  ModpackRowWidgets *rw = g_object_get_data (G_OBJECT (list_item), "nuvashalauncher-modpack-rw");
  ModpackProjectRowItem *item = gtk_list_item_get_item (list_item);
  if (rw == NULL || item == NULL || item->project == NULL)
    return;

  rw->item = g_object_ref (item);
  rw->changed_handler = g_signal_connect (item, "changed",
                                          G_CALLBACK (on_modpack_item_changed), rw);

  gtk_label_set_text (rw->title, item->project->title != NULL ? item->project->title : "");
  g_autofree char *line = one_line (item->project->description);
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
modpack_factory_unbind (GtkSignalListItemFactory *factory G_GNUC_UNUSED,
                        GtkListItem *list_item,
                        gpointer user_data G_GNUC_UNUSED)
{
  ModpackRowWidgets *rw = g_object_get_data (G_OBJECT (list_item), "nuvashalauncher-modpack-rw");
  if (rw == NULL)
    return;

  g_cancellable_cancel (rw->icon_cancellable);
  g_clear_object (&rw->icon_cancellable);
  nuvashalauncher_icon_widget_clear (rw->icon);
  g_clear_signal_handler (&rw->changed_handler, rw->item);
  g_clear_object (&rw->item);
}

static void
on_modpack_batch_install_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherDownloadModpackDialog *self =
    NUVASHALAUNCHER_DOWNLOAD_MODPACK_DIALOG (user_data);

  if (self->selected_projects == NULL ||
      g_hash_table_size (self->selected_projects) == 0)
    return;

  GPtrArray *projects = g_ptr_array_new_with_free_func (
    (GDestroyNotify) nuvashalauncher_modrinth_project_free);

  GHashTableIter iter;
  gpointer key, value;
  g_hash_table_iter_init (&iter, self->selected_projects);
  while (g_hash_table_iter_next (&iter, &key, &value))
    g_ptr_array_add (projects, nuvashalauncher_modrinth_project_copy (value));

  modpack_dialog_install_batch (self, projects);
}

/* State retained while loading one row icon. */
/* Kicks off one row's icon and remembers the url on the widget, so a
 * failed decode can name it in the log. */
/* The rows of a page of results. @append is FALSE for a new search, which
 * starts the list over, and TRUE for the next page, which is added to what
 * is already there. */
/* The description as one run of words: a row caps its subtitle at two
 * lines by wrapping, and an explicit blank line in the text would slip a
 * third one past that. Same folding the content rows do. */
static char *
one_line (const char *text)
{
  g_autoptr (GString) out = g_string_new (NULL);
  gboolean space = FALSE;

  if (text == NULL)
    return g_strdup ("");

  for (const char *p = text; *p != '\0'; p++)
    {
      if (g_ascii_isspace (*p))
        {
          space = TRUE;
          continue;
        }

      if (space && out->len > 0)
        g_string_append_c (out, ' ');

      space = FALSE;
      g_string_append_c (out, *p);
    }

  return g_string_free (g_steal_pointer (&out), FALSE);
}

static void
results_arrived (NuvashaLauncherDownloadModpackDialog *self, NuvashaLauncherModrinthResults *results,
                 gboolean append)
{
  guint shown = 0;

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
          g_ptr_array_add (batch, modpack_project_row_item_new (stored, selected));
          shown++;
        }

      if (batch->len > 0)
        g_list_store_splice (self->results_store,
                             g_list_model_get_n_items (G_LIST_MODEL (self->results_store)),
                             0, batch->pdata, batch->len);
    }

  self->offset += shown;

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
  search->sort = g_strdup (self->sort != NULL ? self->sort :
                           (query == NULL || *query == '\0' ? "downloads" : "relevance"));
  search->offset = self->offset;
  search->limit = RESULTS_PER_PAGE;
  url = nuvashalauncher_modrinth_search_url (search);

  /* The callback holds a reference, so closing the dialog while a search
   * is in flight finalizes it, and a callback that then reads self would
   * be reading freed memory. */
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
  } SearchAsk;
  SearchAsk *ask = user_data;
  NuvashaLauncherDownloadModpackDialog *self = ask->dialog;
  g_autoptr (GError) error = NULL;
  g_autoptr (JsonParser) parser = NULL;
  g_autoptr (NuvashaLauncherModrinthResults) results = NULL;

  parser = nuvashalauncher_download_json_finish (result, &error);

  if (ask->generation != self->search_generation)
    {
      g_object_unref (self);
      g_free (ask);
      return;
    }

  if (parser == NULL)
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
              adw_status_page_set_child (self->error_status, NULL);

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
          adw_status_page_set_child (self->error_status, NULL);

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

  self->results_store = g_list_store_new (modpack_project_row_item_get_type ());
  {
    g_autoptr (GtkNoSelection) selection =
      gtk_no_selection_new (G_LIST_MODEL (g_object_ref (self->results_store)));
    g_autoptr (GtkListItemFactory) factory = gtk_signal_list_item_factory_new ();

    g_signal_connect_object (factory, "setup", G_CALLBACK (modpack_factory_setup), self, 0);
    g_signal_connect_object (factory, "bind", G_CALLBACK (modpack_factory_bind), self, 0);
    g_signal_connect_object (factory, "unbind", G_CALLBACK (modpack_factory_unbind), self, 0);

    self->results_list_view = GTK_LIST_VIEW (
      gtk_list_view_new (GTK_SELECTION_MODEL (g_steal_pointer (&selection)),
                         g_steal_pointer (&factory)));
    gtk_widget_add_css_class (GTK_WIDGET (self->results_list_view),
                              "nuvashalauncher-virtual-list");
  }

  /* The list starts where the search row above it ends: its first row is
     not rounded at the top, so the two read as one piece. */

  self->search_entry = GTK_ENTRY (gtk_builder_get_object (
    toolbar_builder, "search-entry"));
  g_signal_connect_object (self->search_entry, "changed",
                           G_CALLBACK (on_search_changed), self, 0);

  self->filter_versions = g_ptr_array_new_with_free_func (g_free);
  self->filter_loaders = g_ptr_array_new_with_free_func (g_free);
  self->sort = NULL;
  {
    GtkBox *toolbar = GTK_BOX (gtk_widget_get_parent (GTK_WIDGET (self->search_entry)));
    GtkPopover *popover = GTK_POPOVER (gtk_popover_new ());
    GtkBox *filters = GTK_BOX (gtk_box_new (GTK_ORIENTATION_VERTICAL, 6));
    GtkStringList *version_model = gtk_string_list_new ((const char *[]) {
      _("All versions"), NULL });
    GtkDropDown *version_dropdown = GTK_DROP_DOWN (
      gtk_drop_down_new (G_LIST_MODEL (version_model), NULL));
    GtkStringList *loader_model = gtk_string_list_new ((const char *[]) {
      _("Any modloader"), "Fabric", "Forge", "NeoForge", "Quilt", NULL });
    GtkDropDown *loader_dropdown = GTK_DROP_DOWN (
      gtk_drop_down_new (G_LIST_MODEL (loader_model), NULL));
    GtkStringList *sort_model = gtk_string_list_new ((const char *[]) {
      _("Downloads"), _("Relevance"), _("Newest"), _("Recently updated"),
      _("Followers"), NULL });
    GtkDropDown *sort = GTK_DROP_DOWN (gtk_drop_down_new (G_LIST_MODEL (sort_model), NULL));

    gtk_widget_set_hexpand (GTK_WIDGET (version_dropdown), TRUE);
    gtk_widget_set_hexpand (GTK_WIDGET (loader_dropdown), TRUE);
    gtk_drop_down_set_enable_search (version_dropdown, TRUE);
    gtk_widget_set_margin_start (GTK_WIDGET (filters), 8);
    gtk_widget_set_margin_end (GTK_WIDGET (filters), 8);
    gtk_widget_set_margin_top (GTK_WIDGET (filters), 8);
    gtk_widget_set_margin_bottom (GTK_WIDGET (filters), 8);
    gtk_box_append (filters, GTK_WIDGET (version_dropdown));
    gtk_box_append (filters, GTK_WIDGET (loader_dropdown));
    gtk_box_append (filters, GTK_WIDGET (sort));
    nuvashalauncher_filter_entry_set_popover (
      NUVASHALAUNCHER_FILTER_ENTRY (self->search_entry), popover, _("Filter modpacks"));
    gtk_popover_set_child (popover, GTK_WIDGET (filters));
    g_signal_connect (loader_dropdown, "notify::selected",
                      G_CALLBACK (on_modpack_loader_changed), self);
    g_signal_connect (sort, "notify::selected", G_CALLBACK (on_modpack_sort_changed), self);
    gtk_widget_set_hexpand (GTK_WIDGET (toolbar), TRUE);
    self->filter_popover = popover;
    self->filter_version_model = version_model;
    self->filter_version_dropdown = version_dropdown;
    g_signal_connect (version_dropdown, "notify::selected",
                      G_CALLBACK (on_modpack_version_changed), self);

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

  g_signal_connect_swapped (retry_button, "clicked",
                            G_CALLBACK (on_retry_page), self);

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
  gtk_box_append (GTK_BOX (box), GTK_WIDGET (self->results_stack));

  /* The list asks for the next page when it is scrolled to its end.
     GTK4 has no edge-reached signal, so the adjustment is watched. */
  {
    GtkAdjustment *adjustment =
      gtk_scrolled_window_get_vadjustment (GTK_SCROLLED_WINDOW (scroller));

    g_signal_connect_object (adjustment, "value-changed",
                             G_CALLBACK (on_scroll_changed), self, 0);
  }

  gtk_widget_set_vexpand (GTK_WIDGET (box), TRUE);
  gtk_box_append (GTK_BOX (root), GTK_WIDGET (box));

  {
    GtkActionBar *selection_bar = GTK_ACTION_BAR (gtk_action_bar_new ());
    GtkLabel *selection_label = GTK_LABEL (gtk_label_new (NULL));
    GtkButton *selection_button = GTK_BUTTON (gtk_button_new_with_label (_("Install")));

    gtk_widget_set_halign (GTK_WIDGET (selection_label), GTK_ALIGN_START);
    gtk_label_set_wrap (selection_label, TRUE);
    gtk_widget_set_margin_start (GTK_WIDGET (selection_label), 6);

    gtk_widget_add_css_class (GTK_WIDGET (selection_button), "suggested-action");
    gtk_widget_add_css_class (GTK_WIDGET (selection_button), "pill");
    gtk_widget_set_margin_end (GTK_WIDGET (selection_button), 6);

    gtk_action_bar_pack_start (selection_bar, GTK_WIDGET (selection_label));
    gtk_action_bar_pack_end (selection_bar, GTK_WIDGET (selection_button));
    gtk_action_bar_set_revealed (selection_bar, FALSE);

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
    run_search (self, FALSE);
}
