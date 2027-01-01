/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Settings page construction for NuvashaLauncherInstancePage. */
#include "config.h"
#include "instance-page-settings-private.h"
#include "util/i18n.h"
#include "java/java.h"
#include "launcher/launcher.h"
#include "loaders/loader-patches.h"
#include "minecraft/minecraft-versions.h"
#include "util/fs.h"
#include "util/task.h"
#include <errno.h>

#include "widgets/version-row.h"
#include "widgets/settings-controls.h"

/* ---------------------------------------------------------- *
 * The five pages
 * ---------------------------------------------------------- */

static void rebuild_patches_list (NuvashaLauncherInstancePage *self);

static void
on_remove_patch_response (AdwAlertDialog *dialog, const char *response, gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);
  if (!g_str_equal (response, "delete") || self->instance == NULL)
    return;

  const char *path = g_object_get_data (G_OBJECT (dialog), "patch-path");
  g_autofree char *directory = instance_string (self->instance, "directory");
  g_autofree char *parent = g_path_get_dirname (path);
  g_autofree char *patches = g_build_filename (directory, NUVASHALAUNCHER_PATCHES_SUBDIR, NULL);
  g_autoptr (GError) error = NULL;
  if (g_str_equal (parent, patches) && !nuvashalauncher_fs_unlink (path, &error))
    instance_page_show_error (self, error);
  rebuild_patches_list (self);
}

static void
on_remove_patch_clicked (GtkButton *button, gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);
  const char *path = g_object_get_data (G_OBJECT (button), "patch-path");
  g_autofree char *name = g_path_get_basename (path);
  g_autofree char *body = g_strdup_printf (_("The patch file “%s” will be permanently deleted."), name);
  AdwAlertDialog *dialog = nuvashalauncher_ui_delete_dialog_new (_("Delete Patch?"), body);
  g_object_set_data_full (G_OBJECT (dialog), "patch-path", g_strdup (path), g_free);
  g_signal_connect_object (dialog, "response", G_CALLBACK (on_remove_patch_response), self, 0);
  adw_dialog_present (ADW_DIALOG (dialog), GTK_WIDGET (button));
}

static void
on_add_patch_copied (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer user_data)
{
  g_autoptr (NuvashaLauncherInstancePage) self = user_data;
  g_autoptr (GError) error = NULL;
  if (!g_task_propagate_boolean (G_TASK (result), &error))
    {
      if (self->instance != NULL && !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        instance_page_show_error (self, error);
      return;
    }
  if (self->instance != NULL && self->patches_row != NULL)
    rebuild_patches_list (self);
}

typedef struct {
  char *from;
  char *to;
  gboolean replace;
} PatchCopy;

static void
patch_copy_free (gpointer data)
{
  PatchCopy *paths = data;
  g_free (paths->from);
  g_free (paths->to);
  g_free (paths);
}

static void
copy_patch_thread (GTask *task, gpointer source G_GNUC_UNUSED, gpointer data, GCancellable *cancel)
{
  PatchCopy *paths = data;
  g_autoptr (GError) error = NULL;
  g_autofree char *parent = g_path_get_dirname (paths->to);
  g_autofree char *stage = g_build_filename (parent, ".patch-XXXXXX", NULL);
  if (g_mkdtemp (stage) == NULL)
    {
      g_task_return_new_error (task, G_IO_ERROR, g_io_error_from_errno (errno),
                               "Cannot prepare patch in %s", parent);
      return;
    }
  g_autofree char *tmp = g_build_filename (stage, "patch", NULL);
  g_autoptr (GFile) src = g_file_new_for_path (paths->from);
  g_autoptr (GFile) dst = g_file_new_for_path (tmp);
  if (g_file_copy (src, dst, G_FILE_COPY_NONE, cancel, NULL, NULL, &error) &&
      !g_cancellable_set_error_if_cancelled (cancel, &error))
    {
      if (paths->replace)
        nuvashalauncher_fs_rename (tmp, paths->to, &error);
      else
        nuvashalauncher_fs_rename_new (tmp, paths->to, &error);
    }
  nuvashalauncher_fs_remove_tree (stage);
  if (error != NULL)
    g_task_return_error (task, g_steal_pointer (&error));
  else
    g_task_return_boolean (task, TRUE);
}

static void
copy_patch (NuvashaLauncherInstancePage *self, PatchCopy *paths)
{
  nuvashalauncher_task_scope_run_worker (
    nuvashalauncher_task_scope_new (NULL, self->patch_cancel, on_add_patch_copied, g_object_ref (self)),
    copy_patch_thread, paths, patch_copy_free);
}

static void
on_replace_patch (AdwAlertDialog *dialog, const char *response, NuvashaLauncherInstancePage *self)
{
  if (g_str_equal (response, "replace") && self->instance != NULL)
    copy_patch (self, g_object_steal_data (G_OBJECT (dialog), "paths"));
}

static void
on_add_patch_chosen (GObject *source, GAsyncResult *result, gpointer user_data)
{
  g_autoptr (NuvashaLauncherInstancePage) self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);
  g_autoptr (GError) error = NULL;
  g_autoptr (GFile) file =
    gtk_file_dialog_open_finish (GTK_FILE_DIALOG (source), result, &error);

  if (file == NULL)
    {
      instance_page_report_chooser_error (self, error);
      return;
    }

  if (self->instance == NULL)
    return;

  g_autofree char *src_path = g_file_get_path (file);
  g_autofree char *directory = instance_string (self->instance, "directory");
  if (src_path == NULL || directory == NULL)
    return;

  g_autofree char *patches_dir =
    g_build_filename (directory, NUVASHALAUNCHER_PATCHES_SUBDIR, NULL);
  if (!nuvashalauncher_fs_make_directory (patches_dir, 0755, &error))
    {
      instance_page_show_error (self, error);
      return;
    }

  g_autofree char *base = g_path_get_basename (src_path);
  g_autofree char *dest_path = g_build_filename (patches_dir, base, NULL);
  PatchCopy *paths = g_new0 (PatchCopy, 1);
  paths->from = g_steal_pointer (&src_path);
  paths->to = g_steal_pointer (&dest_path);
  if (!g_file_test (paths->to, G_FILE_TEST_EXISTS | G_FILE_TEST_IS_SYMLINK))
    {
      copy_patch (self, paths);
      return;
    }

  paths->replace = TRUE;
  g_autofree char *body = g_strdup_printf (_("The existing patch at “%s” will be overwritten."), paths->to);
  AdwAlertDialog *dialog = nuvashalauncher_ui_action_dialog (
    _("Replace Patch?"), body, "replace", _("Replace"), ADW_RESPONSE_DESTRUCTIVE);
  g_object_set_data_full (G_OBJECT (dialog), "paths", paths, patch_copy_free);
  g_signal_connect_object (dialog, "response", G_CALLBACK (on_replace_patch), self, 0);
  adw_dialog_present (ADW_DIALOG (dialog), GTK_WIDGET (self));
}

static void
on_add_patch_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);
  g_autoptr (GtkFileDialog) dialog = gtk_file_dialog_new ();
  g_autoptr (GtkFileFilter) filter = gtk_file_filter_new ();
  g_autoptr (GListStore) filters = g_list_store_new (GTK_TYPE_FILE_FILTER);

  gtk_file_dialog_set_title (dialog, _("Add Patch File"));
  gtk_file_filter_set_name (filter, _("JSON patches (*.json)"));
  gtk_file_filter_add_suffix (filter, "json");
  g_list_store_append (filters, filter);
  gtk_file_dialog_set_filters (dialog, G_LIST_MODEL (filters));

  GtkRoot *root = gtk_widget_get_root (GTK_WIDGET (self));
  gtk_file_dialog_open (dialog, GTK_IS_WINDOW (root) ? GTK_WINDOW (root) : NULL,
                        NULL, on_add_patch_chosen, g_object_ref (self));
}

static void
on_open_patches_folder_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);
  g_autofree char *directory = instance_string (self->instance, "directory");
  if (directory == NULL || directory[0] == '\0')
    return;

  g_autofree char *patches_dir =
    g_build_filename (directory, NUVASHALAUNCHER_PATCHES_SUBDIR, NULL);
  nuvashalauncher_fs_make_directory (patches_dir, 0755, NULL);

  g_autoptr (GFile) file = g_file_new_for_path (patches_dir);
  g_autoptr (GtkFileLauncher) launcher = gtk_file_launcher_new (file);
  GtkRoot *root = gtk_widget_get_root (GTK_WIDGET (self));
  gtk_file_launcher_launch (launcher, GTK_IS_WINDOW (root) ? GTK_WINDOW (root) : NULL,
                            NULL, NULL, NULL);
}

static void
rebuild_patches_list (NuvashaLauncherInstancePage *self)
{
  if (self->patches_row == NULL)
    return;

  if (self->patch_child_rows != NULL)
    {
      for (guint i = 0; i < self->patch_child_rows->len; i++)
        adw_expander_row_remove (self->patches_row,
                                 GTK_WIDGET (g_ptr_array_index (self->patch_child_rows, i)));
      g_ptr_array_set_size (self->patch_child_rows, 0);
    }
  else
    {
      self->patch_child_rows = g_ptr_array_new ();
    }

  g_autofree char *directory = instance_string (self->instance, "directory");
  g_autoptr (GPtrArray) patches = nuvashalauncher_loader_patches_list (directory);

  g_autofree char *subtitle = patches->len > 0
    ? g_strdup_printf (ngettext ("%u patch active", "%u patches active", patches->len),
                       patches->len)
    : g_strdup (_("Override or replace the mod loader with Prism/MultiMC JSON patches"));
  adw_expander_row_set_subtitle (self->patches_row, subtitle);
  adw_expander_row_set_enable_expansion (self->patches_row, patches->len > 0);

  for (guint i = 0; i < patches->len; i++)
    {
      NuvashaLauncherPatchInfo *info = g_ptr_array_index (patches, i);
      GtkWidget *row = adw_action_row_new ();
      adw_preferences_row_set_use_markup (ADW_PREFERENCES_ROW (row), FALSE);
      adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row),
                                     info->name != NULL ? info->name : info->uid);
      if (info->version != NULL && info->version[0] != '\0')
        adw_action_row_set_subtitle (ADW_ACTION_ROW (row), info->version);
      else if (info->uid != NULL)
        adw_action_row_set_subtitle (ADW_ACTION_ROW (row), info->uid);

      GtkWidget *remove_btn = gtk_button_new_from_icon_name ("user-trash-symbolic");
      gtk_widget_set_valign (remove_btn, GTK_ALIGN_CENTER);
      nuvashalauncher_ui_prepare_icon_button (remove_btn, _("Remove Patch"));
      g_object_set_data_full (G_OBJECT (remove_btn), "patch-path",
                              g_strdup (info->path), g_free);
      g_signal_connect_object (remove_btn, "clicked",
                               G_CALLBACK (on_remove_patch_clicked), self, 0);
      adw_action_row_add_suffix (ADW_ACTION_ROW (row), remove_btn);

      adw_expander_row_add_row (self->patches_row, row);
      g_ptr_array_add (self->patch_child_rows, row);
    }
}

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

static void
rebuild_account_row (NuvashaLauncherInstancePage *self)
{
  if (self->account_row == NULL || self->instance == NULL)
    return;

  NuvashaLauncherAccounts *accounts =
    self->launcher != NULL ? nuvashalauncher_launcher_get_accounts (self->launcher) : NULL;
  g_autoptr (GtkStringList) model = gtk_string_list_new (NULL);
  GPtrArray *ids = g_ptr_array_new_with_free_func (g_free);
  g_autofree char *bound_id = instance_string (self->instance, "account-id");
  guint selected = 0;

  gtk_string_list_append (model, _("Use active account"));

  if (accounts != NULL)
    {
      GPtrArray *list = nuvashalauncher_accounts_list (accounts);
      for (guint i = 0; list != NULL && i < list->len; i++)
        {
          NuvashaLauncherAccount *acc = g_ptr_array_index (list, i);
          g_autofree char *label = g_strdup_printf (
            "%s (%s)",
            acc->name != NULL ? acc->name : "",
            acc->type == NUVASHALAUNCHER_ACCOUNT_MICROSOFT ? _("Microsoft") : _("Offline"));
          gtk_string_list_append (model, label);
          g_ptr_array_add (ids, g_strdup (acc->id));
          if (bound_id != NULL && g_strcmp0 (bound_id, acc->id) == 0)
            selected = ids->len;
        }
    }

  self->account_row_syncing = TRUE;
  g_object_set_data_full (G_OBJECT (self->account_row), "nuvashalauncher-account-ids",
                          ids, (GDestroyNotify) g_ptr_array_unref);
  adw_combo_row_set_model (self->account_row, G_LIST_MODEL (model));
  adw_combo_row_set_selected (self->account_row, selected);
  self->account_row_syncing = FALSE;
}

static void
on_accounts_changed_for_settings (NuvashaLauncherAccounts *accounts G_GNUC_UNUSED,
                                  gpointer user_data)
{
  rebuild_account_row (NUVASHALAUNCHER_INSTANCE_PAGE (user_data));
}

static void
setup_window_section (NuvashaLauncherInstancePage *self,
                      GtkBuilder                  *builder,
                      gpointer                     search_state)
{
  AdwPreferencesGroup *window_group_widget =
    ADW_PREFERENCES_GROUP (gtk_builder_get_object (builder, "window_group"));
  gpointer window_search_group =
    nuvashalauncher_preferences_search_add_group (search_state, window_group_widget);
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

  ctrl->width_row = ADW_SPIN_ROW (gtk_builder_get_object (builder, "width_row"));
  gtk_adjustment_set_upper (adw_spin_row_get_adjustment (ctrl->width_row),
                            NUVASHALAUNCHER_SETTINGS_MAX_GAME_WIDTH);
  gtk_adjustment_set_lower (adw_spin_row_get_adjustment (ctrl->width_row),
                            NUVASHALAUNCHER_SETTINGS_MIN_GAME_WIDTH);
  adw_spin_row_set_value (ctrl->width_row, (double) shown_width);

  ctrl->height_row = ADW_SPIN_ROW (gtk_builder_get_object (builder, "height_row"));
  gtk_adjustment_set_upper (adw_spin_row_get_adjustment (ctrl->height_row),
                            NUVASHALAUNCHER_SETTINGS_MAX_GAME_HEIGHT);
  gtk_adjustment_set_lower (adw_spin_row_get_adjustment (ctrl->height_row),
                            NUVASHALAUNCHER_SETTINGS_MIN_GAME_HEIGHT);
  adw_spin_row_set_value (ctrl->height_row, (double) shown_height);

  ctrl->fullscreen_row =
    ADW_SWITCH_ROW (gtk_builder_get_object (builder, "fullscreen_row"));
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

  nuvashalauncher_preferences_search_add_row (window_search_group, GTK_WIDGET (ctrl->width_row));
  nuvashalauncher_preferences_search_add_row (window_search_group, GTK_WIDGET (ctrl->height_row));
  nuvashalauncher_preferences_search_add_row (window_search_group, GTK_WIDGET (ctrl->fullscreen_row));
}

static void
setup_performance_section (NuvashaLauncherInstancePage *self,
                           GtkBuilder                  *builder,
                           gpointer                     search_state)
{
  AdwPreferencesGroup *perf_group_widget =
    ADW_PREFERENCES_GROUP (gtk_builder_get_object (builder, "performance_group"));
  gpointer perf_search_group =
    nuvashalauncher_preferences_search_add_group (search_state, perf_group_widget);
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

  ctrl->gpu_row = ADW_SWITCH_ROW (gtk_builder_get_object (builder, "gpu_row"));
  adw_switch_row_set_active (ctrl->gpu_row, shown_gpu);

  ctrl->gamemode_row =
    ADW_SWITCH_ROW (gtk_builder_get_object (builder, "gamemode_row"));
  if (!ctrl->has_gamemode)
    adw_action_row_set_subtitle (ADW_ACTION_ROW (ctrl->gamemode_row), _("Not installed"));
  adw_switch_row_set_active (ctrl->gamemode_row, shown_gamemode);
  gtk_widget_set_sensitive (GTK_WIDGET (ctrl->gamemode_row),
                            ctrl->has_gamemode || shown_gamemode);

  ctrl->mangohud_row =
    ADW_SWITCH_ROW (gtk_builder_get_object (builder, "mangohud_row"));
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

  nuvashalauncher_preferences_search_add_row (perf_search_group, GTK_WIDGET (ctrl->gpu_row));
  nuvashalauncher_preferences_search_add_row (perf_search_group, GTK_WIDGET (ctrl->gamemode_row));
  nuvashalauncher_preferences_search_add_row (perf_search_group, GTK_WIDGET (ctrl->mangohud_row));
}

static void
setup_actions_section (NuvashaLauncherInstancePage *self,
                       AdwPreferencesGroup         *actions,
                       gpointer                     actions_group)
{
  GtkWidget *modpack_action = instance_page_modpack_action_new (self);
  if (modpack_action != NULL)
    {
      adw_preferences_group_add (actions, modpack_action);
      nuvashalauncher_preferences_search_add_row (actions_group, modpack_action);
    }
  nuvashalauncher_preferences_search_add_row (actions_group,
    instance_settings_button_row (actions, _("Launch Offline…"),
                _("Start once in offline mode with a custom username"),
                "media-playback-start-symbolic", G_CALLBACK (on_launch_offline_clicked), self));
  nuvashalauncher_preferences_search_add_row (actions_group,
    instance_settings_button_row (actions, _("Create Shortcut"),
                _("Add a .desktop launcher to your application menu or desktop"),
                "insert-link-symbolic", G_CALLBACK (on_create_shortcut_clicked), self));
  nuvashalauncher_preferences_search_add_row (actions_group,
    instance_settings_button_row (actions, _("Duplicate"), NULL,
                "edit-copy-symbolic", G_CALLBACK (on_duplicate_clicked), self));
  nuvashalauncher_preferences_search_add_row (actions_group,
    instance_settings_button_row (actions, _("Open Folder"), NULL,
                "folder-symbolic", G_CALLBACK (on_open_folder_clicked),
                self));
  nuvashalauncher_preferences_search_add_row (actions_group,
    instance_settings_button_row (actions, _("Export Modpack"),
                NULL,
                "export-symbolic", G_CALLBACK (on_export_clicked), self));
  nuvashalauncher_preferences_search_add_row (actions_group,
    instance_settings_button_row (actions, _("Delete Instance"),
                NULL, "user-trash-symbolic",
                G_CALLBACK (on_delete_clicked), self));
}

GtkWidget *
create_settings_page (NuvashaLauncherInstancePage *self)
{
  g_autoptr (GtkBuilder) builder = gtk_builder_new_from_resource (
    NUVASHALAUNCHER_RESOURCE_PATH "/ui/instance-settings-page.ui");
  AdwPreferencesPage *page =
    ADW_PREFERENCES_PAGE (gtk_builder_get_object (builder, "page"));
  g_autofree char *name = instance_string (self->instance, "name");
  g_autofree char *directory = instance_string (self->instance, "directory");
  g_autofree char *minecraft_version =
    instance_string (self->instance, "minecraft-version");
  g_autofree char *loader_version =
    instance_string (self->instance, "loader-version");
  g_autofree char *jvm_args = instance_string (self->instance, "jvm-args");
  g_autofree char *java_path =
    instance_string (self->instance, "java-path");
  AdwEntryRow *name_row =
    ADW_ENTRY_ROW (gtk_builder_get_object (builder, "name_row"));
  GtkWidget *version_row = GTK_WIDGET (nuvashalauncher_version_row_new ());
  AdwEntryRow *jvm_args_row =
    ADW_ENTRY_ROW (gtk_builder_get_object (builder, "jvm_args_row"));
  AdwPreferencesGroup *general =
    ADW_PREFERENCES_GROUP (gtk_builder_get_object (builder, "general_group"));
  AdwPreferencesGroup *minecraft =
    ADW_PREFERENCES_GROUP (gtk_builder_get_object (builder, "minecraft_group"));
  AdwPreferencesGroup *java =
    ADW_PREFERENCES_GROUP (gtk_builder_get_object (builder, "java_group"));
  AdwPreferencesGroup *actions =
    ADW_PREFERENCES_GROUP (gtk_builder_get_object (builder, "actions_group"));
  gpointer search_state = nuvashalauncher_preferences_search_attach (page);
  gpointer general_group;
  gpointer minecraft_group;
  gpointer java_group;
  gpointer actions_group;

  general_group = nuvashalauncher_preferences_search_add_group (search_state, general);
  minecraft_group = nuvashalauncher_preferences_search_add_group (search_state, minecraft);
  java_group = nuvashalauncher_preferences_search_add_group (search_state, java);
  actions_group = nuvashalauncher_preferences_search_add_group (search_state, actions);

  GtkWidget *change_icon = NULL;

  /* General */
  adw_entry_row_set_max_length (name_row, NUVASHALAUNCHER_INSTANCE_MAX_NAME_CHARS);
  gtk_editable_set_text (GTK_EDITABLE (name_row), name);
  g_signal_connect_object (name_row, "apply", G_CALLBACK (instance_settings_on_name_apply), self, 0);
  nuvashalauncher_preferences_search_add_row (general_group, GTK_WIDGET (name_row));

  self->icon_row = ADW_ACTION_ROW (gtk_builder_get_object (builder, "icon_row"));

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
  nuvashalauncher_preferences_search_add_row (general_group, GTK_WIDGET (self->icon_row));
  instance_settings_update_icon_row (self);

  /* Directory: where the files are. Pressing the button moves every file
     to another folder, which is the only thing the row does. */
  self->directory_row = ADW_ACTION_ROW (gtk_builder_get_object (builder, "directory_row"));

  self->directory_change = GTK_BUTTON (instance_settings_path_button (
    directory, &self->directory_path_label));
  gtk_widget_set_valign (GTK_WIDGET (self->directory_change), GTK_ALIGN_CENTER);
  nuvashalauncher_ui_prepare_icon_button (GTK_WIDGET (self->directory_change),
                                          _("Change the Directory"));
  g_signal_connect_object (self->directory_change, "clicked",
                           G_CALLBACK (on_change_directory_clicked), self, 0);

  self->directory_spinner =
    ADW_SPINNER (gtk_builder_get_object (builder, "directory_spinner"));

  adw_action_row_add_suffix (ADW_ACTION_ROW (self->directory_row),
                             GTK_WIDGET (self->directory_change));
  adw_action_row_set_activatable_widget (ADW_ACTION_ROW (self->directory_row),
                                         GTK_WIDGET (self->directory_change));
  nuvashalauncher_preferences_search_add_row (general_group, GTK_WIDGET (self->directory_row));
  update_directory_row (self);

  /* Account binding: default uses the globally active account. */
  {
    NuvashaLauncherAccounts *accounts =
      self->launcher != NULL ? nuvashalauncher_launcher_get_accounts (self->launcher) : NULL;
    AdwComboRow *account_row = ADW_COMBO_ROW (adw_combo_row_new ());

    adw_preferences_row_set_title (ADW_PREFERENCES_ROW (account_row), _("Account"));
    adw_action_row_set_subtitle (ADW_ACTION_ROW (account_row),
                                 _("Account used when launching this instance"));
    self->account_row = account_row;
    rebuild_account_row (self);
    g_signal_connect_object (account_row, "notify::selected",
                             G_CALLBACK (instance_settings_on_account_selected), self, 0);
    if (accounts != NULL)
      g_signal_connect_object (accounts, "changed",
                               G_CALLBACK (on_accounts_changed_for_settings), self, 0);
    adw_preferences_group_add (general, GTK_WIDGET (account_row));
    nuvashalauncher_preferences_search_add_row (general_group, GTK_WIDGET (account_row));
  }

  /* Minecraft: the list of versions comes from Mojang's manifest,
   * fetched as the page is built. The version this instance runs stays
   * in the list even when the filter would hide its type. */
  self->minecraft_version_row = version_row;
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

  {
    AdwExpanderRow *patches_row = ADW_EXPANDER_ROW (adw_expander_row_new ());
    adw_preferences_row_set_title (ADW_PREFERENCES_ROW (patches_row), _("Custom Patches"));

    GtkWidget *add_btn = gtk_button_new_from_icon_name ("list-add-symbolic");
    gtk_widget_set_valign (add_btn, GTK_ALIGN_CENTER);
    nuvashalauncher_ui_prepare_icon_button (add_btn, _("Add Patch File"));
    g_signal_connect_object (add_btn, "clicked",
                             G_CALLBACK (on_add_patch_clicked), self, 0);
    adw_expander_row_add_suffix (patches_row, add_btn);

    GtkWidget *open_btn = gtk_button_new_from_icon_name ("folder-symbolic");
    gtk_widget_set_valign (open_btn, GTK_ALIGN_CENTER);
    nuvashalauncher_ui_prepare_icon_button (open_btn, _("Open Patches Folder"));
    g_signal_connect_object (open_btn, "clicked",
                             G_CALLBACK (on_open_patches_folder_clicked), self, 0);
    adw_expander_row_add_suffix (patches_row, open_btn);

    self->patches_row = patches_row;
    rebuild_patches_list (self);
    adw_preferences_group_add (minecraft, GTK_WIDGET (patches_row));
    nuvashalauncher_preferences_search_add_row (minecraft_group, GTK_WIDGET (patches_row));
  }

  /* Java: downloader row above the detected installations picker. */
  GtkWidget *java_row = GTK_WIDGET (nuvashalauncher_java_row_new ());
  AdwActionRow *java_downloader_row =
    ADW_ACTION_ROW (gtk_builder_get_object (builder, "java_downloader_row"));
  GtkWidget *java_downloader_open =
    GTK_WIDGET (gtk_builder_get_object (builder, "java_downloader_open"));

  g_signal_connect_object (java_downloader_open, "clicked",
                           G_CALLBACK (instance_settings_on_java_downloader_open_clicked), self, 0);
  nuvashalauncher_preferences_search_add_row (java_group, GTK_WIDGET (java_downloader_row));

  g_signal_connect_object (java_row, "notify::selected",
                           G_CALLBACK (instance_settings_on_java_selected), self, 0);
  /* Known before the scan lands, so the first fill already names the
     runtime the automatic choice stands for and leaves it out of the
     list. The required version is not known yet and is set once the
     manifest loads. */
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
  GtkAdjustment *memory =
    GTK_ADJUSTMENT (gtk_builder_get_object (builder, "memory_adjustment"));
  gtk_adjustment_set_upper (memory, nuvashalauncher_settings_get_max_memory_mib ());
  gtk_adjustment_set_lower (memory, NUVASHALAUNCHER_SETTINGS_MIN_MEMORY_MIB);
  gtk_adjustment_set_value (memory, memory_mib);
  AdwSpinRow *memory_row =
    ADW_SPIN_ROW (gtk_builder_get_object (builder, "memory_row"));
  g_signal_connect_object (memory, "value-changed",
                           G_CALLBACK (instance_settings_on_memory_changed), self, 0);
  adw_preferences_group_add (java, GTK_WIDGET (memory_row));
  nuvashalauncher_preferences_search_add_row (java_group, GTK_WIDGET (memory_row));

  guint min_memory_mib = 0;
  g_object_get (self->instance, "min-memory-mib", &min_memory_mib, NULL);
  if (min_memory_mib == 0)
    min_memory_mib = nuvashalauncher_settings_get_default_min_memory_mib (self->settings);
  if (min_memory_mib > memory_mib)
    min_memory_mib = memory_mib;
  GtkAdjustment *min_memory =
    GTK_ADJUSTMENT (gtk_builder_get_object (builder, "min_memory_adjustment"));
  self->min_memory_adjustment = min_memory;
  gtk_adjustment_set_upper (min_memory, memory_mib);
  gtk_adjustment_set_value (min_memory, min_memory_mib);
  AdwSpinRow *min_memory_row =
    ADW_SPIN_ROW (gtk_builder_get_object (builder, "min_memory_row"));
  g_signal_connect_object (min_memory, "value-changed",
                           G_CALLBACK (instance_settings_on_min_memory_changed), self, 0);
  adw_preferences_group_add (java, GTK_WIDGET (min_memory_row));
  nuvashalauncher_preferences_search_add_row (java_group, GTK_WIDGET (min_memory_row));

  guint permgen_mib = 0;
  g_object_get (self->instance, "permgen-mib", &permgen_mib, NULL);
  if (permgen_mib == 0)
    permgen_mib = nuvashalauncher_settings_get_default_permgen_mib (self->settings);
  GtkAdjustment *permgen =
    GTK_ADJUSTMENT (gtk_builder_get_object (builder, "permgen_adjustment"));
  gtk_adjustment_set_upper (permgen, NUVASHALAUNCHER_SETTINGS_MAX_PERMGEN_MIB);
  gtk_adjustment_set_value (permgen, permgen_mib);
  AdwSpinRow *permgen_row =
    ADW_SPIN_ROW (gtk_builder_get_object (builder, "permgen_row"));
  self->permgen_row = GTK_WIDGET (permgen_row);
  if (self->required_java >= 8)
    gtk_widget_set_visible (self->permgen_row, FALSE);
  g_signal_connect_object (permgen, "value-changed",
                           G_CALLBACK (instance_settings_on_permgen_changed), self, 0);
  adw_preferences_group_add (java, GTK_WIDGET (permgen_row));
  nuvashalauncher_preferences_search_add_row (java_group, GTK_WIDGET (permgen_row));

  gtk_editable_set_text (GTK_EDITABLE (jvm_args_row), jvm_args);
  g_signal_connect_object (jvm_args_row, "apply", G_CALLBACK (instance_settings_on_jvm_args_apply),
                           self, 0);
  adw_preferences_group_add (java, GTK_WIDGET (jvm_args_row));
  nuvashalauncher_preferences_search_add_row (java_group, GTK_WIDGET (jvm_args_row));

  /* Window & Performance (pre-filled from global defaults until edited). */
  setup_window_section (self, builder, search_state);
  setup_performance_section (self, builder, search_state);

  /* The Java row's compatibility warning needs the javaVersion field of
   * the instance's version document; fetching is offline-friendly via
   * the cache. */
  self->versions_operation = nuvashalauncher_version_manifest_fetch_async (
    NUVASHALAUNCHER_VERSION_MANIFEST_URL, instance_settings_on_manifest_loaded,
    instance_settings_version_wait_new (self, ++self->versions_generation));

  /* Actions */
  setup_actions_section (self, actions, actions_group);

  return GTK_WIDGET (g_object_ref (page));
}


void
instance_page_reload_pack_components (NuvashaLauncherInstancePage *self)
{
  if (self->minecraft_version_row == NULL || self->loader_row == NULL)
    return;

  g_autofree char *minecraft_version = instance_string (self->instance, "minecraft-version");
  g_clear_pointer (&self->loader_version, g_free);
  g_object_get (self->instance, "loader", &self->loader,
                "loader-version", &self->loader_version, NULL);

  nuvashalauncher_version_row_load (NUVASHALAUNCHER_VERSION_ROW (self->minecraft_version_row),
                                    self->settings, minecraft_version);
  nuvashalauncher_loader_row_load (self->loader_row, self->settings, self->loader,
                                  self->loader_version, minecraft_version);

  if (self->versions_operation != NULL)
    {
      nuvashalauncher_task_scope_cancel (self->versions_operation);
      g_clear_pointer (&self->versions_operation, nuvashalauncher_task_scope_unref);
    }
  self->versions_operation = nuvashalauncher_version_manifest_fetch_async (
    NUVASHALAUNCHER_VERSION_MANIFEST_URL, instance_settings_on_manifest_loaded,
    instance_settings_version_wait_new (self, ++self->versions_generation));
}
