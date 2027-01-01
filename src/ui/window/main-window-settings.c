/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Application preferences dialog implemented as an AdwPreferencesDialog
 * composite template (ui/preferences-dialog.ui) bound declaratively to
 * NuvashaLauncherSettings via g_object_bind_property(). */

#include "config.h"
#include "main-window-private.h"
#include "dialogs/java-downloader-dialog.h"
#include "download/cache.h"
#include "util/i18n.h"
#include "util/task.h"
#include "widgets/settings-controls.h"
#include "widgets/ui-feedback.h"

#define NUVASHALAUNCHER_TYPE_PREFERENCES_DIALOG (nuvashalauncher_preferences_dialog_get_type ())
G_DECLARE_FINAL_TYPE (NuvashaLauncherPreferencesDialog, nuvashalauncher_preferences_dialog,
                      NUVASHALAUNCHER, PREFERENCES_DIALOG, AdwPreferencesDialog)

struct _NuvashaLauncherPreferencesDialog
{
  AdwPreferencesDialog parent_instance;

  GtkAdjustment *ram_adjustment;
  GtkAdjustment *min_ram_adjustment;
  GtkAdjustment *permgen_adjustment;
  GtkAdjustment *width_adjustment;
  GtkAdjustment *height_adjustment;
  AdwPreferencesGroup *mods_group;
  AdwPasswordEntryRow *curseforge_key_row;
  AdwActionRow *key_warning;
  AdwActionRow *memory_warning;
  GtkButton *retry_memory;
  GtkButton *retry_key;
  GtkButton *forget_key;
  NuvashaLauncherSettings *settings;
  AdwComboRow *cache_expiration_row;
  AdwComboRow *paste_service_row;
  AdwEntryRow *jvm_row;
  AdwSwitchRow *hide_on_launch_row;
  AdwSwitchRow *show_logs_on_crash_row;
  AdwSwitchRow *unstable_versions_row;
  AdwSwitchRow *unstable_loaders_row;
  AdwSwitchRow *unstable_updates_row;
  AdwSwitchRow *export_metadata_row;
  AdwSwitchRow *cache_api_row;
  AdwSwitchRow *fullscreen_row;
  AdwSwitchRow *gpu_row;
  AdwSwitchRow *gamemode_row;
  AdwSwitchRow *mangohud_row;
  AdwSpinRow *limit_row;
  AdwSpinRow *ram_row;
  AdwSpinRow *min_ram_row;
  AdwSpinRow *permgen_row;
  AdwSpinRow *width_row;
  AdwSpinRow *height_row;
  GtkButton *clear_cache_button;
  AdwComboRow *java_provider_row;
  GtkButton *java_downloader_button;
};

G_DEFINE_FINAL_TYPE (NuvashaLauncherPreferencesDialog,
                     nuvashalauncher_preferences_dialog,
                     ADW_TYPE_PREFERENCES_DIALOG)

static void
nuvashalauncher_preferences_dialog_dispose (GObject *object)
{
  g_clear_object (&NUVASHALAUNCHER_PREFERENCES_DIALOG (object)->settings);
  gtk_widget_dispose_template (GTK_WIDGET (object), NUVASHALAUNCHER_TYPE_PREFERENCES_DIALOG);
  G_OBJECT_CLASS (nuvashalauncher_preferences_dialog_parent_class)->dispose (object);
}

static void
nuvashalauncher_preferences_dialog_class_init (NuvashaLauncherPreferencesDialogClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  object_class->dispose = nuvashalauncher_preferences_dialog_dispose;

  gtk_widget_class_set_template_from_resource (
    widget_class, NUVASHALAUNCHER_RESOURCE_PATH "/ui/preferences-dialog.ui");
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherPreferencesDialog, ram_adjustment);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherPreferencesDialog, min_ram_adjustment);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherPreferencesDialog, permgen_adjustment);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherPreferencesDialog, width_adjustment);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherPreferencesDialog, height_adjustment);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherPreferencesDialog, mods_group);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherPreferencesDialog, key_warning);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherPreferencesDialog, memory_warning);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherPreferencesDialog, retry_memory);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherPreferencesDialog, retry_key);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherPreferencesDialog, forget_key);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherPreferencesDialog, curseforge_key_row);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherPreferencesDialog, cache_expiration_row);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherPreferencesDialog, paste_service_row);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherPreferencesDialog, jvm_row);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherPreferencesDialog, hide_on_launch_row);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherPreferencesDialog, show_logs_on_crash_row);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherPreferencesDialog, unstable_versions_row);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherPreferencesDialog, unstable_loaders_row);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherPreferencesDialog, unstable_updates_row);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherPreferencesDialog, export_metadata_row);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherPreferencesDialog, cache_api_row);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherPreferencesDialog, fullscreen_row);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherPreferencesDialog, gpu_row);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherPreferencesDialog, gamemode_row);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherPreferencesDialog, mangohud_row);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherPreferencesDialog, limit_row);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherPreferencesDialog, ram_row);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherPreferencesDialog, min_ram_row);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherPreferencesDialog, permgen_row);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherPreferencesDialog, width_row);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherPreferencesDialog, height_row);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherPreferencesDialog, clear_cache_button);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherPreferencesDialog, java_provider_row);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherPreferencesDialog, java_downloader_button);
}

static void
nuvashalauncher_preferences_dialog_init (NuvashaLauncherPreferencesDialog *self)
{
  gtk_widget_init_template (GTK_WIDGET (self));
}

static const NuvashaLauncherSettingsCacheExpiration cache_expirations[] = {
  NUVASHALAUNCHER_SETTINGS_CACHE_EXPIRATION_1_HOUR,
  NUVASHALAUNCHER_SETTINGS_CACHE_EXPIRATION_6_HOURS,
  NUVASHALAUNCHER_SETTINGS_CACHE_EXPIRATION_1_DAY,
  NUVASHALAUNCHER_SETTINGS_CACHE_EXPIRATION_7_DAYS
};

static const char *const paste_services[] = { "mclogs", "0x0st", "dpaste" };

static void
on_cache_expiration_selected (GObject *object,
                              GParamSpec *pspec G_GNUC_UNUSED,
                              gpointer user_data)
{
  NuvashaLauncherMainWindow *self = NUVASHALAUNCHER_MAIN_WINDOW (user_data);
  AdwComboRow *row = ADW_COMBO_ROW (object);
  guint selected = adw_combo_row_get_selected (row);
  g_autoptr (GError) error = NULL;

  if (self->model == NULL || self->model->settings == NULL ||
      selected >= G_N_ELEMENTS (cache_expirations) ||
      cache_expirations[selected] == nuvashalauncher_settings_get_cache_expiration (self->model->settings))
    return;

  if (!nuvashalauncher_settings_set_cache_expiration (self->model->settings, cache_expirations[selected], &error))
    {
      NuvashaLauncherSettingsCacheExpiration current =
        nuvashalauncher_settings_get_cache_expiration (self->model->settings);
      guint current_index = 0;

      for (guint i = 0; i < G_N_ELEMENTS (cache_expirations); i++)
        if (cache_expirations[i] == current)
          current_index = i;
      adw_combo_row_set_selected (row, current_index);
      nuvashalauncher_ui_show_error (GTK_WIDGET (row), _("Error"), error);
    }
}

static void
on_cache_cleared (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                  gpointer user_data)
{
  g_autoptr (NuvashaLauncherMainWindow) self = user_data;
  g_autoptr (GError) error = NULL;
  gboolean success = g_task_propagate_boolean (G_TASK (result), &error);

  if (success)
    {
      if (self->ui.toast_overlay != NULL)
        nuvashalauncher_ui_show_toast (GTK_WIDGET (self),
                                       GTK_WIDGET (self->ui.toast_overlay),
                                       _("Cache cleared"));
    }
  else
    nuvashalauncher_ui_show_error (GTK_WIDGET (self), _("Cache cleanup failed"), error);
}

static void
on_clear_cache_confirmed (GObject *source, GAsyncResult *result,
                          gpointer user_data)
{
  NuvashaLauncherMainWindow *self = NUVASHALAUNCHER_MAIN_WINDOW (user_data);
  const char *response =
    adw_alert_dialog_choose_finish (ADW_ALERT_DIALOG (source), result);

  if (g_strcmp0 (response, "clear") != 0)
    {
      g_object_unref (self);
      return;
    }

  nuvashalauncher_task_scope_unref_when_done (
    nuvashalauncher_cache_clear_all_async (on_cache_cleared, self));
}

static void
on_clear_cache_clicked (GtkButton *button G_GNUC_UNUSED,
                        gpointer user_data)
{
  NuvashaLauncherMainWindow *self = NUVASHALAUNCHER_MAIN_WINDOW (user_data);
  AdwAlertDialog *alert = nuvashalauncher_ui_action_dialog (
    _("Clear cache?"), NULL,
    "clear", _("Clear"), ADW_RESPONSE_DESTRUCTIVE);
  adw_alert_dialog_choose (alert, GTK_WIDGET (self), NULL,
                           on_clear_cache_confirmed, g_object_ref (self));
}

static void
on_default_jvm_args_apply (AdwEntryRow *row, gpointer user_data)
{
  NuvashaLauncherMainWindow *self = NUVASHALAUNCHER_MAIN_WINDOW (user_data);
  const char *text = gtk_editable_get_text (GTK_EDITABLE (row));
  g_autoptr (GError) error = NULL;

  if (self->model == NULL || self->model->settings == NULL)
    return;

  if (g_strcmp0 (text, nuvashalauncher_settings_get_default_jvm_args (self->model->settings)) == 0)
    return;

  if (!nuvashalauncher_settings_set_default_jvm_args (self->model->settings, text, &error))
    {
      gtk_editable_set_text (
        GTK_EDITABLE (row),
        nuvashalauncher_settings_get_default_jvm_args (self->model->settings));
      nuvashalauncher_ui_show_error (GTK_WIDGET (row), _("Error"), error);
    }
}

static void
add_modpack_download_limits (AdwPreferencesGroup *group)
{
  g_autoptr (GSettings) settings = nuvashalauncher_settings_open_modpack_downloads ();
  const struct {
    const char *key;
    const char *title;
    const char *subtitle;
    guint default_value;
    guint max_value;
  } limits[] = {
    { NUVASHALAUNCHER_SETTINGS_MODPACK_FILE_LIMIT_KEY, _("Per-file limit (GiB)"),
      _("Maximum size of each file downloaded during a modpack installation."),
      NUVASHALAUNCHER_SETTINGS_DEFAULT_MODPACK_FILE_LIMIT_GIB,
      NUVASHALAUNCHER_SETTINGS_MAX_MODPACK_FILE_LIMIT_GIB },
    { NUVASHALAUNCHER_SETTINGS_MODPACK_EXTRACTION_LIMIT_KEY, _("Extraction limit (GiB)"),
      _("Maximum combined size of files unpacked from the .mrpack archive."),
      NUVASHALAUNCHER_SETTINGS_DEFAULT_MODPACK_EXTRACTION_LIMIT_GIB,
      NUVASHALAUNCHER_SETTINGS_MAX_MODPACK_EXTRACTION_LIMIT_GIB },
  };

  for (guint i = 0; i < G_N_ELEMENTS (limits); i++)
    {
      GtkAdjustment *adjustment = gtk_adjustment_new (
        limits[i].default_value, 1, limits[i].max_value, 2, 10, 0);
      AdwSpinRow *row = nuvashalauncher_settings_spin_row_new (limits[i].title, adjustment);
      adw_action_row_set_subtitle (ADW_ACTION_ROW (row), limits[i].subtitle);
      adw_preferences_group_add (group, GTK_WIDGET (row));
      if (settings != NULL)
        {
          g_settings_bind (settings, limits[i].key, adjustment, "value", G_SETTINGS_BIND_DEFAULT);
          g_settings_bind_writable (settings, limits[i].key, row, "sensitive", FALSE);
        }
      else
        gtk_widget_set_sensitive (GTK_WIDGET (row), FALSE);
    }
}

static void
on_java_downloader_open_clicked (GtkButton *button, gpointer user_data G_GNUC_UNUSED)
{
  NuvashaLauncherJavaDownloaderDialog *dialog =
    nuvashalauncher_java_downloader_dialog_new (NULL, 0);

  adw_dialog_present (ADW_DIALOG (dialog), GTK_WIDGET (button));
}

static void
configure_optional_tool_row (AdwSwitchRow *row,
                             const char   *binary_name,
                             gboolean      active)
{
  g_autofree char *bin = g_find_program_in_path (binary_name);

  if (bin == NULL)
    {
      adw_action_row_set_subtitle (ADW_ACTION_ROW (row), _("Not installed"));
      if (!active)
        gtk_widget_set_sensitive (GTK_WIDGET (row), FALSE);
    }
}

static void
on_paste_service_selected (GObject *object,
                           GParamSpec *pspec G_GNUC_UNUSED,
                           gpointer user_data)
{
  NuvashaLauncherMainWindow *self = NUVASHALAUNCHER_MAIN_WINDOW (user_data);
  AdwComboRow *row = ADW_COMBO_ROW (object);
  guint selected = adw_combo_row_get_selected (row);
  g_autoptr (GError) error = NULL;

  if (self->model == NULL || self->model->settings == NULL || selected >= G_N_ELEMENTS (paste_services))
    return;
  if (!nuvashalauncher_settings_set_log_paste_service (self->model->settings, paste_services[selected], &error))
    {
      nuvashalauncher_ui_show_error (GTK_WIDGET (row), _("Could not save setting"), error);
      const char *cur = nuvashalauncher_settings_get_log_paste_service (self->model->settings);
      for (guint i = 0; i < G_N_ELEMENTS (paste_services); i++)
        if (g_strcmp0 (cur, paste_services[i]) == 0)
          adw_combo_row_set_selected (row, i);
    }
}

static void
refresh_key_controls (NuvashaLauncherPreferencesDialog *prefs)
{
  gboolean pending = nuvashalauncher_settings_key_pending (prefs->settings);
  gboolean has_key = *nuvashalauncher_settings_get_curseforge_api_key (prefs->settings) != 0;
  gtk_widget_set_visible (GTK_WIDGET (prefs->key_warning), pending);
  gtk_widget_set_visible (GTK_WIDGET (prefs->forget_key), pending || has_key);
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (prefs->curseforge_key_row),
                                 has_key ? _("Replace CurseForge API Key") : _("CurseForge API Key"));
  gtk_editable_set_text (GTK_EDITABLE (prefs->curseforge_key_row), "");
}

static void
on_curseforge_api_key_apply (AdwEntryRow *row, NuvashaLauncherPreferencesDialog *prefs)
{
  g_autofree char *key = g_strdup (gtk_editable_get_text (GTK_EDITABLE (row)));
  if (!*g_strstrip (key))
    return;
  g_autoptr (GError) error = NULL;
  if (!nuvashalauncher_settings_set_curseforge_api_key (prefs->settings, key, &error))
    nuvashalauncher_ui_show_error (GTK_WIDGET (row), _("Could not save API key"), error);
  else
    refresh_key_controls (prefs);
}

static void
retry_key (GtkButton *button, NuvashaLauncherPreferencesDialog *prefs)
{
  g_autoptr (GError) error = NULL;
  if (!nuvashalauncher_settings_retry_key (prefs->settings, &error))
    nuvashalauncher_ui_show_error (GTK_WIDGET (button), _("Could not move API key"), error);
  else
    refresh_key_controls (prefs);
}

static void
forget_key_response (AdwAlertDialog *dialog G_GNUC_UNUSED, const char *response,
                     NuvashaLauncherPreferencesDialog *prefs)
{
  if (!g_str_equal (response, "forget"))
    return;
  g_autoptr (GError) error = NULL;
  if (!nuvashalauncher_settings_set_curseforge_api_key (prefs->settings, "", &error))
    nuvashalauncher_ui_show_error (GTK_WIDGET (prefs), _("Could not forget API key"), error);
  else
    refresh_key_controls (prefs);
}

static void
forget_key (GtkButton *button, NuvashaLauncherPreferencesDialog *prefs)
{
  AdwAlertDialog *dialog = nuvashalauncher_ui_action_dialog (
    _("Forget CurseForge API Key?"), _("All saved copies of this key will be removed from this computer."),
    "forget", _("Forget Key"), ADW_RESPONSE_DESTRUCTIVE);
  g_signal_connect_object (dialog, "response", G_CALLBACK (forget_key_response), prefs, 0);
  adw_dialog_present (ADW_DIALOG (dialog), GTK_WIDGET (button));
}

static void
save_memory_limits (NuvashaLauncherPreferencesDialog *prefs)
{
  guint maximum = adw_spin_row_get_value (prefs->ram_row);
  guint minimum = MIN (maximum, (guint) adw_spin_row_get_value (prefs->min_ram_row));
  g_autoptr (GError) error = NULL;
  gboolean saved = nuvashalauncher_settings_set_memory_limits (prefs->settings, minimum, maximum, &error);
  if (!saved)
    {
      g_autofree char *message = g_strdup_printf (_("%s Retry to save these changes."), error->message);
      adw_action_row_set_subtitle (prefs->memory_warning, message);
    }
  gtk_widget_set_visible (GTK_WIDGET (prefs->memory_warning), !saved);
}

AdwDialog *
main_window_create_settings_dialog (NuvashaLauncherMainWindow *self)
{
  NuvashaLauncherPreferencesDialog *prefs =
    g_object_new (NUVASHALAUNCHER_TYPE_PREFERENCES_DIALOG, NULL);
  NuvashaLauncherSettings *settings = self->model->settings;

  {
    g_autofree char *mods_title = g_markup_escape_text (_("Mods & modpacks"), -1);
    adw_preferences_group_set_title (prefs->mods_group, mods_title);
    add_modpack_download_limits (prefs->mods_group);
  }

  {
    guint max_width = 0, max_height = 0;

    gtk_adjustment_set_upper (prefs->ram_adjustment, nuvashalauncher_settings_get_max_memory_mib ());
    gtk_adjustment_set_lower (prefs->ram_adjustment, NUVASHALAUNCHER_SETTINGS_MIN_MEMORY_MIB);
    gtk_adjustment_set_upper (prefs->permgen_adjustment, NUVASHALAUNCHER_SETTINGS_MAX_PERMGEN_MIB);
    nuvashalauncher_settings_window_limits (GTK_WIDGET (self), &max_width, &max_height);
    gtk_adjustment_set_upper (prefs->width_adjustment, max_width);
    gtk_adjustment_set_lower (prefs->width_adjustment, NUVASHALAUNCHER_SETTINGS_MIN_GAME_WIDTH);
    gtk_adjustment_set_upper (prefs->height_adjustment, max_height);
    gtk_adjustment_set_lower (prefs->height_adjustment, NUVASHALAUNCHER_SETTINGS_MIN_GAME_HEIGHT);
  }

  const struct {
    const char *prop;
    gpointer row;
    const char *target_prop;
  } bindings[] = {
    { "hide-on-launch", prefs->hide_on_launch_row, "active" },
    { "show-logs-on-crash", prefs->show_logs_on_crash_row, "active" },
    { "show-unstable-versions", prefs->unstable_versions_row, "active" },
    { "show-unstable-loaders", prefs->unstable_loaders_row, "active" },
    { "export-metadata", prefs->export_metadata_row, "active" },
    { "cache-modrinth-api-responses", prefs->cache_api_row, "active" },
    { "default-game-fullscreen", prefs->fullscreen_row, "active" },
    { "default-use-dedicated-gpu", prefs->gpu_row, "active" },
    { "default-use-gamemode", prefs->gamemode_row, "active" },
    { "default-use-mangohud", prefs->mangohud_row, "active" },
    { "log-line-limit", prefs->limit_row, "value" },
    { "default-permgen-mib", prefs->permgen_row, "value" },
    { "default-game-width", prefs->width_row, "value" },
    { "default-game-height", prefs->height_row, "value" },
  };
  for (gsize i = 0; i < G_N_ELEMENTS (bindings); i++)
    g_object_bind_property (settings, bindings[i].prop, bindings[i].row, bindings[i].target_prop,
                            G_BINDING_BIDIRECTIONAL | G_BINDING_SYNC_CREATE);
  g_object_bind_property (settings, "default-memory-mib", prefs->ram_row, "value", G_BINDING_SYNC_CREATE);
  g_object_bind_property (prefs->ram_adjustment, "value",
                          prefs->min_ram_adjustment, "upper",
                          G_BINDING_SYNC_CREATE);

  if (self->window_settings != NULL)
    g_settings_bind (self->window_settings, NUVASHALAUNCHER_SETTINGS_ALLOW_UNSTABLE_CONTENT_UPDATES_KEY,
                     prefs->unstable_updates_row, "active", G_SETTINGS_BIND_DEFAULT);
  else
    gtk_widget_set_sensitive (GTK_WIDGET (prefs->unstable_updates_row), FALSE);

  prefs->settings = g_object_ref (settings);
  g_object_bind_property (settings, "default-min-memory-mib", prefs->min_ram_row, "value", G_BINDING_SYNC_CREATE);
  g_signal_connect_object (prefs->ram_row, "notify::value", G_CALLBACK (save_memory_limits), prefs, G_CONNECT_SWAPPED);
  g_signal_connect_object (prefs->min_ram_row, "notify::value", G_CALLBACK (save_memory_limits), prefs, G_CONNECT_SWAPPED);
  g_signal_connect_object (prefs->retry_memory, "clicked", G_CALLBACK (save_memory_limits), prefs, G_CONNECT_SWAPPED);
  refresh_key_controls (prefs);
  g_signal_connect_object (prefs->curseforge_key_row, "apply",
                           G_CALLBACK (on_curseforge_api_key_apply), prefs, 0);
  g_signal_connect_object (prefs->retry_key, "clicked", G_CALLBACK (retry_key), prefs, 0);
  g_signal_connect_object (prefs->forget_key, "clicked", G_CALLBACK (forget_key), prefs, 0);

  configure_optional_tool_row (
    prefs->gamemode_row, "gamemoderun",
    nuvashalauncher_settings_get_default_use_gamemode (settings));
  configure_optional_tool_row (
    prefs->mangohud_row, "mangohud",
    nuvashalauncher_settings_get_default_use_mangohud (settings));

  {
    g_autoptr (GtkStringList) model = gtk_string_list_new (NULL);
    const char *labels[] = { _("1 hour"), _("6 hours"), _("1 day"), _("7 days") };
    NuvashaLauncherSettingsCacheExpiration current =
      nuvashalauncher_settings_get_cache_expiration (settings);
    guint selected = 0;

    for (guint i = 0; i < G_N_ELEMENTS (labels); i++)
      {
        gtk_string_list_append (model, labels[i]);
        if (cache_expirations[i] == current)
          selected = i;
      }
    adw_combo_row_set_model (prefs->cache_expiration_row, G_LIST_MODEL (model));
    adw_combo_row_set_selected (prefs->cache_expiration_row, selected);
    g_signal_connect_object (prefs->cache_expiration_row, "notify::selected",
                             G_CALLBACK (on_cache_expiration_selected), self, 0);
  }

  {
    const char *cur = nuvashalauncher_settings_get_log_paste_service (settings);
    guint selected = 0;
    for (guint i = 0; i < G_N_ELEMENTS (paste_services); i++)
      if (g_strcmp0 (cur, paste_services[i]) == 0)
        selected = i;
    adw_combo_row_set_selected (prefs->paste_service_row, selected);
    g_signal_connect_object (prefs->paste_service_row, "notify::selected",
                             G_CALLBACK (on_paste_service_selected), self, 0);
  }

  gtk_editable_set_text (
    GTK_EDITABLE (prefs->jvm_row),
    nuvashalauncher_settings_get_default_jvm_args (settings));
  g_signal_connect_object (prefs->jvm_row, "apply",
                           G_CALLBACK (on_default_jvm_args_apply), self, 0);

  nuvashalauncher_ui_prepare_icon_button (GTK_WIDGET (prefs->clear_cache_button), _("Clear cache"));
  g_signal_connect_object (prefs->clear_cache_button, "clicked",
                           G_CALLBACK (on_clear_cache_clicked), self, 0);
  g_autoptr (GSettings) java_settings = nuvashalauncher_settings_open_java_downloads ();
  if (java_settings)
    g_settings_bind (java_settings, NUVASHALAUNCHER_SETTINGS_JAVA_DOWNLOAD_PROVIDER_KEY, prefs->java_provider_row,
                     "selected", G_SETTINGS_BIND_DEFAULT);
  else
    gtk_widget_set_sensitive (GTK_WIDGET (prefs->java_provider_row), FALSE);

  g_signal_connect (prefs->java_downloader_button, "clicked",
                    G_CALLBACK (on_java_downloader_open_clicked), NULL);

  return ADW_DIALOG (prefs);
}
