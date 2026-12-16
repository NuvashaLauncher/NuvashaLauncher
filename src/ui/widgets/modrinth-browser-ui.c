/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "modrinth-browser-ui.h"
#include "icons.h"
#include "ui-feedback.h"
#include "util/i18n.h"

#define VERSION_PICKER_BATCH_SIZE 25

void
nuvashalauncher_modrinth_add_version_badge (AdwActionRow *row, const char *type)
{
  const char *letter;
  const char *name;
  const char *color;

  if (g_strcmp0 (type, "release") == 0)
    {
      letter = "R";
      name = _("Release");
      color = "success";
    }
  else if (g_strcmp0 (type, "beta") == 0)
    {
      letter = "B";
      name = _("Beta");
      color = "warning";
    }
  else if (g_strcmp0 (type, "alpha") == 0)
    {
      letter = "A";
      name = _("Alpha");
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
  NuvashaLauncherModrinthProject *project; /* owned copy */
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

  g_clear_pointer (&self->project, nuvashalauncher_modrinth_project_free);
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
nuvashalauncher_modrinth_row_item_new (NuvashaLauncherModrinthProject *project,
                                       gboolean                        selected)
{
  NuvashaLauncherModrinthRowItem *item =
    g_object_new (NUVASHALAUNCHER_TYPE_MODRINTH_ROW_ITEM, NULL);

  item->project = nuvashalauncher_modrinth_project_copy (project);
  item->selected = selected;
  return item;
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
  if (item->one_line_description == NULL)
    item->one_line_description =
      nuvashalauncher_modrinth_format_one_line (item->project->description);
  gtk_label_set_text (rw->subtitle,
                      item->one_line_description != NULL ? item->one_line_description : "");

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

AdwDialog *
nuvashalauncher_modrinth_version_picker_open (GtkWidget    *parent,
                                              const char   *title,
                                              int           width,
                                              int           height,
                                              GCancellable *cancellable,
                                              AdwDialog   **active_slot)
{
  g_return_val_if_fail (GTK_IS_WIDGET (parent), NULL);

  if (active_slot != NULL && *active_slot != NULL)
    return NULL;

  AdwDialog *dialog = adw_dialog_new ();
  adw_dialog_set_title (dialog, title != NULL ? title : _("Versions"));
  adw_dialog_set_content_width (dialog, width);
  adw_dialog_set_content_height (dialog, height);

  AdwToolbarView *toolbar = ADW_TOOLBAR_VIEW (adw_toolbar_view_new ());
  adw_toolbar_view_add_top_bar (toolbar, GTK_WIDGET (adw_header_bar_new ()));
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
  adw_toolbar_view_add_top_bar (toolbar, GTK_WIDGET (adw_header_bar_new ()));
  adw_toolbar_view_set_content (toolbar, GTK_WIDGET (status));
  adw_dialog_set_child (dialog, GTK_WIDGET (toolbar));
}

typedef struct {
  GPtrArray *versions;
  guint loaded;
  AdwPreferencesGroup *group;
  NuvashaLauncherModrinthVersionRowFunc build_row;
  gpointer user_data;
  GDestroyNotify destroy_data;
} VersionPickerScrollState;

static void
version_picker_scroll_state_free (gpointer data)
{
  VersionPickerScrollState *state = data;

  if (state == NULL)
    return;
  g_clear_pointer (&state->versions, g_ptr_array_unref);
  if (state->destroy_data != NULL)
    state->destroy_data (state->user_data);
  g_free (state);
}

static void
version_picker_append_batch (VersionPickerScrollState *state, guint batch_size)
{
  if (state == NULL || state->versions == NULL || state->build_row == NULL)
    return;

  guint end = MIN (state->loaded + batch_size, state->versions->len);
  for (; state->loaded < end; state->loaded++)
    {
      NuvashaLauncherModrinthVersion *v =
        g_ptr_array_index (state->versions, state->loaded);
      state->build_row (state->group, v, state->user_data);
    }
}

static void
on_version_picker_scroll_changed (GtkAdjustment *adjustment, gpointer user_data)
{
  AdwDialog *dialog = ADW_DIALOG (user_data);
  VersionPickerScrollState *state =
    g_object_get_data (G_OBJECT (dialog), "nuvashalauncher-version-picker-state");
  double value, page_size, upper;

  if (state == NULL || state->versions == NULL || state->loaded >= state->versions->len)
    return;

  value = gtk_adjustment_get_value (adjustment);
  page_size = gtk_adjustment_get_page_size (adjustment);
  upper = gtk_adjustment_get_upper (adjustment);

  if (value + page_size >= upper - 120.0)
    version_picker_append_batch (state, VERSION_PICKER_BATCH_SIZE);
}

void
nuvashalauncher_modrinth_version_picker_populate (
  AdwDialog                             *dialog,
  GPtrArray                             *versions,
  const char                            *group_css_class,
  NuvashaLauncherModrinthVersionRowFunc  build_row,
  gpointer                               user_data,
  GDestroyNotify                         destroy_data)
{
  g_return_if_fail (ADW_IS_DIALOG (dialog));
  g_return_if_fail (versions != NULL);
  g_return_if_fail (build_row != NULL);

  AdwPreferencesGroup *group = ADW_PREFERENCES_GROUP (adw_preferences_group_new ());
  if (group_css_class != NULL && *group_css_class != '\0')
    gtk_widget_add_css_class (GTK_WIDGET (group), group_css_class);

  VersionPickerScrollState *state = g_new0 (VersionPickerScrollState, 1);
  state->versions = g_ptr_array_ref (versions);
  state->loaded = 0;
  state->group = group;
  state->build_row = build_row;
  state->user_data = user_data;
  state->destroy_data = destroy_data;

  g_object_set_data_full (G_OBJECT (dialog), "nuvashalauncher-version-picker-state",
                          state, version_picker_scroll_state_free);

  version_picker_append_batch (state, VERSION_PICKER_BATCH_SIZE);

  AdwClamp *clamp = ADW_CLAMP (adw_clamp_new ());
  gtk_widget_set_margin_top (GTK_WIDGET (clamp), 12);
  gtk_widget_set_margin_bottom (GTK_WIDGET (clamp), 12);
  gtk_widget_set_margin_start (GTK_WIDGET (clamp), 12);
  gtk_widget_set_margin_end (GTK_WIDGET (clamp), 12);
  adw_clamp_set_child (clamp, GTK_WIDGET (group));

  GtkScrolledWindow *scroller = GTK_SCROLLED_WINDOW (gtk_scrolled_window_new ());
  gtk_scrolled_window_set_policy (scroller, GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_child (scroller, GTK_WIDGET (clamp));
  gtk_widget_set_vexpand (GTK_WIDGET (scroller), TRUE);

  GtkAdjustment *adjustment = gtk_scrolled_window_get_vadjustment (scroller);
  g_signal_connect_object (adjustment, "value-changed",
                           G_CALLBACK (on_version_picker_scroll_changed), dialog, 0);

  AdwToolbarView *toolbar = ADW_TOOLBAR_VIEW (adw_toolbar_view_new ());
  adw_toolbar_view_add_top_bar (toolbar, GTK_WIDGET (adw_header_bar_new ()));
  adw_toolbar_view_set_content (toolbar, GTK_WIDGET (scroller));
  adw_dialog_set_child (dialog, GTK_WIDGET (toolbar));
}

gpointer
nuvashalauncher_modrinth_version_picker_get_data (AdwDialog *dialog)
{
  g_return_val_if_fail (ADW_IS_DIALOG (dialog), NULL);

  VersionPickerScrollState *state =
    g_object_get_data (G_OBJECT (dialog), "nuvashalauncher-version-picker-state");
  return state != NULL ? state->user_data : NULL;
}
