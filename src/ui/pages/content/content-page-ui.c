/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "config.h"
#include "content-page-private.h"
#include "util/i18n.h"
#include "widgets/ui-feedback.h"
#include "widgets/filter-entry.h"

#define HEADER_SEARCH_WIDTH_CHARS 512

static GtkStack *
ensure_search_stack (NuvashaLauncherContentPage *self)
{
  if (self->search_stack == NULL)
    {
      self->search_stack = GTK_STACK (g_object_ref_sink (gtk_stack_new ()));
      gtk_widget_set_hexpand (GTK_WIDGET (self->search_stack), TRUE);
      gtk_stack_set_vhomogeneous (self->search_stack, FALSE);
      gtk_stack_set_hhomogeneous (self->search_stack, FALSE);
    }

  return self->search_stack;
}

void
nuvashalauncher_content_page_set_installed_search_visible (
  NuvashaLauncherContentPage *self, gboolean visible)
{
  GtkWidget *bar;
  GtkWidget *entry;

  if (nuvashalauncher_content_page_is_browsing (self))
    {
      bar = GTK_WIDGET (self->browse.search_bar);
      entry = GTK_WIDGET (self->browse.search_entry);
    }
  else
    {
      bar = GTK_WIDGET (self->installed.search_bar);
      entry = GTK_WIDGET (self->installed.search_entry);
    }

  if (bar == NULL || !GTK_IS_WIDGET (bar))
    return;

  gtk_widget_set_visible (bar, visible);
  nuvashalauncher_content_page_sync_toolbar (self);

  if (visible && entry != NULL)
    gtk_widget_grab_focus (entry);
  else if (!visible)
    {
      if (entry != NULL)
        gtk_editable_set_text (GTK_EDITABLE (entry), "");
      gtk_widget_grab_focus (GTK_WIDGET (self));
    }
}

static void
on_installed_empty_browse_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherContentPage *self = user_data;
  if (self->switcher_browse != NULL)
    gtk_toggle_button_set_active (self->switcher_browse, TRUE);
}

static void
on_installed_search_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherContentPage *self = user_data;

  nuvashalauncher_content_page_set_installed_search_visible (
    self, !gtk_widget_get_visible (GTK_WIDGET (self->installed.search_bar)));
}

/* ---------------------------------------------------------- *
 * Building the page
 * ---------------------------------------------------------- */

void
nuvashalauncher_content_page_build_installed (NuvashaLauncherContentPage *self)
{
  g_autoptr (GtkBuilder) builder = gtk_builder_new_from_resource (
    NUVASHALAUNCHER_RESOURCE_PATH "/ui/content-page-views.ui");
  GtkBox *box = GTK_BOX (gtk_builder_get_object (builder, "installed_box"));
  NuvashaLauncherFilterEntry *search = g_object_new (NUVASHALAUNCHER_TYPE_FILTER_ENTRY, NULL);
  GtkEntry *search_bar = nuvashalauncher_filter_entry_get_entry (search);
  GtkButton *search_button =
    GTK_BUTTON (gtk_builder_get_object (builder, "installed_search_button"));
  GtkScrolledWindow *scroller =
    GTK_SCROLLED_WINDOW (gtk_builder_get_object (builder, "installed_scroller"));
  AdwSpinner *loading =
    ADW_SPINNER (gtk_builder_get_object (builder, "installed_loading"));
  GtkListView *list_view =
    nuvashalauncher_content_page_create_installed_list_view (self);
  gtk_entry_set_placeholder_text (search_bar, _("Search"));
  self->installed.search_bar = GTK_WIDGET (search);
  self->installed.search_entry = search_bar;
  self->installed.search_button = search_button;
  gtk_box_prepend (self->bar, GTK_WIDGET (search_button));
  g_signal_connect_object (search_bar, "changed",
                           G_CALLBACK (nuvashalauncher_content_page_on_installed_search_changed), self, 0);
  gtk_stack_add_named (ensure_search_stack (self), GTK_WIDGET (search), "installed");
  nuvashalauncher_ui_prepare_icon_button (GTK_WIDGET (search_button), _("Search"));
  g_signal_connect_object (search_button, "clicked",
                           G_CALLBACK (on_installed_search_clicked), self, 0);

  nuvashalauncher_content_page_build_actions (self);

  self->installed.status =
    ADW_STATUS_PAGE (gtk_builder_get_object (builder, "installed_status"));
  self->installed.loading = loading;
  adw_status_page_set_icon_name (ADW_STATUS_PAGE (self->installed.status),
                                 nuvashalauncher_content_type_icon (self->type));

  GtkWidget *empty_browse_btn =
    GTK_WIDGET (gtk_builder_get_object (builder, "installed_empty_browse"));
  g_signal_connect_object (empty_browse_btn, "clicked",
                           G_CALLBACK (on_installed_empty_browse_clicked), self, 0);

  self->installed.list_view = list_view;
  self->installed.scroller = scroller;
  gtk_scrolled_window_set_child (scroller, GTK_WIDGET (list_view));

  adw_view_stack_add_titled_with_icon (ADW_VIEW_STACK (self->stack), GTK_WIDGET (box),
                                        "installed", _("Installed"),
                                      "view-list-symbolic");
}

void
nuvashalauncher_content_page_on_stack_switched (GObject *stack, GParamSpec *pspec G_GNUC_UNUSED,
                   gpointer user_data)
{
  NuvashaLauncherContentPage *self = NUVASHALAUNCHER_CONTENT_PAGE (user_data);
  const char *visible = adw_view_stack_get_visible_child_name (
      ADW_VIEW_STACK (stack));
  gboolean browsing = g_strcmp0 (visible, "browse") == 0;

  /* The switcher follows the list, however the list was changed: a page
     that is built again keeps the button of the page on top on. */
  if (self->switcher_installed != NULL && self->switcher_browse != NULL)
    gtk_toggle_button_set_active (
      GTK_TOGGLE_BUTTON (browsing ? self->switcher_browse
                                  : self->switcher_installed), TRUE);

  /* Sync the toolbar and active search entry for the newly visible list. */
  nuvashalauncher_content_page_sync_toolbar (self);

  if (!browsing || self->browse.model->searched)
    return;

  self->browse.model->searched = TRUE;
  nuvashalauncher_content_page_run_search (self, FALSE);
}

void
nuvashalauncher_content_page_reset_for_tab_switch (NuvashaLauncherContentPage *self)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_CONTENT_PAGE (self));

   if (self->browse.filter_popover != NULL)
     {
       gtk_popover_popdown (self->browse.filter_popover);
     }

  if (self->stack != NULL)
    {
      gtk_widget_set_visible (GTK_WIDGET (self->installed.search_bar), TRUE);
      gtk_widget_set_visible (GTK_WIDGET (self->browse.search_bar), TRUE);
      adw_view_stack_set_visible_child_name (self->stack, "installed");
      nuvashalauncher_content_page_sync_toolbar (self);
    }

  if (!self->installed.loaded)
    reload_installed (self);
}

void
nuvashalauncher_content_page_build_browse (NuvashaLauncherContentPage *self)
{
  g_autoptr (GtkBuilder) builder = gtk_builder_new_from_resource (
    NUVASHALAUNCHER_RESOURCE_PATH "/ui/content-page-views.ui");
  GtkBox *box = GTK_BOX (gtk_builder_get_object (builder, "browse_box"));
  NuvashaLauncherFilterEntry *filters = g_object_new (NUVASHALAUNCHER_TYPE_FILTER_ENTRY, NULL);
  GtkEntry *search_bar = nuvashalauncher_filter_entry_get_entry (filters);
  GtkPopover *popover =
    GTK_POPOVER (gtk_builder_get_object (builder, "browse_filter_popover"));
  GtkBox *filter_box =
    GTK_BOX (gtk_builder_get_object (builder, "browse_filter_box"));
  GtkScrolledWindow *scroller =
    GTK_SCROLLED_WINDOW (gtk_builder_get_object (builder, "browse_scroller"));
  GtkBox *retry_row =
    GTK_BOX (gtk_builder_get_object (builder, "browse_retry_row"));
  GtkLabel *retry_label =
    GTK_LABEL (gtk_builder_get_object (builder, "browse_retry_label"));
  GtkButton *retry_button =
    GTK_BUTTON (gtk_builder_get_object (builder, "browse_retry_button"));
  GtkListView *list_view = nuvashalauncher_content_page_create_browse_list_view (self);

  self->browse.search_entry = search_bar;
  self->browse.search_bar = GTK_WIDGET (filters);
  gtk_entry_set_placeholder_text (search_bar, _("Search"));

  g_signal_connect_object (search_bar, "changed",
                           G_CALLBACK (nuvashalauncher_content_page_on_search_changed), self, 0);
  {
    GtkEventController *keys = gtk_event_controller_key_new ();

    gtk_event_controller_set_propagation_phase (keys, GTK_PHASE_BUBBLE);
    gtk_widget_add_controller (GTK_WIDGET (search_bar), keys);
    g_signal_connect_object (keys, "key-pressed",
                             G_CALLBACK (nuvashalauncher_content_page_on_search_key), self, 0);
  }

  nuvashalauncher_filter_entry_set_icon_name (filters, "funnel-symbolic");
  nuvashalauncher_filter_entry_set_popover (
    filters, popover, _("Filter by category"));
  gtk_stack_add_named (ensure_search_stack (self), GTK_WIDGET (filters), "browse");
  /* Load categories when the filter button opens the popover. */
  g_signal_connect_object (popover, "show",
                           G_CALLBACK (nuvashalauncher_content_page_on_filter_clicked), self, 0);

  self->browse.filter_box = filter_box;
  self->browse.filter_popover = popover;

  self->browse.results_status =
    ADW_STATUS_PAGE (gtk_builder_get_object (builder, "browse_status"));
  self->browse.results_loading =
    ADW_SPINNER (gtk_builder_get_object (builder, "browse_loading"));

  self->browse.list_view = list_view;
  self->browse.results_scroller = scroller;
  gtk_scrolled_window_set_child (scroller, GTK_WIDGET (list_view));

  self->browse.selection_bar =
    GTK_ACTION_BAR (gtk_builder_get_object (builder, "selection_bar"));
  self->browse.selection_label =
    GTK_LABEL (gtk_builder_get_object (builder, "selection_label"));
  self->browse.selection_button =
    GTK_BUTTON (gtk_builder_get_object (builder, "selection_button"));
  g_signal_connect_object (self->browse.selection_button, "clicked",
                           G_CALLBACK (nuvashalauncher_content_page_on_batch_install_clicked),
                           self, 0);

  self->browse.retry_row = retry_row;
  self->browse.retry_label = retry_label;

  g_signal_connect_object (retry_button, "clicked",
                           G_CALLBACK (nuvashalauncher_content_page_on_retry_page_clicked), self, 0);

  /* The list asks for the next page when it is scrolled to the end.
     GTK4 has no edge-reached signal on GtkScrolledWindow, so the
     adjustment is watched instead: when the user scrolls to the bottom,
     the value is at the upper bound. */
  {
    GtkAdjustment *adjustment = gtk_scrolled_window_get_vadjustment (scroller);

    g_signal_connect_object (adjustment, "value-changed",
                             G_CALLBACK (nuvashalauncher_content_page_on_scroll_changed), self, 0);
  }

  adw_view_stack_add_titled_with_icon (ADW_VIEW_STACK (self->stack), GTK_WIDGET (box),
                                        "browse", _("Browse"),
                                      "system-search-symbolic");
}

/* ---------------------------------------------------------- *
 * The row that decides between Installed and Browse
 *
 * A row of the page, not a second header bar. A header bar here would
 * carry a title and a close button over content that has neither, and
 * would put two bars between the top of the tab and the list. It is a
 * plain box: the actions of the list being shown on the left, the
 * switcher on the right, because which list is shown is what the right
 * end of a toolbar row is for.
 * ---------------------------------------------------------- */

static void
on_switcher_toggled (GtkToggleButton *button, gpointer user_data)
{
  NuvashaLauncherContentPage *self = NUVASHALAUNCHER_CONTENT_PAGE (user_data);

  if (!gtk_toggle_button_get_active (button) || self->stack == NULL)
    return;

  adw_view_stack_set_visible_child_name (
    ADW_VIEW_STACK (self->stack),
    button == GTK_TOGGLE_BUTTON (self->switcher_browse) ? "browse"
                                                        : "installed");
}

void
nuvashalauncher_content_page_build_bar (NuvashaLauncherContentPage *self)
{
  {
    GtkEventController *keys = gtk_event_controller_key_new ();

    gtk_event_controller_set_propagation_phase (keys, GTK_PHASE_CAPTURE);
    gtk_widget_add_controller (GTK_WIDGET (self), keys);
    g_signal_connect_object (keys, "key-pressed",
                             G_CALLBACK (nuvashalauncher_content_page_on_content_search_key), self, 0);
  }

  g_signal_connect_object (self->switcher_installed, "toggled",
                           G_CALLBACK (on_switcher_toggled), self, 0);
  g_signal_connect_object (self->switcher_browse, "toggled",
                           G_CALLBACK (on_switcher_toggled), self, 0);

  g_signal_connect_object (self->banner, "button-clicked",
                           G_CALLBACK (on_banner_dismiss), self, 0);

  gtk_box_insert_child_after (self->bar, GTK_WIDGET (self->search_stack),
                              GTK_WIDGET (self->installed.search_button));
}

gboolean
nuvashalauncher_content_page_is_browsing (NuvashaLauncherContentPage *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_CONTENT_PAGE (self), FALSE);

  return self->stack != NULL &&
         g_strcmp0 (adw_view_stack_get_visible_child_name (self->stack), "browse") == 0;
}

gboolean
nuvashalauncher_content_page_is_installed_search_visible (NuvashaLauncherContentPage *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_CONTENT_PAGE (self), FALSE);

  if (nuvashalauncher_content_page_is_browsing (self))
    return self->browse.search_bar != NULL &&
           GTK_IS_WIDGET (self->browse.search_bar) &&
           gtk_widget_get_visible (GTK_WIDGET (self->browse.search_bar));

  return self->installed.search_entry != NULL &&
         GTK_IS_WIDGET (self->installed.search_entry) &&
         gtk_widget_get_visible (GTK_WIDGET (self->installed.search_bar));
}

void
nuvashalauncher_content_page_sync_toolbar (NuvashaLauncherContentPage *self)
{
  gboolean browsing;
  gboolean search_visible;

  if (self->stack == NULL)
    return;

  browsing = nuvashalauncher_content_page_is_browsing (self);
  search_visible = nuvashalauncher_content_page_is_installed_search_visible (self);

  if (self->search_stack != NULL)
    {
      gtk_stack_set_visible_child_name (self->search_stack,
                                        browsing ? "browse" : "installed");
      gtk_widget_set_visible (GTK_WIDGET (self->search_stack), search_visible);
    }

  if (browsing && self->installed.actions_popover != NULL)
    gtk_popover_popdown (self->installed.actions_popover);

  gtk_widget_set_visible (GTK_WIDGET (self->installed.search_button),
                          !browsing && self->header_bar == NULL);
  gtk_widget_set_visible (GTK_WIDGET (self->bar_spacer),
                          !search_visible && !(self->header_bar != NULL && self->compact_header));
}

static void
sync_switcher_placement (NuvashaLauncherContentPage *self)
{
  if (self->switcher == NULL || self->bar == NULL)
    return;

  GtkWidget *switcher = GTK_WIDGET (self->switcher);
  GtkWidget *parent = gtk_widget_get_parent (switcher);
  gboolean in_bar = (parent == GTK_WIDGET (self->bar));

  if (self->header_bar != NULL && !self->compact_header)
    {
      if (in_bar)
        {
          g_object_ref (switcher);
          gtk_box_remove (self->bar, switcher);
          gtk_widget_set_hexpand (switcher, FALSE);
          gtk_widget_set_halign (switcher, GTK_ALIGN_FILL);
          adw_header_bar_pack_end (self->header_bar, switcher);
          g_object_unref (switcher);
        }
      gtk_widget_set_visible (GTK_WIDGET (self->bar), FALSE);
      return;
    }

  if (!in_bar && self->header_bar != NULL)
    {
      g_object_ref (switcher);
      adw_header_bar_remove (self->header_bar, switcher);
      gtk_box_append (self->bar, switcher);
      g_object_unref (switcher);
    }

  gtk_widget_set_hexpand (switcher, self->header_bar != NULL);
  gtk_widget_set_halign (switcher, self->header_bar != NULL ? GTK_ALIGN_CENTER : GTK_ALIGN_FILL);
  gtk_widget_set_visible (GTK_WIDGET (self->bar), TRUE);
}

void
nuvashalauncher_content_page_set_compact_header (NuvashaLauncherContentPage *self,
                                                 gboolean                    compact)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_CONTENT_PAGE (self));

  if (self->compact_header == compact)
    return;

  self->compact_header = compact;
  if (self->stack == NULL)
    return;

  sync_switcher_placement (self);
  nuvashalauncher_content_page_sync_toolbar (self);
}

void
nuvashalauncher_content_page_attach_header (NuvashaLauncherContentPage *self,
                                           AdwHeaderBar *header)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_CONTENT_PAGE (self));
  g_return_if_fail (ADW_IS_HEADER_BAR (header));

  if (self->stack == NULL)
    return;

  if (self->header_bar == header)
    {
      sync_switcher_placement (self);
      nuvashalauncher_content_page_sync_toolbar (self);
      return;
    }
  if (self->header_bar != NULL)
    nuvashalauncher_content_page_detach_header (self, self->header_bar);

  watch_widget (&self->header_bar, GTK_WIDGET (header));

  /* A wide natural size lets the header allocate the full gap between
   * the button groups. The entries keep their normal minimum widths. */
  gtk_editable_set_max_width_chars (GTK_EDITABLE (self->installed.search_entry),
                                    HEADER_SEARCH_WIDTH_CHARS);
  gtk_editable_set_max_width_chars (GTK_EDITABLE (self->browse.search_entry),
                                    HEADER_SEARCH_WIDTH_CHARS);

  gtk_widget_set_visible (GTK_WIDGET (self->installed.search_button), FALSE);

  gtk_box_remove (self->bar, GTK_WIDGET (self->search_stack));
  adw_header_bar_set_title_widget (header, GTK_WIDGET (self->search_stack));

  sync_switcher_placement (self);
  nuvashalauncher_content_page_sync_toolbar (self);
}

void
nuvashalauncher_content_page_detach_header (NuvashaLauncherContentPage *self,
                                           AdwHeaderBar *header)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_CONTENT_PAGE (self));
  if (self->header_bar != header || header == NULL)
    return;

  if (self->stack != NULL && self->switcher != NULL &&
      gtk_widget_get_parent (GTK_WIDGET (self->switcher)) != GTK_WIDGET (self->bar))
    {
      g_object_ref (self->switcher);
      adw_header_bar_remove (header, GTK_WIDGET (self->switcher));
      gtk_box_append (self->bar, GTK_WIDGET (self->switcher));
      g_object_unref (self->switcher);
    }

  watch_widget (&self->header_bar, NULL);
  adw_header_bar_set_title_widget (header, NULL);
  if (self->stack == NULL)
    return;

  gtk_editable_set_max_width_chars (GTK_EDITABLE (self->installed.search_entry), -1);
  gtk_editable_set_max_width_chars (GTK_EDITABLE (self->browse.search_entry), -1);
  gtk_box_insert_child_after (self->bar, GTK_WIDGET (self->search_stack),
                              GTK_WIDGET (self->installed.search_button));

  sync_switcher_placement (self);
  nuvashalauncher_content_page_sync_toolbar (self);
}
