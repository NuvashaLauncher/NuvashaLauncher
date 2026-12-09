/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "modrinth-browser-ui.h"
#include "icons.h"
#include "util/i18n.h"

struct _NuvashaLauncherModrinthRowItem
{
  GObject parent_instance;
  NuvashaLauncherModrinthProject *project; /* borrowed from results array */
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
nuvashalauncher_modrinth_row_item_class_init (NuvashaLauncherModrinthRowItemClass *klass)
{
  row_item_signals[ROW_ITEM_SIGNAL_CHANGED] =
    g_signal_new ("changed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0,
                  NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void
nuvashalauncher_modrinth_row_item_init (NuvashaLauncherModrinthRowItem *self G_GNUC_UNUSED)
{
}

NuvashaLauncherModrinthRowItem *
nuvashalauncher_modrinth_row_item_new (NuvashaLauncherModrinthProject *project,
                                       gboolean                        selected)
{
  NuvashaLauncherModrinthRowItem *item =
    g_object_new (NUVASHALAUNCHER_TYPE_MODRINTH_ROW_ITEM, NULL);

  item->project = project;
  item->selected = selected;
  return item;
}

NuvashaLauncherModrinthProject *
nuvashalauncher_modrinth_row_item_get_project (NuvashaLauncherModrinthRowItem *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_MODRINTH_ROW_ITEM (self), NULL);
  return self->project;
}

gboolean
nuvashalauncher_modrinth_row_item_get_selected (NuvashaLauncherModrinthRowItem *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_MODRINTH_ROW_ITEM (self), FALSE);
  return self->selected;
}

void
nuvashalauncher_modrinth_row_item_set_selected (NuvashaLauncherModrinthRowItem *self,
                                                gboolean                        selected)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_MODRINTH_ROW_ITEM (self));

  if (self->selected == selected)
    return;
  self->selected = selected;
  g_signal_emit (self, row_item_signals[ROW_ITEM_SIGNAL_CHANGED], 0);
}

char *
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
                                        NuvashaLauncherModrinthProject  *project,
                                        gboolean                         selected)
{
  g_return_if_fail (selected_projects != NULL);

  if (project == NULL || project->project_id == NULL)
    return;

  if (*selected_projects == NULL)
    *selected_projects =
      g_hash_table_new_full (g_str_hash, g_str_equal, g_free,
                             (GDestroyNotify) nuvashalauncher_modrinth_project_free);

  if (selected)
    {
      if (!g_hash_table_contains (*selected_projects, project->project_id))
        g_hash_table_insert (*selected_projects,
                             g_strdup (project->project_id),
                             nuvashalauncher_modrinth_project_copy (project));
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
    (GDestroyNotify) nuvashalauncher_modrinth_project_free);
  GHashTableIter iter;
  gpointer key, value;

  g_hash_table_iter_init (&iter, selected_projects);
  while (g_hash_table_iter_next (&iter, &key, &value))
    g_ptr_array_add (projects, nuvashalauncher_modrinth_project_copy (value));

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
  GtkButton *versions_btn;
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
  g_autofree char *line = nuvashalauncher_modrinth_format_one_line (item->project->description);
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
modrinth_factory_unbind (GtkSignalListItemFactory *factory G_GNUC_UNUSED,
                         GtkListItem              *list_item,
                         gpointer                  user_data G_GNUC_UNUSED)
{
  ModrinthRowWidgets *rw =
    g_object_get_data (G_OBJECT (list_item), "nuvashalauncher-modrinth-rw");

  if (rw == NULL)
    return;

  g_cancellable_cancel (rw->icon_cancellable);
  g_clear_object (&rw->icon_cancellable);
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
