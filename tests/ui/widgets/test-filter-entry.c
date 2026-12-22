/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */
#include "widgets/filter-entry.h"
#include "test-common.h"
#include <adwaita.h>

static void
check_filter_entry (NuvashaLauncherFilterEntry *field)
{
  GtkEntry *entry = nuvashalauncher_filter_entry_get_entry (field);
  GtkMenuButton *menu = GTK_MENU_BUTTON (gtk_widget_get_last_child (GTK_WIDGET (field)));
  GtkWidget *window = gtk_window_new ();
  GtkPopover *popover = GTK_POPOVER (gtk_popover_new ());
  GdkRectangle clear;
  gint64 deadline;

  nuvashalauncher_filter_entry_set_popover (
    field, popover, "Filters");
  gtk_popover_set_child (popover, gtk_label_new ("Filter options"));
  gtk_window_set_child (GTK_WINDOW (window), GTK_WIDGET (field));
  gtk_window_set_default_size (GTK_WINDOW (window), 400, 60);
  gtk_widget_set_opacity (window, 0);
  gtk_window_present (GTK_WINDOW (window));
  g_assert_cmpstr (gtk_entry_get_icon_name (entry, GTK_ENTRY_ICON_PRIMARY),
                   ==, "system-search-symbolic");
  gtk_editable_set_text (GTK_EDITABLE (entry), "sodium");

  deadline = g_get_monotonic_time () + G_TIME_SPAN_SECOND * 3;
  do
    {
      while (g_main_context_iteration (NULL, FALSE)) {}
      gtk_entry_get_icon_area (entry, GTK_ENTRY_ICON_SECONDARY, &clear);
      if (gtk_widget_get_width (GTK_WIDGET (menu)) > 0 && clear.width > 0)
        break;
      g_usleep (1000);
    }
  while (g_get_monotonic_time () < deadline);

  g_assert_true (gtk_widget_has_css_class (GTK_WIDGET (field), "linked"));
  g_assert_true (gtk_widget_has_css_class (GTK_WIDGET (menu), "flat"));
  g_assert_true (gtk_menu_button_get_popover (menu) == popover);
  g_assert_cmpstr (gtk_entry_get_icon_name (entry, GTK_ENTRY_ICON_PRIMARY),
                   ==, "system-search-symbolic");
  g_assert_cmpstr (gtk_entry_get_icon_name (entry, GTK_ENTRY_ICON_SECONDARY),
                   ==, "edit-clear-symbolic");
  g_assert_cmpint (clear.width, >, 0);

  gtk_widget_allocate (GTK_WIDGET (field), 160, 40, -1, NULL);
  graphene_rect_t bounds;
  g_assert_true (gtk_widget_compute_bounds (GTK_WIDGET (menu), GTK_WIDGET (field), &bounds));
  g_assert_cmpfloat (bounds.origin.x, >, 0);
  g_assert_cmpfloat (bounds.origin.x + bounds.size.width, ==, 160);
  gtk_menu_button_popup (menu);
  g_assert_true (gtk_widget_get_visible (GTK_WIDGET (popover)));
  gtk_menu_button_popdown (menu);
  g_signal_emit_by_name (entry, "icon-press", GTK_ENTRY_ICON_SECONDARY);
  g_assert_cmpstr (gtk_editable_get_text (GTK_EDITABLE (entry)), ==, "");
  g_assert_null (gtk_entry_get_icon_name (entry, GTK_ENTRY_ICON_SECONDARY));

  gtk_window_destroy (GTK_WINDOW (window));
}

static void
test_content_filter_entry (void)
{
  check_filter_entry (g_object_new (NUVASHALAUNCHER_TYPE_FILTER_ENTRY, NULL));
}

static void
test_modpack_filter_entry (void)
{
  g_autoptr (GtkBuilder) builder = gtk_builder_new_from_resource (
    "/io/github/nuvashalauncher/nuvashalauncher/ui/modpack-browser-toolbar.ui");
  NuvashaLauncherFilterEntry *entry = NUVASHALAUNCHER_FILTER_ENTRY (gtk_builder_get_object (builder, "search-entry"));
  GtkBox *parent = GTK_BOX (gtk_widget_get_parent (GTK_WIDGET (entry)));

  g_assert_true (NUVASHALAUNCHER_IS_FILTER_ENTRY (entry));
  g_object_ref (entry);
  gtk_box_remove (parent, GTK_WIDGET (entry));
  check_filter_entry (entry);
  g_object_unref (entry);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  test_install_broadway_log_filter ();
  if (!gtk_init_check ())
    return 77;
  adw_init ();
  g_autoptr (GtkCssProvider) provider = gtk_css_provider_new ();
  gtk_css_provider_load_from_resource (
    provider, "/io/github/nuvashalauncher/nuvashalauncher/nuvashalauncher.css");
  gtk_style_context_add_provider_for_display (gdk_display_get_default (),
    GTK_STYLE_PROVIDER (provider), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  g_type_ensure (NUVASHALAUNCHER_TYPE_FILTER_ENTRY);
  g_test_add_func ("/filter-entry/content", test_content_filter_entry);
  g_test_add_func ("/filter-entry/modpack", test_modpack_filter_entry);
  return g_test_run ();
}
