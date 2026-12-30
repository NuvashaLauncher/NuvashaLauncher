/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* The whole window, built and taken down.
 *
 * This is where the ownership of the widgets the window hands to GTK is
 * checked: a widget that is still parented when it is disposed logs a
 * Gtk critical, and a page that is destroyed while one of its own
 * handlers is running crashes. Both have happened here before, so the
 * instance list is opened, the dialog of an instance is presented (the
 * same way the Settings dialog is), the instance is renamed (which
 * rebinds its row) and both are closed, with every Gtk critical counted.
 *
 * Everything lives under a temporary XDG root, so the real settings and
 * accounts are never touched. No display means the test skips itself. */

#include "window/main-window-private.h"
#include "widgets/download-row.h"
#include "pages/instance/instance-page-private.h"
#include "window/main-window-model.h"
#include "instance/instance-manager.h"
#include "dialogs/create-instance-dialog.h"
#include "dialogs/modpack/download-modpack-dialog.h"
#include "modpack/modpack.h"
#include "widgets/settings-controls.h"
#include "test-common.h"

#include <adwaita.h>
#include <gtk/gtk.h>

#include <glib/gstdio.h>

static guint criticals = 0;
static guint breakpoint_warnings;

/* The current launcher shell is assembled from the main-shell template and
 * then receives its header controls in code. Keep the window test tied to
 * that contract, not just to the instance dialog below it. */
static GtkWidget *
find_widget_type (GtkWidget *widget, GType type)
{
  if (widget == NULL)
    return NULL;

  if (G_TYPE_CHECK_INSTANCE_TYPE (widget, type))
    return widget;

  for (GtkWidget *child = gtk_widget_get_first_child (widget); child != NULL;
       child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = find_widget_type (child, type);

      if (found != NULL)
        return found;
    }

  return NULL;
}

static guint
count_widget_type (GtkWidget *widget, GType type)
{
  guint count = 0;

  if (widget == NULL)
    return 0;

  if (G_TYPE_CHECK_INSTANCE_TYPE (widget, type))
    count++;

  for (GtkWidget *child = gtk_widget_get_first_child (widget); child != NULL;
       child = gtk_widget_get_next_sibling (child))
    count += count_widget_type (child, type);

  return count;
}

static void
test_main_window_model_owns_services (void)
{
  g_autoptr (NuvashaLauncherMainWindowModel) model = nuvashalauncher_main_window_model_new ();

  g_assert_nonnull (model->settings);
  g_assert_nonnull (model->accounts);
  g_assert_nonnull (model->launchers);
  g_assert_null (model->manager);
  g_assert_false (nuvashalauncher_main_window_model_has_active_launch (model));
  g_assert_false (nuvashalauncher_main_window_model_has_background_work (model));
  g_assert_null (nuvashalauncher_main_window_model_get_or_create_launcher (model, NULL, NULL));

  g_assert_true (nuvashalauncher_main_window_model_ref (model) == model);
  nuvashalauncher_main_window_model_unref (model);
}

static void
test_shared_model_survives_window_destroy (AdwApplication                 *application,
                                           NuvashaLauncherInstanceManager *manager,
                                           const char                     *instance_id)
{
  g_autoptr (NuvashaLauncherMainWindowModel) model = nuvashalauncher_main_window_model_new ();
  NuvashaLauncher *launcher_before = NULL;
  NuvashaLauncher *launcher_after = NULL;
  gboolean created = FALSE;

  nuvashalauncher_main_window_model_set_manager (model, manager);
  launcher_before = nuvashalauncher_main_window_model_get_or_create_launcher (
    model, instance_id, &created);
  g_assert_nonnull (launcher_before);
  g_assert_true (created);

  NuvashaLauncherMainWindow *first =
    nuvashalauncher_main_window_new_with_model (application, model);
  g_assert_nonnull (first);
  gtk_window_destroy (GTK_WINDOW (first));

  /* The session model and its launcher must outlive the destroyed window. */
  launcher_after = nuvashalauncher_main_window_model_get_or_create_launcher (
    model, instance_id, &created);
  g_assert_true (launcher_after == launcher_before);
  g_assert_false (created);

  NuvashaLauncherMainWindow *second =
    nuvashalauncher_main_window_new_with_model (application, model);
  g_assert_nonnull (second);
  g_assert_true (second->model == model);
  gtk_window_destroy (GTK_WINDOW (second));
}

static GLogWriterOutput
count_criticals (GLogLevelFlags   log_level,
                 const GLogField *fields,
                 gsize            n_fields,
                 gpointer         user_data)
{
  (void) user_data;

  if (test_log_is_broadway_frame_timing_warning (fields, n_fields))
    return G_LOG_WRITER_HANDLED;

  if ((log_level & G_LOG_LEVEL_CRITICAL) != 0)
    criticals++;

  if (log_level & G_LOG_LEVEL_WARNING)
    for (gsize i = 0; i < n_fields; i++)
      if (g_str_equal (fields[i].key, "MESSAGE") &&
          (g_strstr_len (fields[i].value, fields[i].length, "exceeds AdwBreakpointBin") != NULL ||
           g_strstr_len (fields[i].value, fields[i].length, "exceeds AdwDialog") != NULL))
        breakpoint_warnings++;

  return g_log_writer_default (log_level, fields, n_fields, NULL);
}

static GtkWidget *
find_entry_titled (GtkWidget *widget, const char *title)
{
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child != NULL;
       child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = NULL;

      if (ADW_IS_ENTRY_ROW (child) &&
          g_strcmp0 (adw_preferences_row_get_title (
                       ADW_PREFERENCES_ROW (child)), title) == 0)
        return child;

      found = find_entry_titled (child, title);

      if (found != NULL)
        return found;
    }

  return NULL;
}

static GtkWidget *
find_mod_loader_shortcut (GtkWidget *widget, gboolean find_tab)
{
  if (find_tab && GTK_IS_LIST_BOX_ROW (widget) &&
      g_strcmp0 (g_object_get_data (G_OBJECT (widget), "nuvashalauncher-page-name"), "mods") == 0)
    return widget;
  if (!find_tab && GTK_IS_BUTTON (widget) &&
      g_strcmp0 (gtk_actionable_get_action_name (GTK_ACTIONABLE (widget)), "instance.choose-loader") == 0)
    return widget;

  for (GtkWidget *child = gtk_widget_get_first_child (widget); child != NULL;
       child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *match = find_mod_loader_shortcut (child, find_tab);
      if (match != NULL)
        return match;
    }
  return NULL;
}

static guint
count_visible_auxiliary_buttons (GtkWidget *widget)
{
  if (!gtk_widget_is_visible (widget))
    return 0;

  guint count = 0;
  if (GTK_IS_BUTTON (widget))
    {
      const char *icon = gtk_button_get_icon_name (GTK_BUTTON (widget));
      count += g_strcmp0 (icon, "folder-symbolic") == 0 ||
               g_strcmp0 (icon, "view-refresh-symbolic") == 0;
    }
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child != NULL;
       child = gtk_widget_get_next_sibling (child))
    count += count_visible_auxiliary_buttons (child);
  return count;
}

/* The dialog of an instance, found by the id that travels with it. An
 * AdwDialog is a widget, not a GtkWindow, so it lives in the widget tree
 * of the window it was presented on. */
static AdwDialog *
find_instance_dialog (GtkWidget *widget, const char *id)
{
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child != NULL;
       child = gtk_widget_get_next_sibling (child))
    {
      AdwDialog *found = NULL;
      const char *other = NULL;

      if (ADW_IS_DIALOG (child))
        {
          other = g_object_get_data (G_OBJECT (child), "nuvashalauncher-instance-id");

          if (other != NULL && g_strcmp0 (other, id) == 0)
            return ADW_DIALOG (child);
        }

      found = find_instance_dialog (child, id);

      if (found != NULL)
        return found;
    }

  return NULL;
}

typedef struct {
  GApplication *application;
  GtkWindow *window;   /* the window of the list */
  AdwDialog *dialog;   /* the dialog of the instance */
  char *instance_id;
  guint step;
  guint cycles;
  gboolean reached_dialog;
  gboolean tested_compact;
  guint compact_dialogs;
  gboolean opened_compact_dialog;
  int compact_content_width;
  guint compact_tab;
} Run;

static void on_activate (GApplication *application, gpointer user_data);

static gboolean
finish (gpointer user_data)
{
  Run *run = user_data;

  /* The window is taken down while the loop still runs, so that what
     its destruction (including any presented dialog) logs is counted
     before the test decides. Destroy the window directly instead of
     starting a dialog close animation on a dying surface. */
  gtk_window_destroy (run->window);

  if (run->cycles++ < 2)
    {
      run->window = NULL;
      run->dialog = NULL;
      g_clear_pointer (&run->instance_id, g_free);
      run->step = 0;
      on_activate (run->application, run);
      return G_SOURCE_REMOVE;
    }

  g_application_quit (run->application);

  return G_SOURCE_REMOVE;
}

static void
test_download_popover (NuvashaLauncherMainWindow *window)
{
  NuvashaLauncherDownload *job =
    nuvashalauncher_downloads_add (NUVASHALAUNCHER_DOWNLOAD_GAME, "Game & assets");
  refresh_downloads (window);
  gtk_menu_button_popup (window->downloads.button);
  refresh_downloads (window);
  NuvashaLauncherDownloadRow *row = g_hash_table_lookup (window->downloads.rows, job);
  g_assert_nonnull (row);
  g_assert_cmpstr (gtk_label_get_text (nuvashalauncher_download_row_get_title (row)),
                   ==, "Game & assets");
  GtkLabel *count = nuvashalauncher_download_row_get_count (row);
  g_assert_cmpstr (gtk_label_get_text (count), ==, "");
  nuvashalauncher_download_set_detail (job, "Libraries");
  nuvashalauncher_download_set_progress (job, 1, 4);
  refresh_downloads (window);
  g_assert_cmpstr (gtk_label_get_text (nuvashalauncher_download_row_get_phase (row)),
                   ==, "Libraries");
  g_assert_cmpstr (gtk_label_get_text (count), ==, "1/4");
  g_assert_cmpfloat (gtk_progress_bar_get_fraction (nuvashalauncher_download_row_get_bar (row)),
                     ==, 0.25);
  nuvashalauncher_download_set_bytes (job, 1 << 20, 2 << 20);
  refresh_downloads (window);
  g_assert_true (g_str_has_suffix (gtk_label_get_text (count), " MB"));
  nuvashalauncher_download_set_bytes (job, 1 << 29, 1 << 30);
  refresh_downloads (window);
  g_assert_true (g_str_has_suffix (gtk_label_get_text (count), " GB"));
  g_signal_emit_by_name (nuvashalauncher_download_row_get_cancel (row), "clicked");
  g_assert_true (g_cancellable_is_cancelled (nuvashalauncher_download_get_cancellable (job)));
  nuvashalauncher_download_finish (job);
  refresh_downloads (window);
  g_assert_cmpuint (g_hash_table_size (window->downloads.rows), ==, 0);
}

static gboolean
advance_compact_dialog (Run *run)
{
  run->step = 1;
  gboolean create = run->compact_dialogs != 1;
  if (!run->opened_compact_dialog)
    {
      g_assert_true (gtk_widget_activate_action (GTK_WIDGET (run->window),
                                                create ? "win.create-instance" :
                                                         "win.download-modpack", NULL));
      run->opened_compact_dialog = TRUE;
      return G_SOURCE_CONTINUE;
    }
  GtkWidget *dialog = find_widget_type (GTK_WIDGET (run->window),
    create ? NUVASHALAUNCHER_TYPE_CREATE_INSTANCE_DIALOG :
             NUVASHALAUNCHER_TYPE_DOWNLOAD_MODPACK_DIALOG);
  GtkWidget *header = find_widget_type (dialog, ADW_TYPE_HEADER_BAR);
  if (header == NULL || !gtk_widget_get_mapped (header) ||
      gtk_widget_get_height (header) == 0)
    return G_SOURCE_CONTINUE;

  graphene_rect_t bounds;
  g_assert_true (gtk_widget_compute_bounds (header, GTK_WIDGET (run->window), &bounds));
  if (bounds.origin.y < 0 ||
      bounds.origin.y + bounds.size.height > gtk_widget_get_height (GTK_WIDGET (run->window)))
    return G_SOURCE_CONTINUE;
  if (run->cycles == 2 &&
      gtk_widget_get_height (adw_dialog_get_child (ADW_DIALOG (dialog))) < 400)
    return G_SOURCE_CONTINUE;
  g_assert_true (adw_dialog_close (ADW_DIALOG (dialog)));
  run->compact_dialogs++;
  run->opened_compact_dialog = FALSE;
  return G_SOURCE_CONTINUE;
}

static void
test_card_menu (GtkWidget *grid)
{
  g_autoptr (GListModel) controllers = gtk_widget_observe_controllers (grid);
  gboolean handled = FALSE;

  g_assert_true (gtk_widget_grab_focus (gtk_widget_get_first_child (grid)));
  for (guint i = 0; !handled && i < g_list_model_get_n_items (controllers); i++)
    {
      g_autoptr (GtkEventController) controller = g_list_model_get_item (controllers, i);
      if (GTK_IS_EVENT_CONTROLLER_KEY (controller) &&
          gtk_event_controller_get_propagation_phase (controller) == GTK_PHASE_CAPTURE)
        g_signal_emit_by_name (controller, "key-pressed", GDK_KEY_F10, 0,
                               GDK_SHIFT_MASK, &handled);
    }
  g_assert_true (handled);
  GtkWidget *menu = find_widget_type (gtk_widget_get_focus_child (grid), GTK_TYPE_POPOVER_MENU);
  g_assert_nonnull (menu);
  g_assert_true (gtk_widget_get_visible (menu));
  gtk_popover_popdown (GTK_POPOVER (menu));
}

static gboolean
activate_instance (Run *run)
{
  if (run->cycles == 1 && run->compact_dialogs == 0)
    test_download_popover (NUVASHALAUNCHER_MAIN_WINDOW (run->window));
  if ((run->cycles == 1 && run->compact_dialogs < 2) ||
      (run->cycles == 2 && run->compact_dialogs < 3))
    return advance_compact_dialog (run);

  GtkWidget *widget = find_widget_type (GTK_WIDGET (run->window), GTK_TYPE_GRID_VIEW);

  if (widget == NULL ||
      gtk_grid_view_get_model (GTK_GRID_VIEW (widget)) == NULL ||
      g_list_model_get_n_items (
        G_LIST_MODEL (gtk_grid_view_get_model (GTK_GRID_VIEW (widget)))) == 0)
    {
      run->step = 1;
      return G_SOURCE_CONTINUE;
    }

  test_card_menu (widget);
  g_signal_emit_by_name (widget, "activate", (guint) 0);
  return G_SOURCE_CONTINUE;
}

static gboolean
check_instance_dialog (Run *run, GList *windows)
{
  run->dialog = find_instance_dialog (GTK_WIDGET (run->window),
                                      run->instance_id);

  if (run->dialog == NULL)
    {
      run->step = 2;
      return G_SOURCE_CONTINUE;
    }

  if (gtk_widget_get_width (GTK_WIDGET (run->dialog)) == 0)
    {
      run->step = 2;
      return G_SOURCE_CONTINUE;
    }

  /* Opening an instance presents a dialog over the launcher, like
     the Settings dialog: no second window is opened, and the dialog
     is named after the instance. */
  g_assert_cmpuint (g_list_length (windows), ==, 1);
  g_assert_cmpstr (adw_dialog_get_title (run->dialog), ==, "Test");
  AdwOverlaySplitView *split = ADW_OVERLAY_SPLIT_VIEW (
    find_widget_type (GTK_WIDGET (run->dialog), ADW_TYPE_OVERLAY_SPLIT_VIEW));
  g_assert_nonnull (split);
  if (run->cycles == 1 && !run->tested_compact)
    {
      GtkWidget *content = adw_overlay_split_view_get_content (split);
      if (!gtk_widget_get_mapped (content) || gtk_widget_get_width (content) == 0)
        {
          run->step = 2;
          return G_SOURCE_CONTINUE;
        }
      g_test_message ("Window width %d, dialog width %d",
                      gtk_widget_get_width (GTK_WIDGET (run->window)),
                      gtk_widget_get_width (GTK_WIDGET (run->dialog)));
      g_assert_true (adw_overlay_split_view_get_collapsed (split));
      g_assert_false (adw_overlay_split_view_get_show_sidebar (split));
      GtkWidget *page = adw_dialog_get_child (run->dialog);
      g_assert_true (gtk_widget_activate_action (page, "instance.toggle-sidebar", NULL));
      g_assert_true (adw_overlay_split_view_get_show_sidebar (split));
      run->compact_content_width = gtk_widget_get_width (content);
      run->tested_compact = TRUE;
      run->step = 2;
      return G_SOURCE_CONTINUE;
    }
  if (run->cycles == 1 && adw_overlay_split_view_get_show_sidebar (split))
    {
      GtkWidget *content = adw_overlay_split_view_get_content (split);
      g_assert_true (gtk_widget_get_mapped (content));
      g_assert_cmpint (gtk_widget_get_width (content), ==, run->compact_content_width);
      g_assert_true (gtk_widget_activate_action (adw_dialog_get_child (run->dialog),
                                                "instance.toggle-sidebar", NULL));
      g_assert_false (adw_overlay_split_view_get_show_sidebar (split));
    }
  if (run->cycles == 1)
    {
      GtkWidget *header = find_widget_type (adw_overlay_split_view_get_content (split),
                                            ADW_TYPE_HEADER_BAR);
      GtkWidget *sidebar = find_widget_type (adw_overlay_split_view_get_sidebar (split),
                                             GTK_TYPE_LIST_BOX);
      g_assert_true (gtk_widget_get_mapped (header));
      graphene_rect_t header_bounds;
      g_assert_true (gtk_widget_compute_bounds (header, GTK_WIDGET (run->window),
                                                 &header_bounds));
      g_assert_cmpfloat (header_bounds.origin.y, >=, 0);
      g_assert_cmpfloat (header_bounds.origin.y + header_bounds.size.height, <=,
                         gtk_widget_get_height (GTK_WIDGET (run->window)));
      g_assert_cmpuint (count_visible_auxiliary_buttons (header), ==, 0);
      if (run->compact_tab == 6)
        {
          NuvashaLauncherInstancePage *instance_page = NUVASHALAUNCHER_INSTANCE_PAGE (
            find_widget_type (GTK_WIDGET (run->dialog), NUVASHALAUNCHER_TYPE_INSTANCE_PAGE));
          gtk_list_box_select_row (instance_page->stats_list,
            gtk_list_box_get_row_at_index (instance_page->stats_list, 0));
          g_assert_cmpstr (adw_view_stack_get_visible_child_name (instance_page->stack),
                           ==, "stats");
          run->compact_tab++;
          run->step = 2;
          return G_SOURCE_CONTINUE;
        }
      if (run->compact_tab < 6)
        {
          GtkListBoxRow *row = gtk_list_box_get_row_at_index (
            GTK_LIST_BOX (sidebar), ++run->compact_tab);
          g_assert_nonnull (row);
          gtk_list_box_select_row (GTK_LIST_BOX (sidebar), row);
          run->step = 2;
          return G_SOURCE_CONTINUE;
        }
    }
  GtkWidget *mods_tab = find_mod_loader_shortcut (GTK_WIDGET (run->dialog), TRUE);
  g_assert_nonnull (mods_tab);
  gtk_list_box_select_row (GTK_LIST_BOX (gtk_widget_get_parent (mods_tab)),
                           GTK_LIST_BOX_ROW (mods_tab));
  GtkWidget *choose = find_mod_loader_shortcut (GTK_WIDGET (run->dialog), FALSE);
  g_assert_nonnull (choose);
  g_assert_cmpstr (gtk_button_get_label (GTK_BUTTON (choose)), ==, "Choose");
  g_signal_emit_by_name (choose, "clicked");
  GtkWidget *focus = gtk_root_get_focus (gtk_widget_get_root (GTK_WIDGET (run->dialog)));
  g_assert_nonnull (focus);
  GtkWidget *loader = ADW_IS_COMBO_ROW (focus) ? focus :
    gtk_widget_get_ancestor (focus, ADW_TYPE_COMBO_ROW);
  g_assert_nonnull (loader);
  g_assert_cmpstr (adw_preferences_row_get_title (ADW_PREFERENCES_ROW (loader)), ==, "Loader");
  run->reached_dialog = TRUE;
  return G_SOURCE_CONTINUE;
}

static gboolean
advance (gpointer user_data)
{
  Run *run = user_data;
  GtkWidget *widget = NULL;
  GList *windows = gtk_application_get_windows (GTK_APPLICATION (
                                                  run->application));

  switch (run->step++)
    {
    case 0: /* the list binds its row a little after the window is up */
      /* The window is registered with the application on its own
         schedule, which is not the first tick of the loop and is slower
         still under a sanitizer. Wait for it the same way
         the later steps wait for what they need. */
      if (g_list_length (windows) != 1)
        {
          run->step = 0;
          return G_SOURCE_CONTINUE;
        }
      NuvashaLauncherMainWindow *mw = NUVASHALAUNCHER_MAIN_WINDOW (run->window);
      g_assert_true (gtk_widget_get_mapped (GTK_WIDGET (mw->ui.search_entry)));
      g_assert_true (gtk_widget_activate_action (GTK_WIDGET (mw), "win.search", NULL));
      gtk_editable_set_text (GTK_EDITABLE (mw->ui.search_entry), "no-such-test-instance");
      g_signal_emit_by_name (mw->ui.search_entry, "search-changed");
      g_assert_cmpstr (gtk_stack_get_visible_child_name (mw->ui.grid_stack), ==, "no-results");
      g_signal_emit_by_name (mw->ui.search_entry, "stop-search");
      g_signal_emit_by_name (mw->ui.search_entry, "search-changed");
      g_assert_cmpstr (gtk_editable_get_text (GTK_EDITABLE (mw->ui.search_entry)), ==, "");
      g_assert_true (gtk_widget_get_mapped (GTK_WIDGET (mw->ui.search_entry)));
      g_assert_cmpstr (gtk_stack_get_visible_child_name (mw->ui.grid_stack), ==, "grid");
      g_assert_true (gtk_grid_view_get_single_click_activate (mw->ui.instances));
      g_assert_cmpuint (g_list_model_get_n_items (G_LIST_MODEL (mw->ui.grid_model)), >=, 1);
      g_assert_nonnull (find_widget_type (GTK_WIDGET (run->window),
                                          ADW_TYPE_TOOLBAR_VIEW));
      g_assert_nonnull (find_widget_type (GTK_WIDGET (run->window),
                                          ADW_TYPE_VIEW_STACK));
      g_assert_cmpuint (count_widget_type (GTK_WIDGET (run->window),
                                           GTK_TYPE_MENU_BUTTON), >=, 3);
      return G_SOURCE_CONTINUE;

    case 1:
      return activate_instance (run);

    case 2:
      return check_instance_dialog (run, windows);

    default:
      widget = find_entry_titled (GTK_WIDGET (run->dialog), "Name");

      if (widget == NULL)
        {
          run->step = 3;
          return G_SOURCE_CONTINUE;
        }

      /* A rename rebinds the row: the instance leaves the store and
         comes back while its dialog is open. */
      gtk_editable_set_text (GTK_EDITABLE (widget), "Renamed");
      g_signal_emit_by_name (widget, "apply");

      g_timeout_add (50, finish, run);
      return G_SOURCE_REMOVE;
    }
}

static GtkWidget *
find_preferences_row (GtkWidget *widget, const char *title)
{
  if (ADW_IS_PREFERENCES_ROW (widget) &&
      g_strcmp0 (adw_preferences_row_get_title (ADW_PREFERENCES_ROW (widget)), title) == 0)
    return widget;

  for (GtkWidget *child = gtk_widget_get_first_child (widget); child != NULL;
       child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *row = find_preferences_row (child, title);
      if (row != NULL)
        return row;
    }
  return NULL;
}

static void
test_settings_controls (NuvashaLauncherMainWindow *window)
{
  g_autoptr (GSettings) settings = nuvashalauncher_settings_open_modpack_downloads ();
  g_autoptr (AdwDialog) dialog = g_object_ref_sink (main_window_create_settings_dialog (window));
  AdwPreferencesPage *page = adw_preferences_dialog_get_visible_page (ADW_PREFERENCES_DIALOG (dialog));
  g_assert_nonnull (page);
  const struct {
    const char *row_title;
    const char *group_title;
  } launch_rows[] = {
    { "Java download provider", "Java" },
    { "Java Downloader", "Java" },
    { "Maximum RAM (MiB)", "Java" },
    { "Minimum RAM (MiB)", "Java" },
    { "JVM Arguments", "Java" },
    { "Window width", "Window" },
    { "Window height", "Window" },
    { "Start in fullscreen", "Window" },
    { "Use dedicated GPU", "Performance" },
    { "Use GameMode", "Performance" },
    { "Use MangoHud", "Performance" },
  };
  AdwComboRow *provider = ADW_COMBO_ROW (
    find_preferences_row (GTK_WIDGET (page), "Java download provider"));
  g_assert_nonnull (provider);
  g_assert_cmpuint (adw_combo_row_get_selected (provider), ==, 0);
  adw_combo_row_set_selected (provider, 1);
  g_assert_cmpuint (g_settings_get_uint (settings, "java-download-provider"), ==, 1);
  g_settings_reset (settings, "java-download-provider");
  g_assert_cmpuint (adw_combo_row_get_selected (provider), ==, 0);

  for (guint i = 0; i < G_N_ELEMENTS (launch_rows); i++)
    {
      GtkWidget *row = find_preferences_row (GTK_WIDGET (page), launch_rows[i].row_title);
      g_assert_nonnull (row);
      GtkWidget *group = gtk_widget_get_ancestor (row, ADW_TYPE_PREFERENCES_GROUP);
      g_assert_nonnull (group);
      g_assert_cmpstr (adw_preferences_group_get_title (ADW_PREFERENCES_GROUP (group)),
                       ==, launch_rows[i].group_title);
    }

  GtkWidget *downloader = find_preferences_row (GTK_WIDGET (page), "Java Downloader");
  GtkWidget *open_button = adw_action_row_get_activatable_widget (ADW_ACTION_ROW (downloader));
  g_assert_true (GTK_IS_BUTTON (open_button));
  g_assert_cmpstr (gtk_button_get_label (GTK_BUTTON (open_button)), ==, "Open");

  GtkWidget *file = find_preferences_row (GTK_WIDGET (page), "Per-file limit (GiB)");
  GtkWidget *total = find_preferences_row (GTK_WIDGET (page), "Extraction limit (GiB)");
  GtkWidget *ram = find_preferences_row (GTK_WIDGET (page), "Maximum RAM (MiB)");
  GtkWidget *width = find_preferences_row (GTK_WIDGET (page), "Window width");
  GtkWidget *height = find_preferences_row (GTK_WIDGET (page), "Window height");
  GtkWidget *logs = find_preferences_row (GTK_WIDGET (page), "Line limit");
  g_assert_true (ADW_IS_SPIN_ROW (file));
  g_assert_true (ADW_IS_SPIN_ROW (total));
  g_assert_true (ADW_IS_SPIN_ROW (ram));
  g_assert_true (ADW_IS_SPIN_ROW (logs));
  GtkAdjustment *file_adjustment = adw_spin_row_get_adjustment (ADW_SPIN_ROW (file));
  GtkAdjustment *total_adjustment = adw_spin_row_get_adjustment (ADW_SPIN_ROW (total));
  GtkAdjustment *ram_adjustment = adw_spin_row_get_adjustment (ADW_SPIN_ROW (ram));

  g_assert_nonnull (settings);
  GtkWidget *unstable = find_preferences_row (GTK_WIDGET (page),
                                             "Include unstable versions when updating all");
  g_assert_true (ADW_IS_SWITCH_ROW (unstable));
  g_assert_false (adw_switch_row_get_active (ADW_SWITCH_ROW (unstable)));
  adw_switch_row_set_active (ADW_SWITCH_ROW (unstable), TRUE);
  g_assert_true (g_settings_get_boolean (
    settings, NUVASHALAUNCHER_SETTINGS_ALLOW_UNSTABLE_CONTENT_UPDATES_KEY));
  g_settings_reset (settings, NUVASHALAUNCHER_SETTINGS_ALLOW_UNSTABLE_CONTENT_UPDATES_KEY);
  g_assert_false (adw_switch_row_get_active (ADW_SWITCH_ROW (unstable)));
  g_assert_true (ADW_IS_SPIN_ROW (width));
  g_assert_true (ADW_IS_SPIN_ROW (height));
  guint max_width, max_height;
  nuvashalauncher_settings_window_limits (GTK_WIDGET (window), &max_width, &max_height);
  g_assert_cmpfloat (gtk_adjustment_get_upper (adw_spin_row_get_adjustment (ADW_SPIN_ROW (width))), ==, max_width);
  g_assert_cmpfloat (gtk_adjustment_get_upper (adw_spin_row_get_adjustment (ADW_SPIN_ROW (height))), ==, max_height);
  g_assert_cmpfloat (gtk_adjustment_get_step_increment (adw_spin_row_get_adjustment (ADW_SPIN_ROW (width))), ==, 32);
  g_assert_cmpfloat (gtk_adjustment_get_step_increment (adw_spin_row_get_adjustment (ADW_SPIN_ROW (height))), ==, 32);

  g_assert_cmpfloat (gtk_adjustment_get_value (file_adjustment), ==, 4);
  g_assert_cmpfloat (gtk_adjustment_get_upper (file_adjustment), ==, 32);
  g_assert_cmpfloat (gtk_adjustment_get_value (total_adjustment), ==, 32);
  g_assert_cmpfloat (gtk_adjustment_get_upper (total_adjustment), ==, 256);
  g_assert_cmpfloat (gtk_adjustment_get_step_increment (file_adjustment), ==, 2);
  g_assert_cmpfloat (gtk_adjustment_get_step_increment (total_adjustment), ==, 2);
  g_assert_cmpuint (nuvashalauncher_modpack_get_content_limit (), ==, 32ULL * 1024 * 1024 * 1024);

  g_assert_cmpint (nuvashalauncher_modpack_get_file_limit (), ==, 4LL * 1024 * 1024 * 1024);
  gtk_adjustment_set_value (file_adjustment, 8);
  g_assert_cmpint (nuvashalauncher_modpack_get_file_limit (), ==, 8LL * 1024 * 1024 * 1024);
  gtk_editable_set_text (GTK_EDITABLE (total), "128");
  adw_spin_row_update (ADW_SPIN_ROW (total));
  g_assert_cmpfloat (adw_spin_row_get_value (ADW_SPIN_ROW (total)), ==, 128);
  g_assert_cmpuint (g_settings_get_uint (settings, NUVASHALAUNCHER_SETTINGS_MODPACK_FILE_LIMIT_KEY), ==, 8);
  g_assert_cmpuint (g_settings_get_uint (settings, NUVASHALAUNCHER_SETTINGS_MODPACK_EXTRACTION_LIMIT_KEY), ==, 128);
  g_assert_cmpuint (nuvashalauncher_modpack_get_content_limit (), ==, 128ULL * 1024 * 1024 * 1024);

  g_assert_cmpfloat (gtk_adjustment_get_upper (ram_adjustment), ==,
                     nuvashalauncher_settings_get_max_memory_mib ());
  guint max_memory = nuvashalauncher_settings_get_max_memory_mib ();
  double original = adw_spin_row_get_value (ADW_SPIN_ROW (ram));
  g_autofree char *invalid_ram = g_strdup_printf ("%u", max_memory + 1);
  gtk_editable_set_text (GTK_EDITABLE (ram), invalid_ram);
  adw_spin_row_update (ADW_SPIN_ROW (ram));
  g_assert_cmpfloat (adw_spin_row_get_value (ADW_SPIN_ROW (ram)), ==, original);
  adw_spin_row_set_value (ADW_SPIN_ROW (ram), max_memory);
  g_autoptr (GError) error = NULL;
  g_assert_false (nuvashalauncher_settings_set_default_memory_mib (
    window->model->settings, max_memory + 1, &error));
  g_assert_error (error, NUVASHALAUNCHER_SETTINGS_ERROR, NUVASHALAUNCHER_SETTINGS_ERROR_INVALID);
  g_assert_cmpfloat (gtk_adjustment_get_value (ram_adjustment), ==,
                     nuvashalauncher_settings_get_max_memory_mib ());
  g_assert_cmpuint (nuvashalauncher_settings_get_default_memory_mib (window->model->settings), ==,
                    nuvashalauncher_settings_get_max_memory_mib ());

  g_settings_reset (settings, NUVASHALAUNCHER_SETTINGS_MODPACK_FILE_LIMIT_KEY);
  g_settings_reset (settings, NUVASHALAUNCHER_SETTINGS_MODPACK_EXTRACTION_LIMIT_KEY);
  g_settings_reset (settings, "default-memory-mib");
}

static void
on_activate (GApplication *application, gpointer user_data)
{
  Run *run = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherInstanceManager) manager = NULL;
  g_autoptr (NuvashaLauncherInstance) instance = NULL;

  manager = nuvashalauncher_instance_manager_new (NULL);
  g_assert_nonnull (manager);

  instance = nuvashalauncher_instance_manager_create (manager, "Test", NULL, "1.21.1",
                                          NUVASHALAUNCHER_LOADER_VANILLA, NULL, &error);

  if (instance == NULL)
    g_error ("the instance cannot be created: %s", error->message);

  run->instance_id = g_strdup (nuvashalauncher_instance_get_id (instance));

  test_shared_model_survives_window_destroy (ADW_APPLICATION (application),
                                             manager, run->instance_id);

  /* The window keeps the manager for as long as it lives. */
  run->window = GTK_WINDOW (nuvashalauncher_main_window_new (ADW_APPLICATION (application),
                                                 manager));
  g_assert_nonnull (run->window);

  /* Loading the instance list can add several rows in a single signal. */
  GListStore *instances = nuvashalauncher_instance_manager_get_instances (manager);
  gpointer loaded[] = { instance };
  g_list_store_splice (instances, 0, 1, loaded, G_N_ELEMENTS (loaded));

  test_settings_controls (NUVASHALAUNCHER_MAIN_WINDOW (run->window));

  /* This is an interaction/ownership test, not a screenshot test. Keep the
   * real display-backed widget tree without covering the user's desktop. */
  gtk_widget_set_opacity (GTK_WIDGET (run->window), 0.0);
  gtk_widget_set_focusable (GTK_WIDGET (run->window), FALSE);
  if (run->cycles == 1)
    gtk_window_set_default_size (run->window, 350, 200);
  else if (run->cycles == 2)
    gtk_window_set_default_size (run->window, 350, 600);
  gtk_window_present (run->window);
  g_timeout_add (30, advance, run);
}

int
main (int argc, char **argv)
{
  g_autofree char *root = NULL;
  g_autofree char *data = NULL;
  g_autofree char *config = NULL;
  g_autofree char *cache = NULL;
  g_autoptr (AdwApplication) application = NULL;
  Run run = { 0 };
  guint watchdog = 0;

  (void) argc;
  (void) argv;

  g_print ("# Window ownership\n");

  /* The settings and the accounts of the window go under this root. */
  root = g_dir_make_tmp ("nuvashalauncher-window-XXXXXX", NULL);

  if (root == NULL)
    {
      g_print ("skipped - no temporary directory\n");
       return 77;
    }

  data = g_build_filename (root, "data", NULL);
  config = g_build_filename (root, "config", NULL);
  cache = g_build_filename (root, "cache", NULL);

  g_mkdir_with_parents (data, 0755);
  g_mkdir_with_parents (config, 0755);
  g_mkdir_with_parents (cache, 0755);

  g_setenv ("XDG_DATA_HOME", data, TRUE);
  g_setenv ("XDG_CONFIG_HOME", config, TRUE);
  g_setenv ("XDG_CACHE_HOME", cache, TRUE);

  if (!gtk_init_check ())
    {
      g_print ("skipped - no display, cannot build the window\n");
      return 77;
    }

  test_main_window_model_owns_services ();

  g_autoptr (GtkCssProvider) stylesheet = gtk_css_provider_new ();
  gtk_css_provider_load_from_resource (
    stylesheet, "/io/github/nuvashalauncher/nuvashalauncher/nuvashalauncher.css");
  gtk_style_context_add_provider_for_display (
    gdk_display_get_default (), GTK_STYLE_PROVIDER (stylesheet),
    GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  g_log_set_writer_func (count_criticals, NULL, NULL);

  application =
    adw_application_new ("io.github.nuvashalauncher.nuvashalauncher.windowtest",
                         G_APPLICATION_NON_UNIQUE);
  run.application = G_APPLICATION (application);

  g_signal_connect (application, "activate", G_CALLBACK (on_activate), &run);

  watchdog = g_timeout_add_seconds (20, finish, &run);
  g_application_run (G_APPLICATION (application), 0, NULL);

  /* The watchdog usually finishes the test long before this, but under a
     sanitizer the run can outlast it. If the watchdog fired,
     its source is already gone and removing it again is the critical
     this test is meant to catch. */
  if (watchdog != 0 && g_main_context_find_source_by_id (NULL, watchdog) != NULL)
    g_source_remove (watchdog);

  g_free (run.instance_id);

  g_assert_true (run.reached_dialog);
  g_assert_true (run.tested_compact);
  g_assert_cmpuint (run.compact_dialogs, ==, 3);
  g_assert_cmpuint (breakpoint_warnings, ==, 0);
  g_assert_cmpuint (criticals, ==, 0);
  g_print ("ok - an instance opens a dialog and both close cleanly\n");

  return EXIT_SUCCESS;
}
