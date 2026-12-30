/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "main-window-private.h"
#include "download/downloads.h"
#include "util/i18n.h"
#include "users/users-popover.h"
#include "widgets/ui-feedback.h"

static void
on_inspector_open_page (NuvashaLauncherInstanceInspector *inspector,
                        const char                       *page_name,
                        gpointer                          user_data)
{
  NuvashaLauncherMainWindow *self = NUVASHALAUNCHER_MAIN_WINDOW (user_data);
  NuvashaLauncherInstance *instance =
    nuvashalauncher_instance_inspector_get_instance (inspector);

  if (instance != NULL)
    open_instance_dialog_page (self, instance, page_name);
}

static void
on_search_changed (GtkSearchEntry *entry, gpointer user_data)
{
  NuvashaLauncherMainWindow *self = NUVASHALAUNCHER_MAIN_WINDOW (user_data);

  nuvashalauncher_ui_update_search_filter (entry, &self->ui.search_needle, self->ui.filter);
  sync_grid_columns (self);
}

static void
on_narrow_breakpoint_apply (AdwBreakpoint *bp G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherMainWindow *self = NUVASHALAUNCHER_MAIN_WINDOW (user_data);

  if (self->ui.narrow_window)
    return;
  self->ui.narrow_window = TRUE;
  update_visible_page (self);
}

static void
on_narrow_breakpoint_unapply (AdwBreakpoint *bp G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherMainWindow *self = NUVASHALAUNCHER_MAIN_WINDOW (user_data);

  if (!self->ui.narrow_window)
    return;
  self->ui.narrow_window = FALSE;
  update_visible_page (self);
}

static void
on_wide_breakpoint_apply (AdwBreakpoint *bp G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherMainWindow *self = NUVASHALAUNCHER_MAIN_WINDOW (user_data);

  self->ui.wide_grid = TRUE;
  sync_grid_columns (self);
}

static void
on_wide_breakpoint_unapply (AdwBreakpoint *bp G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherMainWindow *self = NUVASHALAUNCHER_MAIN_WINDOW (user_data);

  self->ui.wide_grid = FALSE;
  sync_grid_columns (self);
}

static void
on_ultrawide_breakpoint_apply (AdwBreakpoint *bp G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherMainWindow *self = NUVASHALAUNCHER_MAIN_WINDOW (user_data);

  self->ui.ultrawide_grid = TRUE;
  sync_grid_columns (self);
}

static void
on_ultrawide_breakpoint_unapply (AdwBreakpoint *bp G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherMainWindow *self = NUVASHALAUNCHER_MAIN_WINDOW (user_data);

  self->ui.ultrawide_grid = FALSE;
  sync_grid_columns (self);
}

static void
on_search_stopped (GtkSearchEntry *entry, gpointer user_data)
{
  NuvashaLauncherMainWindow *self = user_data;

  gtk_editable_set_text (GTK_EDITABLE (entry), "");
  gtk_widget_grab_focus (GTK_WIDGET (self->ui.instances));
}

void
sync_inspector_visibility (NuvashaLauncherMainWindow *self, gboolean show_inspector)
{
  gtk_widget_set_visible (GTK_WIDGET (self->ui.sidebar_toolbar), show_inspector);
  if (self->ui.sidebar_separator != NULL)
    gtk_widget_set_visible (GTK_WIDGET (self->ui.sidebar_separator), show_inspector);
}

static GtkWidget *
build_downloads_button (NuvashaLauncherMainWindow *self)
{
  GtkBox *packed = GTK_BOX (gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0));
  GtkBox *icon_row = GTK_BOX (gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 4));
  GtkPopover *popover = GTK_POPOVER (gtk_popover_new ());
  GtkScrolledWindow *scroller = GTK_SCROLLED_WINDOW (gtk_scrolled_window_new ());

  self->downloads.icon = GTK_IMAGE (gtk_image_new_from_icon_name ("folder-download-symbolic"));
  self->downloads.spinner = ADW_SPINNER (adw_spinner_new ());
  self->downloads.button = GTK_MENU_BUTTON (gtk_menu_button_new ());
  self->downloads.list = GTK_BOX (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  self->downloads.rows = g_hash_table_new (g_direct_hash, g_direct_equal);

  gtk_widget_set_valign (GTK_WIDGET (self->downloads.icon), GTK_ALIGN_CENTER);
  gtk_box_append (icon_row, GTK_WIDGET (self->downloads.icon));
  gtk_widget_set_valign (GTK_WIDGET (self->downloads.spinner), GTK_ALIGN_CENTER);
  gtk_box_append (icon_row, GTK_WIDGET (self->downloads.spinner));

  gtk_menu_button_set_child (self->downloads.button, GTK_WIDGET (icon_row));
  gtk_menu_button_set_always_show_arrow (self->downloads.button, FALSE);
  nuvashalauncher_ui_prepare_icon_button (GTK_WIDGET (self->downloads.button), _("Downloads"));
  gtk_widget_set_visible (GTK_WIDGET (self->downloads.button), FALSE);
  gtk_box_append (packed, GTK_WIDGET (self->downloads.button));

  gtk_scrolled_window_set_policy (scroller, GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_propagate_natural_height (scroller, TRUE);
  gtk_scrolled_window_set_max_content_height (scroller, 360);
  gtk_widget_set_size_request (GTK_WIDGET (scroller), 360, -1);
  gtk_scrolled_window_set_child (scroller, GTK_WIDGET (self->downloads.list));
  gtk_popover_set_child (popover, GTK_WIDGET (scroller));
  gtk_popover_set_has_arrow (popover, TRUE);
  self->downloads.popover = popover;
  g_signal_connect_object (popover, "show",
                           G_CALLBACK (on_downloads_popover_show), self, 0);
  g_signal_connect_object (popover, "closed",
                           G_CALLBACK (on_downloads_popover_closed), self, 0);
  gtk_menu_button_set_popover (self->downloads.button, GTK_WIDGET (popover));

  return GTK_WIDGET (packed);
}

static GtkWidget *
build_empty_state_page (void)
{
  AdwStatusPage *empty_page = ADW_STATUS_PAGE (adw_status_page_new ());
  GtkWidget *cta = gtk_button_new_with_label (_("Create Instance"));

  adw_status_page_set_title (empty_page, _("No instances yet"));
  adw_status_page_set_description (
    empty_page, _("Create a new instance or import a modpack to get started."));
  gtk_widget_add_css_class (cta, "pill");
  gtk_widget_add_css_class (cta, "suggested-action");
  gtk_widget_set_halign (cta, GTK_ALIGN_CENTER);
  gtk_actionable_set_action_name (GTK_ACTIONABLE (cta), "win.create-instance");
  adw_status_page_set_child (empty_page, cta);
  gtk_widget_set_hexpand (GTK_WIDGET (empty_page), TRUE);
  gtk_widget_set_vexpand (GTK_WIDGET (empty_page), TRUE);
  gtk_widget_add_css_class (GTK_WIDGET (empty_page), "nuvashalauncher-empty-state");
  return GTK_WIDGET (empty_page);
}

void
nuvashalauncher_main_window_build_ui (NuvashaLauncherMainWindow *self)
{
  g_autoptr (GMenu) add_menu = create_add_menu ();
  g_autoptr (GMenu) app_menu = create_app_menu ();
  AdwHeaderBar *header = self->ui.header;
  GtkMenuButton *add_button = GTK_MENU_BUTTON (gtk_menu_button_new ());
  GtkMenuButton *users_button = GTK_MENU_BUTTON (gtk_menu_button_new ());
  GtkMenuButton *app_menu_button = GTK_MENU_BUTTON (gtk_menu_button_new ());
  NuvashaLauncherUsersPopover *users_popover =
    nuvashalauncher_users_popover_new (self->model->accounts);
  GtkWidget *users_child = nuvashalauncher_users_popover_get_button_content (users_popover);

  g_action_map_add_action_entries (G_ACTION_MAP (self), window_entries,
                                   window_entries_count, self);

  /* Start of main header: "+" menu and active downloads. */
  gtk_menu_button_set_icon_name (add_button, "list-add-symbolic");
  nuvashalauncher_ui_prepare_icon_button (GTK_WIDGET (add_button), _("Add"));
  gtk_menu_button_set_menu_model (add_button, G_MENU_MODEL (add_menu));
  adw_header_bar_pack_start (header, GTK_WIDGET (add_button));
  adw_header_bar_pack_start (header, build_downloads_button (self));

  g_signal_connect_object (nuvashalauncher_context_get_downloads (self->model->context),
                           "changed", G_CALLBACK (on_downloads_changed), self, 0);

  gtk_menu_button_set_child (users_button, users_child);
  g_object_unref (users_child);
  gtk_menu_button_set_popover (users_button, GTK_WIDGET (users_popover));
  nuvashalauncher_ui_prepare_icon_button (GTK_WIDGET (users_button), _("Accounts"));
  nuvashalauncher_users_popover_set_toast_overlay (users_popover,
                                                   GTK_WIDGET (self->ui.toast_overlay));

  gtk_menu_button_set_icon_name (app_menu_button, "open-menu-symbolic");
  nuvashalauncher_ui_prepare_icon_button (GTK_WIDGET (app_menu_button), _("Main menu"));
  gtk_menu_button_set_menu_model (app_menu_button, G_MENU_MODEL (app_menu));
  adw_header_bar_pack_end (header, GTK_WIDGET (app_menu_button));
  adw_header_bar_pack_end (header, GTK_WIDGET (users_button));

  g_signal_connect_object (self->ui.narrow_breakpoint, "apply",
                           G_CALLBACK (on_narrow_breakpoint_apply), self, 0);
  g_signal_connect_object (self->ui.narrow_breakpoint, "unapply",
                           G_CALLBACK (on_narrow_breakpoint_unapply), self, 0);
  g_signal_connect_object (self->ui.wide_breakpoint, "apply",
                           G_CALLBACK (on_wide_breakpoint_apply), self, 0);
  g_signal_connect_object (self->ui.wide_breakpoint, "unapply",
                           G_CALLBACK (on_wide_breakpoint_unapply), self, 0);
  g_signal_connect_object (self->ui.ultrawide_breakpoint, "apply",
                           G_CALLBACK (on_ultrawide_breakpoint_apply), self, 0);
  g_signal_connect_object (self->ui.ultrawide_breakpoint, "unapply",
                           G_CALLBACK (on_ultrawide_breakpoint_unapply), self, 0);

  g_signal_connect_object (self->ui.search_entry, "search-changed",
                           G_CALLBACK (on_search_changed), self, 0);
  g_signal_connect_object (self->ui.search_entry, "stop-search",
                           G_CALLBACK (on_search_stopped), self, 0);

  /* Right-hand inspector pane (shown automatically on wide screens). */
  self->ui.inspector = nuvashalauncher_instance_inspector_new ();
  g_signal_connect_object (self->ui.inspector, "open-page",
                           G_CALLBACK (on_inspector_open_page), self, 0);
  adw_toolbar_view_set_content (self->ui.sidebar_toolbar, GTK_WIDGET (self->ui.inspector));

  adw_view_stack_add_named (self->ui.stack, nuvashalauncher_ui_loading_child (), "loading");
  adw_view_stack_add_named (self->ui.stack, build_empty_state_page (), "empty");

  refresh_downloads (self);
}
