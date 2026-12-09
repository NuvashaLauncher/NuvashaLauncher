/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Settings page construction for NuvashaLauncherInstancePage. */
#include "instance-page-settings-private.h"
#include "util/i18n.h"
#include "java/java.h"
#include "launcher/launcher.h"
#include "minecraft/minecraft-versions.h"
#include "widgets/version-row.h"
#include "widgets/settings-controls.h"

/* ---------------------------------------------------------- *
 * The five pages
 * ---------------------------------------------------------- */

static void
update_window_size_limits (GtkWidget *widget, WindowOverrideControls *ctrl)
{
  guint width, height;

  nuvashalauncher_settings_window_limits (widget, &width, &height);
  GtkAdjustment *width_adjustment = adw_spin_row_get_adjustment (ctrl->width_row);
  GtkAdjustment *height_adjustment = adw_spin_row_get_adjustment (ctrl->height_row);
  ctrl->syncing = TRUE;
  gtk_adjustment_set_upper (width_adjustment, width);
  gtk_adjustment_set_upper (height_adjustment, height);
  gtk_adjustment_set_value (width_adjustment, MIN (gtk_adjustment_get_value (width_adjustment), width));
  gtk_adjustment_set_value (height_adjustment, MIN (gtk_adjustment_get_value (height_adjustment), height));
  ctrl->syncing = FALSE;
}

GtkWidget *
create_settings_page (NuvashaLauncherInstancePage *self)
{
  AdwPreferencesPage *page = ADW_PREFERENCES_PAGE (adw_preferences_page_new ());
  gtk_widget_add_css_class (GTK_WIDGET (page), "nuvashalauncher-settings-page");
  g_autofree char *name = instance_string (self->instance, "name");
  g_autofree char *directory = instance_string (self->instance, "directory");
  g_autofree char *minecraft_version =
    instance_string (self->instance, "minecraft-version");
  g_autofree char *loader = loader_display_name (self->instance);
  g_autofree char *loader_version =
    instance_string (self->instance, "loader-version");
  g_autofree char *jvm_args = instance_string (self->instance, "jvm-args");
  g_autofree char *java_path =
    instance_string (self->instance, "java-path");
  AdwEntryRow *name_row = ADW_ENTRY_ROW (adw_entry_row_new ());
  GtkWidget *version_row = GTK_WIDGET (nuvashalauncher_version_row_new ());
  AdwEntryRow *jvm_args_row = ADW_ENTRY_ROW (adw_entry_row_new ());
  AdwPreferencesGroup *general = ADW_PREFERENCES_GROUP (adw_preferences_group_new ());
  AdwPreferencesGroup *minecraft = ADW_PREFERENCES_GROUP (adw_preferences_group_new ());
  AdwPreferencesGroup *java = ADW_PREFERENCES_GROUP (adw_preferences_group_new ());
  AdwPreferencesGroup *actions = ADW_PREFERENCES_GROUP (adw_preferences_group_new ());
  gpointer search_state = nuvashalauncher_preferences_search_attach (page);
  gpointer general_group;
  gpointer minecraft_group;
  gpointer java_group;
  gpointer actions_group;

  general_group = nuvashalauncher_preferences_search_add_group (search_state, general);
  minecraft_group = nuvashalauncher_preferences_search_add_group (search_state, minecraft);
  java_group = nuvashalauncher_preferences_search_add_group (search_state, java);
  actions_group = nuvashalauncher_preferences_search_add_group (search_state, actions);

  gtk_widget_add_css_class (GTK_WIDGET (general), "nuvashalauncher-preferences-surface");
  gtk_widget_add_css_class (GTK_WIDGET (minecraft), "nuvashalauncher-preferences-surface");
  gtk_widget_add_css_class (GTK_WIDGET (java), "nuvashalauncher-preferences-surface");
  gtk_widget_add_css_class (GTK_WIDGET (actions), "nuvashalauncher-preferences-surface");
  GtkWidget *change_icon = NULL;

  /* Names, paths and arguments are text from the user or the disk: none
     of them is markup. */
  adw_preferences_row_set_use_markup (ADW_PREFERENCES_ROW (name_row), FALSE);
  adw_preferences_row_set_use_markup (ADW_PREFERENCES_ROW (jvm_args_row),
                                      FALSE);

  gtk_widget_set_vexpand (GTK_WIDGET (page), TRUE);

  /* General */
  adw_preferences_group_set_title (general, _("General"));

  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (name_row), _("Name"));
  adw_entry_row_set_show_apply_button (ADW_ENTRY_ROW (name_row), TRUE);
  gtk_editable_set_text (GTK_EDITABLE (name_row), name);
  g_signal_connect_object (name_row, "apply", G_CALLBACK (instance_settings_on_name_apply), self, 0);
  adw_preferences_group_add (general, GTK_WIDGET (name_row));
  nuvashalauncher_preferences_search_add_row (general_group, GTK_WIDGET (name_row));

  self->icon_row = ADW_ACTION_ROW (adw_action_row_new ());
  adw_preferences_row_set_use_markup (ADW_PREFERENCES_ROW (self->icon_row),
                                      FALSE);
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (self->icon_row), _("Icon"));

  /* The button is the path and the chooser at once: pressing it picks a
     file, and what it picked is written in it. */
  change_icon = instance_settings_path_button (NULL, &self->icon_path_label);
  gtk_widget_set_valign (change_icon, GTK_ALIGN_CENTER);
  nuvashalauncher_ui_prepare_icon_button (change_icon, _("Choose an Icon"));
  g_signal_connect_object (change_icon, "clicked",
                           G_CALLBACK (instance_settings_on_change_icon_clicked), self, 0);
  adw_action_row_add_suffix (ADW_ACTION_ROW (self->icon_row), change_icon);
  adw_action_row_set_activatable_widget (ADW_ACTION_ROW (self->icon_row),
                                         change_icon);
  adw_preferences_group_add (general, GTK_WIDGET (self->icon_row));
  nuvashalauncher_preferences_search_add_row (general_group, GTK_WIDGET (self->icon_row));
  instance_settings_update_icon_row (self);

  /* Directory: where the files are. Pressing the button moves every file
     to another folder, which is the only thing the row does. */
  self->directory_row = ADW_ACTION_ROW (adw_action_row_new ());
  adw_preferences_row_set_use_markup (ADW_PREFERENCES_ROW (self->directory_row),
                                      FALSE);
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (self->directory_row),
                                 _("Directory"));

   self->directory_change = GTK_BUTTON (instance_settings_path_button (
     directory, &self->directory_path_label));
   gtk_widget_set_valign (GTK_WIDGET (self->directory_change), GTK_ALIGN_CENTER);
   nuvashalauncher_ui_prepare_icon_button (GTK_WIDGET (self->directory_change),
                                   _("Change the Directory"));
   g_signal_connect_object (self->directory_change, "clicked",
                            G_CALLBACK (on_change_directory_clicked), self, 0);

  self->directory_spinner = ADW_SPINNER (adw_spinner_new ());
  gtk_widget_set_valign (GTK_WIDGET (self->directory_spinner), GTK_ALIGN_CENTER);
  gtk_widget_set_visible (GTK_WIDGET (self->directory_spinner), FALSE);

  adw_action_row_add_suffix (ADW_ACTION_ROW (self->directory_row),
                             GTK_WIDGET (self->directory_spinner));
  adw_action_row_add_suffix (ADW_ACTION_ROW (self->directory_row),
                             GTK_WIDGET (self->directory_change));
  adw_action_row_set_activatable_widget (ADW_ACTION_ROW (self->directory_row),
                                         GTK_WIDGET (self->directory_change));
  adw_preferences_group_add (general,
                             GTK_WIDGET (self->directory_row));
  nuvashalauncher_preferences_search_add_row (general_group, GTK_WIDGET (self->directory_row));
  update_directory_row (self);

  /* Minecraft: the list of versions comes from Mojang's manifest,
   * fetched as the page is built. The version this instance runs stays
   * in the list even when the filter would hide its type. */
  adw_preferences_group_set_title (minecraft,
                                    _("Minecraft"));
  g_signal_connect_object (version_row, "notify::selected",
                           G_CALLBACK (instance_settings_on_version_selected), self, 0);
  nuvashalauncher_version_row_load (NUVASHALAUNCHER_VERSION_ROW (version_row), self->settings,
                        minecraft_version);
  adw_preferences_group_add (minecraft, version_row);
  nuvashalauncher_preferences_search_add_row (minecraft_group, version_row);
  /* The loader and one of its versions: changing either of them changes
     what this instance runs, so both are stored like the version above. */
  {
    NuvashaLauncherLoader instance_loader = NUVASHALAUNCHER_LOADER_VANILLA;

    g_object_get (self->instance, "loader", &instance_loader, NULL);
    self->loader = instance_loader;
    self->loader_version = g_steal_pointer (&loader_version);
  }

  self->loader_row = nuvashalauncher_loader_row_new ();
  g_signal_connect_object (self->loader_row, "changed",
                           G_CALLBACK (instance_settings_on_loader_changed), self, 0);
  nuvashalauncher_loader_row_load (self->loader_row, self->settings,
                       self->loader, self->loader_version, minecraft_version);

  /* Rows of the same Minecraft group, drawn and behaving like the version
     row above. */
  adw_preferences_group_add (minecraft,
                              GTK_WIDGET (nuvashalauncher_loader_row_get_loader_row (
                                self->loader_row)));
  nuvashalauncher_preferences_search_add_row (minecraft_group,
                           GTK_WIDGET (nuvashalauncher_loader_row_get_loader_row (
                             self->loader_row)));
  adw_preferences_group_add (minecraft,
                              GTK_WIDGET (nuvashalauncher_loader_row_get_version_row (
                                self->loader_row)));
  nuvashalauncher_preferences_search_add_row (minecraft_group,
                           GTK_WIDGET (nuvashalauncher_loader_row_get_version_row (
                             self->loader_row)));

  /* Java: downloader row above the detected installations picker. */
  GtkWidget *java_row = GTK_WIDGET (nuvashalauncher_java_row_new ());
  AdwActionRow *java_downloader_row = ADW_ACTION_ROW (adw_action_row_new ());
  GtkWidget *java_downloader_open = gtk_button_new_with_label (_("Open"));

  adw_preferences_group_set_title (java, _("Java"));

  adw_preferences_row_set_use_markup (ADW_PREFERENCES_ROW (java_downloader_row), FALSE);
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (java_downloader_row),
                                 _("Java downloader"));
  gtk_widget_set_valign (java_downloader_open, GTK_ALIGN_CENTER);
  g_signal_connect_object (java_downloader_open, "clicked",
                           G_CALLBACK (instance_settings_on_java_downloader_open_clicked), self, 0);
  adw_action_row_add_suffix (java_downloader_row, java_downloader_open);
  adw_action_row_set_activatable_widget (java_downloader_row, java_downloader_open);
  adw_preferences_group_add (java, GTK_WIDGET (java_downloader_row));
  nuvashalauncher_preferences_search_add_row (java_group, GTK_WIDGET (java_downloader_row));

  g_signal_connect_object (java_row, "notify::selected",
                           G_CALLBACK (instance_settings_on_java_selected), self, 0);
  /* Known before the scan lands, so the first fill already names the
     runtime the automatic choice stands for and leaves it out of the
     list. The required version is not known yet and is set once the
     manifest loads. */
  if (java_path != NULL &&
      !(g_file_test (java_path, G_FILE_TEST_IS_REGULAR) &&
        g_file_test (java_path, G_FILE_TEST_IS_EXECUTABLE)))
    {
      nuvashalauncher_instance_manager_set_string (self->manager, self->instance,
                                        "java-path", NULL, NULL);
      g_clear_pointer (&java_path, g_free);
    }
  nuvashalauncher_java_row_set_required_major (NUVASHALAUNCHER_JAVA_ROW (java_row),
                                   self->required_java);
  nuvashalauncher_java_row_load (NUVASHALAUNCHER_JAVA_ROW (java_row), java_path);
  self->java_row = NUVASHALAUNCHER_JAVA_ROW (java_row);

  adw_preferences_group_add (java, java_row);
  nuvashalauncher_preferences_search_add_row (java_group, java_row);

  guint memory_mib = 0;
  g_object_get (self->instance, "memory-mib", &memory_mib, NULL);
  if (memory_mib == 0)
    memory_mib = nuvashalauncher_settings_get_default_memory_mib (self->settings);
  GtkAdjustment *memory = gtk_adjustment_new (
    memory_mib, 512, nuvashalauncher_settings_get_max_memory_mib (), 128, 1024, 0);
  AdwSpinRow *memory_row = nuvashalauncher_settings_spin_row_new (_("RAM (MiB)"), memory);
  g_signal_connect_object (memory, "value-changed",
                           G_CALLBACK (instance_settings_on_memory_changed), self, 0);
  adw_preferences_group_add (java, GTK_WIDGET (memory_row));
  nuvashalauncher_preferences_search_add_row (java_group, GTK_WIDGET (memory_row));

  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (jvm_args_row),
                                 _("JVM Arguments"));
  adw_entry_row_set_show_apply_button (ADW_ENTRY_ROW (jvm_args_row), TRUE);
  gtk_editable_set_text (GTK_EDITABLE (jvm_args_row), jvm_args);
  g_signal_connect_object (jvm_args_row, "apply", G_CALLBACK (instance_settings_on_jvm_args_apply),
                           self, 0);
  adw_preferences_group_add (java, GTK_WIDGET (jvm_args_row));
  nuvashalauncher_preferences_search_add_row (java_group, GTK_WIDGET (jvm_args_row));

  /* Window (pre-filled from global defaults until edited for this instance). */
  AdwPreferencesGroup *window_group_widget = ADW_PREFERENCES_GROUP (adw_preferences_group_new ());
  gpointer window_search_group =
    nuvashalauncher_preferences_search_add_group (search_state, window_group_widget);
  gtk_widget_add_css_class (GTK_WIDGET (window_group_widget),
                            "nuvashalauncher-preferences-surface");
  adw_preferences_group_set_title (window_group_widget, _("Window"));
  {
    guint inst_width = 0, inst_height = 0;
    gint inst_fullscreen = -1;
    guint shown_width, shown_height;
    gboolean shown_fullscreen;
    WindowOverrideControls *ctrl = g_new0 (WindowOverrideControls, 1);

    g_object_get (self->instance,
                  "game-width", &inst_width,
                  "game-height", &inst_height,
                  "game-fullscreen", &inst_fullscreen,
                  NULL);
    shown_width = inst_width > 0
                    ? inst_width
                    : nuvashalauncher_settings_get_default_game_width (self->settings);
    shown_height = inst_height > 0
                     ? inst_height
                     : nuvashalauncher_settings_get_default_game_height (self->settings);
    shown_fullscreen = inst_fullscreen >= 0
                         ? (inst_fullscreen != 0)
                         : nuvashalauncher_settings_get_default_game_fullscreen (self->settings);

    ctrl->page = self;
    ctrl->syncing = TRUE;

    ctrl->width_row = ADW_SPIN_ROW (adw_spin_row_new_with_range (
      320, 7680, NUVASHALAUNCHER_WINDOW_SIZE_STEP));
    adw_spin_row_set_digits (ctrl->width_row, 0);
    adw_preferences_row_set_use_markup (ADW_PREFERENCES_ROW (ctrl->width_row), FALSE);
    adw_preferences_row_set_title (ADW_PREFERENCES_ROW (ctrl->width_row), _("Window width"));
    adw_spin_row_set_value (ctrl->width_row, (double) shown_width);

    ctrl->height_row = ADW_SPIN_ROW (adw_spin_row_new_with_range (
      240, 4320, NUVASHALAUNCHER_WINDOW_SIZE_STEP));
    adw_spin_row_set_digits (ctrl->height_row, 0);
    adw_preferences_row_set_use_markup (ADW_PREFERENCES_ROW (ctrl->height_row), FALSE);
    adw_preferences_row_set_title (ADW_PREFERENCES_ROW (ctrl->height_row), _("Window height"));
    adw_spin_row_set_value (ctrl->height_row, (double) shown_height);

    ctrl->fullscreen_row = ADW_SWITCH_ROW (adw_switch_row_new ());
    adw_preferences_row_set_use_markup (ADW_PREFERENCES_ROW (ctrl->fullscreen_row), FALSE);
    adw_preferences_row_set_title (ADW_PREFERENCES_ROW (ctrl->fullscreen_row),
                                   _("Start in fullscreen"));
    adw_switch_row_set_active (ctrl->fullscreen_row, shown_fullscreen);

    ctrl->syncing = FALSE;
    g_object_set_data_full (G_OBJECT (window_group_widget),
                            "nuvashalauncher-window-override", ctrl, g_free);

    g_signal_connect (window_group_widget, "map", G_CALLBACK (update_window_size_limits), ctrl);
    g_signal_connect (ctrl->width_row, "notify::value",
                      G_CALLBACK (instance_settings_on_window_override_changed), ctrl);
    g_signal_connect (ctrl->height_row, "notify::value",
                      G_CALLBACK (instance_settings_on_window_override_changed), ctrl);
    g_signal_connect (ctrl->fullscreen_row, "notify::active",
                      G_CALLBACK (instance_settings_on_window_override_changed), ctrl);

    adw_preferences_group_add (window_group_widget, GTK_WIDGET (ctrl->width_row));
    nuvashalauncher_preferences_search_add_row (window_search_group, GTK_WIDGET (ctrl->width_row));
    adw_preferences_group_add (window_group_widget, GTK_WIDGET (ctrl->height_row));
    nuvashalauncher_preferences_search_add_row (window_search_group, GTK_WIDGET (ctrl->height_row));
    adw_preferences_group_add (window_group_widget, GTK_WIDGET (ctrl->fullscreen_row));
    nuvashalauncher_preferences_search_add_row (window_search_group, GTK_WIDGET (ctrl->fullscreen_row));
  }

  /* Performance (pre-filled from global defaults until edited for this instance). */
  AdwPreferencesGroup *perf_group_widget = ADW_PREFERENCES_GROUP (adw_preferences_group_new ());
  gpointer perf_search_group =
    nuvashalauncher_preferences_search_add_group (search_state, perf_group_widget);
  gtk_widget_add_css_class (GTK_WIDGET (perf_group_widget),
                            "nuvashalauncher-preferences-surface");
  adw_preferences_group_set_title (perf_group_widget, _("Performance"));
  {
    gint inst_gpu = -1, inst_gamemode = -1, inst_mangohud = -1;
    gboolean shown_gpu, shown_gamemode, shown_mangohud;
    g_autofree char *gamemode_bin = g_find_program_in_path ("gamemoderun");
    g_autofree char *mangohud_bin = g_find_program_in_path ("mangohud");
    PerformanceOverrideControls *ctrl = g_new0 (PerformanceOverrideControls, 1);

    g_object_get (self->instance,
                  "use-dedicated-gpu", &inst_gpu,
                  "use-gamemode", &inst_gamemode,
                  "use-mangohud", &inst_mangohud,
                  NULL);
    shown_gpu = inst_gpu >= 0
                  ? (inst_gpu != 0)
                  : nuvashalauncher_settings_get_default_use_dedicated_gpu (self->settings);
    shown_gamemode = inst_gamemode >= 0
                       ? (inst_gamemode != 0)
                       : nuvashalauncher_settings_get_default_use_gamemode (self->settings);
    shown_mangohud = inst_mangohud >= 0
                       ? (inst_mangohud != 0)
                       : nuvashalauncher_settings_get_default_use_mangohud (self->settings);

    ctrl->page = self;
    ctrl->has_gamemode = (gamemode_bin != NULL);
    ctrl->has_mangohud = (mangohud_bin != NULL);
    ctrl->syncing = TRUE;

    ctrl->gpu_row = ADW_SWITCH_ROW (adw_switch_row_new ());
    adw_preferences_row_set_use_markup (ADW_PREFERENCES_ROW (ctrl->gpu_row), FALSE);
    adw_preferences_row_set_title (ADW_PREFERENCES_ROW (ctrl->gpu_row),
                                   _("Use dedicated GPU"));
    adw_switch_row_set_active (ctrl->gpu_row, shown_gpu);

    ctrl->gamemode_row = ADW_SWITCH_ROW (adw_switch_row_new ());
    adw_preferences_row_set_use_markup (ADW_PREFERENCES_ROW (ctrl->gamemode_row), FALSE);
    adw_preferences_row_set_title (ADW_PREFERENCES_ROW (ctrl->gamemode_row),
                                   _("Use GameMode"));
    if (!ctrl->has_gamemode)
      adw_action_row_set_subtitle (ADW_ACTION_ROW (ctrl->gamemode_row), _("Not installed"));
    adw_switch_row_set_active (ctrl->gamemode_row, shown_gamemode);
    gtk_widget_set_sensitive (GTK_WIDGET (ctrl->gamemode_row),
                              ctrl->has_gamemode || shown_gamemode);

    ctrl->mangohud_row = ADW_SWITCH_ROW (adw_switch_row_new ());
    adw_preferences_row_set_use_markup (ADW_PREFERENCES_ROW (ctrl->mangohud_row), FALSE);
    adw_preferences_row_set_title (ADW_PREFERENCES_ROW (ctrl->mangohud_row),
                                   _("Use MangoHud"));
    if (!ctrl->has_mangohud)
      adw_action_row_set_subtitle (ADW_ACTION_ROW (ctrl->mangohud_row), _("Not installed"));
    adw_switch_row_set_active (ctrl->mangohud_row, shown_mangohud);
    gtk_widget_set_sensitive (GTK_WIDGET (ctrl->mangohud_row),
                              ctrl->has_mangohud || shown_mangohud);

    ctrl->syncing = FALSE;
    g_object_set_data_full (G_OBJECT (perf_group_widget),
                            "nuvashalauncher-performance-override", ctrl, g_free);

    g_signal_connect (ctrl->gpu_row, "notify::active",
                      G_CALLBACK (instance_settings_on_performance_override_changed), ctrl);
    g_signal_connect (ctrl->gamemode_row, "notify::active",
                      G_CALLBACK (instance_settings_on_performance_override_changed), ctrl);
    g_signal_connect (ctrl->mangohud_row, "notify::active",
                      G_CALLBACK (instance_settings_on_performance_override_changed), ctrl);

    adw_preferences_group_add (perf_group_widget, GTK_WIDGET (ctrl->gpu_row));
    nuvashalauncher_preferences_search_add_row (perf_search_group, GTK_WIDGET (ctrl->gpu_row));
    adw_preferences_group_add (perf_group_widget, GTK_WIDGET (ctrl->gamemode_row));
    nuvashalauncher_preferences_search_add_row (perf_search_group, GTK_WIDGET (ctrl->gamemode_row));
    adw_preferences_group_add (perf_group_widget, GTK_WIDGET (ctrl->mangohud_row));
    nuvashalauncher_preferences_search_add_row (perf_search_group, GTK_WIDGET (ctrl->mangohud_row));
  }

  /* The Java row's compatibility warning needs the javaVersion field of
   * the instance's version document; fetching is offline-friendly via
   * the cache. */
  self->versions_operation = nuvashalauncher_version_manifest_fetch_async (
    NUVASHALAUNCHER_VERSION_MANIFEST_URL, instance_settings_on_manifest_loaded,
    instance_settings_version_wait_new (self, ++self->versions_generation));

  /* Actions */
  adw_preferences_group_set_title (actions, _("Actions"));
  nuvashalauncher_preferences_search_add_row (actions_group,
    instance_settings_button_row (actions, _("Duplicate"), NULL,
                "edit-copy-symbolic", G_CALLBACK (on_duplicate_clicked), self));
  nuvashalauncher_preferences_search_add_row (actions_group,
    instance_settings_button_row (actions, _("Open folder"), NULL,
                "folder-symbolic", G_CALLBACK (on_open_folder_clicked),
                self));
  nuvashalauncher_preferences_search_add_row (actions_group,
    instance_settings_button_row (actions, _("Export modpack"),
                NULL,
                "export-symbolic", G_CALLBACK (on_export_clicked), self));
  nuvashalauncher_preferences_search_add_row (actions_group,
    instance_settings_button_row (actions, _("Delete instance"),
                NULL, "user-trash-symbolic",
                G_CALLBACK (on_delete_clicked), self));

  adw_preferences_page_add (ADW_PREFERENCES_PAGE (page),
                            general);
  adw_preferences_page_add (ADW_PREFERENCES_PAGE (page),
                            minecraft);
  adw_preferences_page_add (ADW_PREFERENCES_PAGE (page),
                            java);
  adw_preferences_page_add (ADW_PREFERENCES_PAGE (page),
                            window_group_widget);
  adw_preferences_page_add (ADW_PREFERENCES_PAGE (page),
                            perf_group_widget);
  adw_preferences_page_add (ADW_PREFERENCES_PAGE (page),
                            actions);

  return GTK_WIDGET (page);
}
