/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "config.h"
#include "modrinth-browser-ui.h"
#include "modrinth-project.h"
#include "icons.h"
#include "curseforge/curseforge.h"
#include "ui-feedback.h"
#include "util/i18n.h"

#define VERSION_PICKER_BATCH_SIZE 25

void
nuvashalauncher_browser_set_filter (GPtrArray *values, const char *value, gboolean active)
{
  guint index;
  gboolean present = g_ptr_array_find_with_equal_func (values, value, g_str_equal, &index);
  if (active && !present)
    g_ptr_array_add (values, g_strdup (value));
  else if (!active && present)
    g_ptr_array_remove_index (values, index);
}

/* Keep translated labels independent of the provider sort keys. */
GtkDropDown *
nuvashalauncher_browser_sort_new (gboolean automatic, const char *current)
{
  static const struct { const char *label; const char *key; } options[] = {
    { N_("Automatic"), NULL },
    { N_("Downloads"), "downloads" },
    { N_("Relevance"), "relevance" },
    { N_("Newest"), "newest" },
    { N_("Recently updated"), "updated" },
    { N_("Followers"), "follows" },
  };
  GtkStringList *model = gtk_string_list_new (NULL);
  guint selected = 0;
  guint start = automatic ? 0 : 1;
  for (guint i = start; i < G_N_ELEMENTS (options); i++)
    {
      gtk_string_list_append (model, _(options[i].label));
      g_autoptr (GObject) item = g_list_model_get_item (G_LIST_MODEL (model), i - start);
      g_object_set_data (item, "catalog-sort", (gpointer) options[i].key);
      if (g_strcmp0 (current, options[i].key) == 0)
        selected = i - start;
    }
  GtkDropDown *drop = GTK_DROP_DOWN (gtk_drop_down_new (G_LIST_MODEL (model), NULL));
  gtk_drop_down_set_selected (drop, selected);
  gtk_widget_set_hexpand (GTK_WIDGET (drop), TRUE);
  gtk_accessible_update_property (GTK_ACCESSIBLE (drop), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Sort by"), -1);
  return drop;
}

const char *
nuvashalauncher_browser_sort_value (GtkDropDown *drop)
{
  GObject *item = gtk_drop_down_get_selected_item (drop);
  return item ? g_object_get_data (item, "catalog-sort") : NULL;
}

#define CATEGORY_KEY "nuvashalauncher-category"

void
nuvashalauncher_browser_append_heading (GtkBox *box, const char *text)
{
  GtkWidget *heading = gtk_label_new (text);
  gtk_label_set_xalign (GTK_LABEL (heading), 0.0);
  gtk_widget_add_css_class (heading, "caption");
  gtk_widget_add_css_class (heading, "dim-label");
  gtk_widget_set_margin_top (heading, 6);
  gtk_widget_set_margin_start (heading, 6);
  gtk_box_append (box, heading);
}

void
nuvashalauncher_browser_append_categories (GtkBox *box, GPtrArray *categories,
                                          gboolean curseforge, GCallback toggled, gpointer owner)
{
  const char *current = NULL;
  if (curseforge && categories->len > 0)
    nuvashalauncher_browser_append_heading (box, _("Categories"));

  for (guint i = 0; i < categories->len; i++)
    {
      g_autofree char *label = NULL;
      char *id;
      if (curseforge)
        {
          NuvashaLauncherCurseforgeCategory *cat = g_ptr_array_index (categories, i);
          label = g_strdup (cat->name);
          id = g_strdup_printf ("%u", cat->id);
        }
      else
        {
          NuvashaLauncherModrinthCategory *cat = g_ptr_array_index (categories, i);
          if (i == 0 || g_strcmp0 (current, cat->header) != 0)
            {
              g_autofree char *heading = cat->header != NULL
                ? nuvashalauncher_modrinth_category_label (cat->header) : g_strdup (_("Other"));
              nuvashalauncher_browser_append_heading (box, heading);
              current = cat->header;
            }
          label = nuvashalauncher_modrinth_category_label (cat->name);
          id = g_strdup (cat->name);
        }

      GtkWidget *button = gtk_check_button_new_with_label (label);
      gtk_widget_add_css_class (button, "flat");
      gtk_widget_set_hexpand (button, TRUE);
      gtk_widget_set_halign (button, GTK_ALIGN_FILL);
      g_object_set_data_full (G_OBJECT (button), CATEGORY_KEY, id, g_free);
      g_signal_connect_object (button, "toggled", toggled, owner, 0);
      gtk_box_append (box, button);
    }
}

gboolean
nuvashalauncher_browser_toggle_category (GtkCheckButton *button, GPtrArray *values)
{
  const char *category = g_object_get_data (G_OBJECT (button), CATEGORY_KEY);
  if (category == NULL || values == NULL)
    return FALSE;
  nuvashalauncher_browser_set_filter (values, category, gtk_check_button_get_active (button));
  return TRUE;
}

void
nuvashalauncher_modrinth_add_version_badge (AdwActionRow *row, const char *type)
{
  const char *letter;
  const char *name;
  const char *color;

  if (g_strcmp0 (type, "release") == 0)
    {
      letter = "R";
      name = "Release";
      color = "success";
    }
  else if (g_strcmp0 (type, "beta") == 0)
    {
      letter = "B";
      name = "Beta";
      color = "warning";
    }
  else if (g_strcmp0 (type, "alpha") == 0)
    {
      letter = "A";
      name = "Alpha";
      color = "error";
    }
  else
    return;

  GtkWidget *badge = gtk_label_new (letter);
  gtk_widget_set_halign (badge, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (badge, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (badge, "nuvashalauncher-version-badge");
  gtk_widget_add_css_class (badge, color);
  gtk_widget_add_css_class (badge, "heading");
  gtk_widget_set_tooltip_text (badge, name);
  gtk_accessible_update_property (GTK_ACCESSIBLE (badge),
                                  GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
  adw_action_row_add_prefix (row, badge);
}

struct _NuvashaLauncherModrinthRowItem
{
  GObject parent_instance;
  NuvashaLauncherCatalogProject *project; /* owned copy */
  char *one_line_description;
  gboolean selected;
};

enum {
  ROW_ITEM_SIGNAL_CHANGED,
  ROW_ITEM_N_SIGNALS
};

static guint row_item_signals[ROW_ITEM_N_SIGNALS];

G_DEFINE_FINAL_TYPE (NuvashaLauncherModrinthRowItem,
                     nuvashalauncher_modrinth_row_item,
                     G_TYPE_OBJECT)

static void
nuvashalauncher_modrinth_row_item_finalize (GObject *object)
{
  NuvashaLauncherModrinthRowItem *self = NUVASHALAUNCHER_MODRINTH_ROW_ITEM (object);

  g_clear_pointer (&self->project, nuvashalauncher_catalog_project_free);
  g_clear_pointer (&self->one_line_description, g_free);
  G_OBJECT_CLASS (nuvashalauncher_modrinth_row_item_parent_class)->finalize (object);
}

static void
nuvashalauncher_modrinth_row_item_class_init (NuvashaLauncherModrinthRowItemClass *klass)
{
  G_OBJECT_CLASS (klass)->finalize = nuvashalauncher_modrinth_row_item_finalize;

  row_item_signals[ROW_ITEM_SIGNAL_CHANGED] =
    g_signal_new ("changed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0,
                  NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void
nuvashalauncher_modrinth_row_item_init (NuvashaLauncherModrinthRowItem *self G_GNUC_UNUSED)
{
}

NuvashaLauncherModrinthRowItem *
nuvashalauncher_modrinth_row_item_new (NuvashaLauncherCatalogProject *project,
                                       gboolean                        selected)
{
  NuvashaLauncherModrinthRowItem *item =
    g_object_new (NUVASHALAUNCHER_TYPE_MODRINTH_ROW_ITEM, NULL);

  item->project = nuvashalauncher_catalog_project_copy (project);
  item->selected = selected;
  return item;
}

static void
nuvashalauncher_modrinth_row_item_set_selected (NuvashaLauncherModrinthRowItem *self,
                                                gboolean                        selected)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_MODRINTH_ROW_ITEM (self));

  if (self->selected == selected)
    return;
  self->selected = selected;
  g_signal_emit (self, row_item_signals[ROW_ITEM_SIGNAL_CHANGED], 0);
}

static char *
nuvashalauncher_modrinth_format_one_line (const char *text)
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

void
nuvashalauncher_modrinth_selection_set (GHashTable                     **selected_projects,
                                        NuvashaLauncherCatalogProject  *project,
                                        gboolean                         selected)
{
  g_return_if_fail (selected_projects != NULL);

  if (project == NULL || project->project_id == NULL)
    return;

  if (*selected_projects == NULL)
    *selected_projects =
      g_hash_table_new_full (g_str_hash, g_str_equal, g_free,
                             (GDestroyNotify) nuvashalauncher_catalog_project_free);

  if (selected)
    {
      if (!g_hash_table_contains (*selected_projects, project->project_id))
        g_hash_table_insert (*selected_projects,
                             g_strdup (project->project_id),
                             nuvashalauncher_catalog_project_copy (project));
    }
  else
    {
      g_hash_table_remove (*selected_projects, project->project_id);
    }
}

void
nuvashalauncher_modrinth_selection_clear (GHashTable *selected_projects,
                                          GListStore *store)
{
  if (selected_projects != NULL)
    g_hash_table_remove_all (selected_projects);

  if (store != NULL)
    {
      guint n = g_list_model_get_n_items (G_LIST_MODEL (store));
      for (guint i = 0; i < n; i++)
        {
          g_autoptr (NuvashaLauncherModrinthRowItem) item =
            g_list_model_get_item (G_LIST_MODEL (store), i);
          if (item != NULL)
            nuvashalauncher_modrinth_row_item_set_selected (item, FALSE);
        }
    }
}

GPtrArray *
nuvashalauncher_modrinth_selection_collect (GHashTable *selected_projects)
{
  if (selected_projects == NULL || g_hash_table_size (selected_projects) == 0)
    return NULL;

  GPtrArray *projects = g_ptr_array_new_with_free_func (
    (GDestroyNotify) nuvashalauncher_catalog_project_free);
  GHashTableIter iter;
  gpointer key, value;

  g_hash_table_iter_init (&iter, selected_projects);
  while (g_hash_table_iter_next (&iter, &key, &value))
    g_ptr_array_add (projects, nuvashalauncher_catalog_project_copy (value));

  return projects;
}

typedef struct
{
  GWeakRef owner_ref;
  int clamp_max_width;
  NuvashaLauncherModrinthRowToggleFunc on_toggle;
  NuvashaLauncherModrinthRowVersionsFunc on_versions;
} ModrinthFactoryConfig;

static void
modrinth_factory_config_free (gpointer data)
{
  ModrinthFactoryConfig *cfg = data;

  if (cfg == NULL)
    return;
  g_weak_ref_clear (&cfg->owner_ref);
  g_free (cfg);
}

typedef struct
{
  ModrinthFactoryConfig *config; /* owned by factory */
  GtkWidget *icon;
  GtkLabel *title;
  GtkLabel *subtitle;
  GtkCheckButton *check;
  NuvashaLauncherModrinthRowItem *item;
  gulong changed_handler;
  gulong check_handler;
  GCancellable *icon_cancellable;
} ModrinthRowWidgets;

static void
modrinth_row_widgets_free (gpointer data)
{
  ModrinthRowWidgets *rw = data;

  if (rw == NULL)
    return;
  nuvashalauncher_icon_cancel_load (&rw->icon_cancellable);
  g_clear_signal_handler (&rw->changed_handler, rw->item);
  g_clear_object (&rw->item);
  g_free (rw);
}

static void
on_row_check_toggled (GtkCheckButton *check, gpointer user_data)
{
  ModrinthRowWidgets *rw = user_data;
  g_autoptr (GObject) owner = g_weak_ref_get (&rw->config->owner_ref);

  if (owner == NULL || rw->item == NULL || rw->item->project == NULL)
    return;

  gboolean active = gtk_check_button_get_active (check);
  rw->item->selected = active;
  if (rw->config->on_toggle != NULL)
    rw->config->on_toggle (rw->item->project, active, owner);
}

static void
on_row_card_released (GtkGestureClick *gesture G_GNUC_UNUSED,
                      int n_press G_GNUC_UNUSED,
                      double x G_GNUC_UNUSED, double y G_GNUC_UNUSED,
                      gpointer user_data)
{
  ModrinthRowWidgets *rw = user_data;

  if (rw->check != NULL)
    gtk_check_button_set_active (rw->check, !gtk_check_button_get_active (rw->check));
}

static void
on_row_versions_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  ModrinthRowWidgets *rw = user_data;
  g_autoptr (GObject) owner = g_weak_ref_get (&rw->config->owner_ref);

  if (owner != NULL && rw->item != NULL && rw->item->project != NULL &&
      rw->config->on_versions != NULL)
    rw->config->on_versions (rw->item->project, owner);
}

static void
on_row_details_clicked (GtkButton *button, gpointer user_data)
{
  ModrinthRowWidgets *rw = user_data;

  if (rw->item != NULL && rw->item->project != NULL)
    nuvashalauncher_modrinth_project_present (GTK_WIDGET (button), rw->item->project);
}

static void
on_row_item_changed (NuvashaLauncherModrinthRowItem *item, gpointer user_data)
{
  ModrinthRowWidgets *rw = user_data;

  if (rw->check != NULL)
    {
      g_signal_handler_block (rw->check, rw->check_handler);
      gtk_check_button_set_active (rw->check, item->selected);
      g_signal_handler_unblock (rw->check, rw->check_handler);
    }
}

static void
modrinth_factory_setup (GtkSignalListItemFactory *factory G_GNUC_UNUSED,
                        GtkListItem              *list_item,
                        gpointer                  user_data)
{
  ModrinthFactoryConfig *cfg = user_data;
  ModrinthRowWidgets *rw = g_new0 (ModrinthRowWidgets, 1);

  rw->config = cfg;

  g_autoptr (GtkBuilder) builder =
    gtk_builder_new_from_resource (NUVASHALAUNCHER_RESOURCE_PATH "/ui/catalog-row.ui");
  GtkBox *card = GTK_BOX (gtk_builder_get_object (builder, "card"));
  GtkWidget *labels = GTK_WIDGET (gtk_builder_get_object (builder, "labels"));

  rw->icon = nuvashalauncher_icon_widget_new_pack_placeholder ();
  gtk_widget_set_valign (rw->icon, GTK_ALIGN_CENTER);
  gtk_box_prepend (card, rw->icon);

  rw->title = GTK_LABEL (gtk_builder_get_object (builder, "title"));
  rw->subtitle = GTK_LABEL (gtk_builder_get_object (builder, "subtitle"));
  rw->check = GTK_CHECK_BUTTON (gtk_builder_get_object (builder, "check"));
  rw->check_handler = g_signal_connect (rw->check, "toggled",
                                        G_CALLBACK (on_row_check_toggled), rw);

  GtkButton *versions_btn = GTK_BUTTON (gtk_builder_get_object (builder, "versions_btn"));
  g_signal_connect (versions_btn, "clicked",
                    G_CALLBACK (on_row_versions_clicked), rw);

  GtkWidget *details = GTK_WIDGET (gtk_builder_get_object (builder, "details_btn"));
  g_signal_connect (details, "clicked", G_CALLBACK (on_row_details_clicked), rw);

  GtkGesture *click = gtk_gesture_click_new ();
  g_signal_connect (click, "released", G_CALLBACK (on_row_card_released), rw);
  gtk_widget_add_controller (labels, GTK_EVENT_CONTROLLER (click));

  if (cfg->clamp_max_width > 0)
    {
      AdwClamp *clamp = ADW_CLAMP (adw_clamp_new ());
      adw_clamp_set_maximum_size (clamp, cfg->clamp_max_width);
      gtk_widget_set_hexpand (GTK_WIDGET (clamp), TRUE);
      adw_clamp_set_child (clamp, GTK_WIDGET (card));
      gtk_list_item_set_child (list_item, GTK_WIDGET (clamp));
    }
  else
    {
      gtk_list_item_set_child (list_item, GTK_WIDGET (card));
    }

  gtk_list_item_set_activatable (list_item, FALSE);
  g_object_set_data_full (G_OBJECT (list_item), "nuvashalauncher-modrinth-rw",
                          rw, modrinth_row_widgets_free);
}

static void
modrinth_factory_bind (GtkSignalListItemFactory *factory G_GNUC_UNUSED,
                       GtkListItem              *list_item,
                       gpointer                  user_data G_GNUC_UNUSED)
{
  ModrinthRowWidgets *rw =
    g_object_get_data (G_OBJECT (list_item), "nuvashalauncher-modrinth-rw");
  NuvashaLauncherModrinthRowItem *item = gtk_list_item_get_item (list_item);

  if (rw == NULL || item == NULL || item->project == NULL)
    return;

  rw->item = g_object_ref (item);
  rw->changed_handler = g_signal_connect (item, "changed",
                                          G_CALLBACK (on_row_item_changed), rw);

  gtk_label_set_text (rw->title, item->project->title != NULL ? item->project->title : "");
  if (item->one_line_description == NULL)
    item->one_line_description =
      nuvashalauncher_modrinth_format_one_line (item->project->description);
  gtk_label_set_text (rw->subtitle,
                      item->one_line_description != NULL ? item->one_line_description : "");

  g_signal_handler_block (rw->check, rw->check_handler);
  gtk_check_button_set_active (rw->check, item->selected);
  g_signal_handler_unblock (rw->check, rw->check_handler);

  nuvashalauncher_icon_cancel_load (&rw->icon_cancellable);
  rw->icon_cancellable = g_cancellable_new ();
  nuvashalauncher_icon_widget_bind_url (rw->icon, item->project->icon_url,
                                        rw->icon_cancellable);
}

static void
modrinth_factory_unbind (GtkSignalListItemFactory *factory G_GNUC_UNUSED,
                         GtkListItem              *list_item,
                         gpointer                  user_data G_GNUC_UNUSED)
{
  ModrinthRowWidgets *rw =
    g_object_get_data (G_OBJECT (list_item), "nuvashalauncher-modrinth-rw");

  if (rw == NULL)
    return;

  nuvashalauncher_icon_cancel_load (&rw->icon_cancellable);
  nuvashalauncher_icon_widget_clear (rw->icon);
  g_clear_signal_handler (&rw->changed_handler, rw->item);
  g_clear_object (&rw->item);
}

GtkListView *
nuvashalauncher_modrinth_list_view_new (GListStore                             *store,
                                        int                                     clamp_max_width,
                                        NuvashaLauncherModrinthRowToggleFunc    on_toggle,
                                        NuvashaLauncherModrinthRowVersionsFunc  on_versions,
                                        GObject                                *owner)
{
  g_return_val_if_fail (G_IS_LIST_STORE (store), NULL);
  g_return_val_if_fail (G_IS_OBJECT (owner), NULL);

  g_autoptr (GtkNoSelection) selection =
    gtk_no_selection_new (G_LIST_MODEL (g_object_ref (store)));
  g_autoptr (GtkListItemFactory) factory = gtk_signal_list_item_factory_new ();
  ModrinthFactoryConfig *cfg = g_new0 (ModrinthFactoryConfig, 1);

  g_weak_ref_init (&cfg->owner_ref, owner);
  cfg->clamp_max_width = clamp_max_width;
  cfg->on_toggle = on_toggle;
  cfg->on_versions = on_versions;
  g_object_set_data_full (G_OBJECT (factory), "nuvashalauncher-modrinth-factory-cfg",
                          cfg, modrinth_factory_config_free);

  g_signal_connect (factory, "setup", G_CALLBACK (modrinth_factory_setup), cfg);
  g_signal_connect (factory, "bind", G_CALLBACK (modrinth_factory_bind), NULL);
  g_signal_connect (factory, "unbind", G_CALLBACK (modrinth_factory_unbind), NULL);

  GtkListView *list_view = GTK_LIST_VIEW (
    gtk_list_view_new (GTK_SELECTION_MODEL (g_steal_pointer (&selection)),
                       g_steal_pointer (&factory)));
  gtk_widget_add_css_class (GTK_WIDGET (list_view), "nuvashalauncher-virtual-list");
  return list_view;
}

typedef struct {
  GWeakRef parent_ref;
  AdwDialog **active_slot;
  GCancellable *cancellable;
} VersionPickerCloseData;

static void
version_picker_close_data_free (gpointer data, GClosure *closure G_GNUC_UNUSED)
{
  VersionPickerCloseData *close_data = data;

  if (close_data == NULL)
    return;
  g_weak_ref_clear (&close_data->parent_ref);
  g_clear_object (&close_data->cancellable);
  g_free (close_data);
}

static void
on_version_picker_closed (AdwDialog *dialog, gpointer user_data)
{
  VersionPickerCloseData *close_data = user_data;
  g_autoptr (GObject) parent = g_weak_ref_get (&close_data->parent_ref);

  if (close_data->cancellable != NULL)
    g_cancellable_cancel (close_data->cancellable);

  if (parent != NULL && close_data->active_slot != NULL &&
      *close_data->active_slot == dialog)
    *close_data->active_slot = NULL;
}

char *
nuvashalauncher_modrinth_modpack_version_title (const NuvashaLauncherCatalogVersion *version)
{
  const char *name = version->version_number != NULL ? version->version_number : version->name;
  const char *game = version->game_versions != NULL && version->game_versions->len > 0
    ? g_ptr_array_index (version->game_versions, 0) : "?";
  if (version->loaders != NULL && version->loaders->len > 0)
    return g_strdup_printf ("%s · %s · %s", name, game,
                            (const char *) g_ptr_array_index (version->loaders, 0));
  return g_strdup_printf ("%s · %s", name, game);
}

static GtkWidget *
version_picker_header (AdwDialog *dialog)
{
  GtkWidget *header = adw_header_bar_new ();
  g_autofree char *text = nuvashalauncher_ui_shorten_label (adw_dialog_get_title (dialog), 36);
  GtkWidget *title = gtk_label_new (text);

  gtk_widget_add_css_class (title, "title");
  gtk_label_set_ellipsize (GTK_LABEL (title), PANGO_ELLIPSIZE_END);
  gtk_label_set_max_width_chars (GTK_LABEL (title), 36);
  gtk_widget_set_tooltip_text (title, adw_dialog_get_title (dialog));
  adw_header_bar_set_title_widget (ADW_HEADER_BAR (header), title);
  return header;
}

AdwDialog *
nuvashalauncher_modrinth_version_picker_open (GtkWidget    *parent,
                                              const char   *title,
                                              GCancellable *cancellable,
                                              AdwDialog   **active_slot)
{
  g_return_val_if_fail (GTK_IS_WIDGET (parent), NULL);

  if (active_slot != NULL && *active_slot != NULL)
    return NULL;

  AdwDialog *dialog = adw_dialog_new ();
  adw_dialog_set_title (dialog, title != NULL ? title : _("Versions"));
  adw_dialog_set_content_width (dialog, 420);
  adw_dialog_set_content_height (dialog, 440);

  AdwToolbarView *toolbar = ADW_TOOLBAR_VIEW (adw_toolbar_view_new ());
  adw_toolbar_view_add_top_bar (toolbar, version_picker_header (dialog));
  adw_toolbar_view_set_content (toolbar, nuvashalauncher_ui_loading_child ());
  adw_dialog_set_child (dialog, GTK_WIDGET (toolbar));

  if (active_slot != NULL)
    *active_slot = dialog;

  VersionPickerCloseData *close_data = g_new0 (VersionPickerCloseData, 1);
  g_weak_ref_init (&close_data->parent_ref, parent);
  close_data->active_slot = active_slot;
  if (cancellable != NULL)
    close_data->cancellable = g_object_ref (cancellable);

  g_signal_connect_data (dialog, "closed",
                         G_CALLBACK (on_version_picker_closed),
                         close_data, version_picker_close_data_free, 0);

  adw_dialog_present (dialog, parent);
  return dialog;
}

void
nuvashalauncher_modrinth_version_picker_show_empty (AdwDialog  *dialog,
                                                    const char *icon_name,
                                                    const char *title)
{
  g_return_if_fail (ADW_IS_DIALOG (dialog));

  AdwStatusPage *status = ADW_STATUS_PAGE (adw_status_page_new ());
  if (icon_name != NULL)
    adw_status_page_set_icon_name (status, icon_name);
  if (title != NULL)
    adw_status_page_set_title (status, title);

  AdwToolbarView *toolbar = ADW_TOOLBAR_VIEW (adw_toolbar_view_new ());
  adw_toolbar_view_add_top_bar (toolbar, version_picker_header (dialog));
  adw_toolbar_view_set_content (toolbar, GTK_WIDGET (status));
  adw_dialog_set_child (dialog, GTK_WIDGET (toolbar));
}

GtkScrolledWindow *
nuvashalauncher_modrinth_version_picker_set_list (AdwDialog *dialog, GtkListBox *list)
{
  AdwToolbarView *toolbar = ADW_TOOLBAR_VIEW (adw_dialog_get_child (dialog));
  GtkWidget *rows = GTK_WIDGET (list);
  gtk_list_box_set_selection_mode (list, GTK_SELECTION_SINGLE);
  gtk_widget_add_css_class (rows, "boxed-list");
  gtk_widget_set_margin_top (rows, 12);
  gtk_widget_set_margin_bottom (rows, 12);
  gtk_widget_set_margin_start (rows, 12);
  gtk_widget_set_margin_end (rows, 12);

  GtkScrolledWindow *scroll = GTK_SCROLLED_WINDOW (gtk_scrolled_window_new ());
  gtk_scrolled_window_set_policy (scroll, GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_child (scroll, rows);
  adw_toolbar_view_set_content (toolbar, GTK_WIDGET (scroll));
  return scroll;
}

typedef struct {
  GPtrArray *versions;
  GHashTable *installed;
  guint loaded;
  gboolean working;
  gboolean updates_existing;
  gboolean appending;
  GtkListBox *list;
  GtkButton *button;
  NuvashaLauncherModrinthVersionRowFunc build_row;
  NuvashaLauncherModrinthVersionInstallFunc install;
  gpointer user_data;
  GDestroyNotify destroy_data;
} VersionPickerState;

static VersionPickerState *
version_picker_state (AdwDialog *dialog)
{
  return g_object_get_data (G_OBJECT (dialog), "nuvashalauncher-version-picker-state");
}

static void
version_picker_state_free (gpointer data)
{
  VersionPickerState *state = data;
  g_ptr_array_unref (state->versions);
  g_hash_table_unref (state->installed);
  if (state->destroy_data != NULL)
    state->destroy_data (state->user_data);
  g_free (state);
}

static NuvashaLauncherCatalogVersion *
picker_selected_version (VersionPickerState *state)
{
  GtkListBoxRow *row = gtk_list_box_get_selected_row (state->list);
  return row != NULL ? g_ptr_array_index (state->versions, gtk_list_box_row_get_index (row)) : NULL;
}

static void
picker_refresh_button (VersionPickerState *state)
{
  NuvashaLauncherCatalogVersion *version = picker_selected_version (state);
  gtk_widget_set_sensitive (GTK_WIDGET (state->list), !state->working);
  const char *label = state->updates_existing
    ? (state->working ? _("Updating…") : _("Update"))
    : (state->working ? _("Installing…") : _("Install"));
  gtk_button_set_label (state->button, label);
  gtk_widget_set_sensitive (GTK_WIDGET (state->button), !state->working && version != NULL &&
                            !g_hash_table_contains (state->installed, version->version_id));
}

static void
on_picker_row_selected (GtkListBox *list, GtkListBoxRow *row G_GNUC_UNUSED, AdwDialog *dialog)
{
  VersionPickerState *state = version_picker_state (dialog);
  if (state != NULL && !gtk_widget_in_destruction (GTK_WIDGET (list)) &&
      !gtk_widget_in_destruction (GTK_WIDGET (dialog)))
    picker_refresh_button (state);
}

static void
on_picker_install_clicked (GtkButton *button, AdwDialog *dialog)
{
  VersionPickerState *state = version_picker_state (dialog);
  if (state == NULL || state->working)
    return;

  NuvashaLauncherCatalogVersion *version = picker_selected_version (state);
  if (version != NULL && !g_hash_table_contains (state->installed, version->version_id))
    state->install (button, version, state->user_data);
}

void
nuvashalauncher_modrinth_version_picker_set_working (AdwDialog *dialog, gboolean working)
{
  VersionPickerState *state = version_picker_state (dialog);
  if (state != NULL)
    {
      state->working = working;
      picker_refresh_button (state);
    }
}

void
nuvashalauncher_modrinth_version_picker_mark_installed (AdwDialog *dialog,
                                                      const char *version_id, gboolean replace)
{
  VersionPickerState *state = version_picker_state (dialog);
  if (state == NULL)
    return;

  if (replace)
    {
      g_hash_table_remove_all (state->installed);
      state->updates_existing = TRUE;
    }
  g_hash_table_add (state->installed, g_strdup (version_id));
  for (guint i = 0; i < state->loaded; i++)
    {
      GtkListBoxRow *row = gtk_list_box_get_row_at_index (state->list, i);
      NuvashaLauncherCatalogVersion *version = g_ptr_array_index (state->versions, i);
      gboolean installed = g_hash_table_contains (state->installed, version->version_id);
      GtkWidget *manual = g_object_get_data (G_OBJECT (row), "manual-label");
      gtk_widget_set_visible (g_object_get_data (G_OBJECT (row), "installed-label"), installed);
      if (manual != NULL)
        gtk_widget_set_visible (manual, !installed);
    }
  picker_refresh_button (state);
}

static void
version_picker_append_batch (VersionPickerState *state)
{
  if (state->appending)
    return;

  state->appending = TRUE;
  guint end = MIN (state->loaded + VERSION_PICKER_BATCH_SIZE, state->versions->len);
  for (; state->loaded < end; state->loaded++)
    {
      NuvashaLauncherCatalogVersion *version = g_ptr_array_index (state->versions, state->loaded);
      GtkWidget *row = state->build_row (version);
      nuvashalauncher_ui_compact_version_row (ADW_ACTION_ROW (row));
      GtkWidget *installed = gtk_label_new (_("Installed"));
      gtk_widget_add_css_class (installed, "dim-label");
      gboolean is_installed = g_hash_table_contains (state->installed, version->version_id);
      gtk_widget_set_visible (installed, is_installed);
      adw_action_row_add_suffix (ADW_ACTION_ROW (row), installed);
      g_object_set_data (G_OBJECT (row), "installed-label", installed);
      if (version->provider == NUVASHALAUNCHER_PROVIDER_CURSEFORGE)
        {
          NuvashaLauncherCatalogFile *pf = nuvashalauncher_catalog_version_primary_file (version);
          if (pf == NULL || pf->url == NULL || pf->url[0] == '\0')
            {
              GtkWidget *manual = gtk_label_new (_("Manual download"));
              gtk_widget_add_css_class (manual, "dim-label");
              gtk_widget_set_visible (manual, !is_installed);
              g_object_set_data (G_OBJECT (row), "manual-label", manual);
              adw_action_row_add_suffix (ADW_ACTION_ROW (row), manual);
            }
        }
      gtk_list_box_append (state->list, row);
    }
  state->appending = FALSE;
}

static void
on_version_picker_scroll_changed (GtkAdjustment *adjustment, AdwDialog *dialog)
{
  VersionPickerState *state = version_picker_state (dialog);
  if (state == NULL || state->loaded >= state->versions->len ||
      gtk_widget_in_destruction (GTK_WIDGET (dialog)))
    return;

  double bottom = gtk_adjustment_get_value (adjustment) + gtk_adjustment_get_page_size (adjustment);
  if (bottom >= gtk_adjustment_get_upper (adjustment) - 120.0)
    version_picker_append_batch (state);
}

void
nuvashalauncher_modrinth_version_picker_populate (
  AdwDialog *dialog, GPtrArray *versions, const char *installed_id, gboolean updates_existing,
  NuvashaLauncherModrinthVersionRowFunc build_row,
  NuvashaLauncherModrinthVersionInstallFunc install,
  gpointer user_data, GDestroyNotify destroy_data)
{
  VersionPickerState *state = g_new0 (VersionPickerState, 1);
  state->versions = g_ptr_array_ref (versions);
  state->updates_existing = updates_existing;
  state->installed = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  if (installed_id != NULL)
    g_hash_table_add (state->installed, g_strdup (installed_id));
  state->list = GTK_LIST_BOX (gtk_list_box_new ());
  state->build_row = build_row;
  state->install = install;
  state->user_data = user_data;
  state->destroy_data = destroy_data;
  version_picker_append_batch (state);

  if (adw_dialog_get_child (dialog) == NULL)
    {
      AdwToolbarView *toolbar = ADW_TOOLBAR_VIEW (adw_toolbar_view_new ());
      adw_toolbar_view_add_top_bar (toolbar, version_picker_header (dialog));
      adw_dialog_set_child (dialog, GTK_WIDGET (toolbar));
    }
  AdwToolbarView *toolbar = ADW_TOOLBAR_VIEW (adw_dialog_get_child (dialog));
  GtkScrolledWindow *scroller = nuvashalauncher_modrinth_version_picker_set_list (dialog, state->list);

  GtkWidget *footer = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_halign (footer, GTK_ALIGN_END);
  gtk_widget_set_margin_top (footer, 12);
  gtk_widget_set_margin_bottom (footer, 12);
  gtk_widget_set_margin_end (footer, 12);
  state->button = GTK_BUTTON (gtk_button_new ());
  gtk_widget_add_css_class (GTK_WIDGET (state->button), "suggested-action");
  gtk_box_append (GTK_BOX (footer), GTK_WIDGET (state->button));

  adw_toolbar_view_add_bottom_bar (toolbar, footer);

  g_object_set_data_full (G_OBJECT (dialog), "nuvashalauncher-version-picker-state",
                          state, version_picker_state_free);
  g_signal_connect_object (state->list, "row-selected", G_CALLBACK (on_picker_row_selected), dialog, 0);
  g_signal_connect_object (state->button, "clicked", G_CALLBACK (on_picker_install_clicked), dialog, 0);
  g_signal_connect_object (gtk_scrolled_window_get_vadjustment (scroller), "value-changed",
                           G_CALLBACK (on_version_picker_scroll_changed), dialog, 0);
  picker_refresh_button (state);
}
