/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "settings-controls.h"
#include "util/settings.h"

AdwSpinRow *
nuvashalauncher_settings_spin_row_new (const char *title, GtkAdjustment *adjustment)
{
  AdwSpinRow *row = ADW_SPIN_ROW (adw_spin_row_new (adjustment, 0, 0));

  adw_preferences_row_set_use_markup (ADW_PREFERENCES_ROW (row), FALSE);
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row), title);
  adw_spin_row_set_numeric (row, TRUE);
  adw_spin_row_set_update_policy (row, GTK_UPDATE_IF_VALID);
  return row;
}

void
nuvashalauncher_settings_window_limits (GtkWidget *widget, guint *width, guint *height)
{
  GdkDisplay *display = gtk_widget_get_display (widget);
  GtkNative *native = gtk_widget_get_native (widget);
  GdkSurface *surface = native != NULL ? gtk_native_get_surface (native) : NULL;
  GdkMonitor *monitor = surface != NULL
    ? gdk_display_get_monitor_at_surface (display, surface) : NULL;
  g_autoptr (GdkMonitor) first = NULL;

  *width = NUVASHALAUNCHER_SETTINGS_MAX_GAME_WIDTH;
  *height = NUVASHALAUNCHER_SETTINGS_MAX_GAME_HEIGHT;
  if (monitor == NULL)
    {
      GListModel *monitors = gdk_display_get_monitors (display);
      first = g_list_model_get_item (monitors, 0);
      monitor = first;
    }
  if (monitor != NULL)
    {
      GdkRectangle geometry;
      int scale = MAX (1, gdk_monitor_get_scale_factor (monitor));
      gdk_monitor_get_geometry (monitor, &geometry);
      *width = CLAMP (geometry.width * scale, NUVASHALAUNCHER_SETTINGS_MIN_GAME_WIDTH, NUVASHALAUNCHER_SETTINGS_MAX_GAME_WIDTH);
      *height = CLAMP (geometry.height * scale, NUVASHALAUNCHER_SETTINGS_MIN_GAME_HEIGHT, NUVASHALAUNCHER_SETTINGS_MAX_GAME_HEIGHT);
    }
}
