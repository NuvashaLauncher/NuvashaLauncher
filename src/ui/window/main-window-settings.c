/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Application preferences dialog loaded from ui/preferences-dialog.ui and
 * bound declaratively to NuvashaLauncherSettings via g_object_bind_property(). */

#include "main-window-private.h"
#include "dialogs/java-downloader-dialog.h"
#include "download/cache.h"
#include "util/i18n.h"
#include "util/task.h"
#include "widgets/settings-controls.h"
#include "widgets/ui-feedback.h"

static void
on_language_selected (GObject *object,
                      GParamSpec *pspec G_GNUC_UNUSED,
                      gpointer user_data)
{
  NuvashaLauncherMainWindow *self = NUVASHALAUNCHER_MAIN_WINDOW (user_data);
  AdwComboRow *row = ADW_COMBO_ROW (object);
  gsize length = 0;
  const NuvashaLauncherLanguage *languages = nuvashalauncher_i18n_languages (&length);
  guint selected = adw_combo_row_get_selected (row);
  g_autoptr (GError) error = NULL;

  if (selected >= length)
    return;

  if (!nuvashalauncher_settings_set_language (self->model->settings, languages[selected].code, &error))
    nuvashalauncher_ui_show_error (GTK_WIDGET (row), _("Error"), error);
}

static void
on_cache_expiration_selected (GObject *object,
                              GParamSpec *pspec G_GNUC_UNUSED,
                              gpointer user_data)
{
  NuvashaLauncherMainWindow *self = NUVASHALAUNCHER_MAIN_WINDOW (user_data);
  AdwComboRow *row = ADW_COMBO_ROW (object);
  static const NuvashaLauncherSettingsCacheExpiration values[] = {
    NUVASHALAUNCHER_SETTINGS_CACHE_EXPIRATION_1_HOUR,
    NUVASHALAUNCHER_SETTINGS_CACHE_EXPIRATION_6_HOURS,
    NUVASHALAUNCHER_SETTINGS_CACHE_EXPIRATION_1_DAY,
    NUVASHALAUNCHER_SETTINGS_CACHE_EXPIRATION_7_DAYS
  };
  guint selected = adw_combo_row_get_selected (row);
  g_autoptr (GError) error = NULL;

  if (selected >= G_N_ELEMENTS (values) ||
      values[selected] == nuvashalauncher_settings_get_cache_expiration (self->model->settings))
    return;

  if (!nuvashalauncher_settings_set_cache_expiration (self->model->settings, values[selected], &error))
    {
      NuvashaLauncherSettingsCacheExpiration current =
        nuvashalauncher_settings_get_cache_expiration (self->model->settings);
      guint current_index = 0;

      for (guint i = 0; i < G_N_ELEMENTS (values); i++)
        if (values[i] == current)
          current_index = i;
      adw_combo_row_set_selected (row, current_index);
      nuvashalauncher_ui_show_error (GTK_WIDGET (row), _("Error"), error);
    }
}

typedef struct
{
  NuvashaLauncherMainWindow *window;
  NuvashaLauncherTaskScope *operation;
} CacheClearWait;

static void
on_cache_cleared (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                  gpointer user_data)
{
  CacheClearWait *wait = user_data;
  NuvashaLauncherMainWindow *self = wait->window;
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

  g_object_unref (self);
  nuvashalauncher_task_scope_unref (wait->operation);
  g_free (wait);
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

  CacheClearWait *wait = g_new0 (CacheClearWait, 1);
  wait->window = self;
  wait->operation = nuvashalauncher_cache_clear_all_async (on_cache_cleared, wait);
}

static void
on_clear_cache_clicked (GtkButton *button G_GNUC_UNUSED,
                        gpointer user_data)
{
  NuvashaLauncherMainWindow *self = NUVASHALAUNCHER_MAIN_WINDOW (user_data);
  AdwAlertDialog *alert = ADW_ALERT_DIALOG (
    adw_alert_dialog_new (_("Clear cache?"), NULL));

  adw_alert_dialog_add_response (alert, "cancel", _("Cancel"));
  adw_alert_dialog_add_response (alert, "clear", _("Clear"));
  adw_alert_dialog_set_response_appearance (alert, "clear",
                                            ADW_RESPONSE_DESTRUCTIVE);
  adw_alert_dialog_set_default_response (alert, "cancel");
  adw_alert_dialog_set_close_response (alert, "cancel");
  adw_alert_dialog_set_heading_use_markup (alert, FALSE);
  adw_alert_dialog_set_body_use_markup (alert, FALSE);
  adw_alert_dialog_choose (alert, GTK_WIDGET (self), NULL,
                           on_clear_cache_confirmed, g_object_ref (self));
}

static void
on_default_jvm_args_apply (AdwEntryRow *row, gpointer user_data)
{
  NuvashaLauncherMainWindow *self = NUVASHALAUNCHER_MAIN_WINDOW (user_data);
  const char *text = gtk_editable_get_text (GTK_EDITABLE (row));
  g_autoptr (GError) error = NULL;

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
bind_switch_setting (NuvashaLauncherSettings *settings,
                     const char              *property,
                     GtkBuilder              *builder,
                     const char              *widget_id)
{
  GObject *row = gtk_builder_get_object (builder, widget_id);

  g_object_bind_property (settings, property, row, "active",
                          G_BINDING_BIDIRECTIONAL | G_BINDING_SYNC_CREATE);
}

static void
bind_spin_setting (NuvashaLauncherSettings *settings,
                   const char              *property,
                   GtkBuilder              *builder,
                   const char              *widget_id)
{
  GObject *row = gtk_builder_get_object (builder, widget_id);

  g_object_bind_property (settings, property, row, "value",
                          G_BINDING_BIDIRECTIONAL | G_BINDING_SYNC_CREATE);
}

static void
configure_optional_tool_row (GtkBuilder *builder,
                             const char *widget_id,
                             const char *binary_name,
                             gboolean    active)
{
  g_autofree char *bin = g_find_program_in_path (binary_name);
  AdwSwitchRow *row = ADW_SWITCH_ROW (gtk_builder_get_object (builder, widget_id));

  if (bin == NULL)
    {
      adw_action_row_set_subtitle (ADW_ACTION_ROW (row), _("Not installed"));
      if (!active)
        gtk_widget_set_sensitive (GTK_WIDGET (row), FALSE);
    }
}

AdwDialog *
main_window_create_settings_dialog (NuvashaLauncherMainWindow *self)
{
  g_autoptr (GtkBuilder) builder = gtk_builder_new_from_resource (
    "/io/github/nuvashalauncher/nuvashalauncher/ui/preferences-dialog.ui");
  AdwDialog *dialog = g_object_ref (ADW_DIALOG (gtk_builder_get_object (builder, "dialog")));
  NuvashaLauncherSettings *settings = self->model->settings;

  /* Dynamic title with escaped '&' for Pango markup. */
  {
    AdwPreferencesGroup *mods_group =
      ADW_PREFERENCES_GROUP (gtk_builder_get_object (builder, "mods_group"));
    g_autofree char *mods_title = g_markup_escape_text (_("Mods & modpacks"), -1);

    adw_preferences_group_set_title (mods_group, mods_title);
    add_modpack_download_limits (mods_group);
  }

  /* Dynamic hardware limits on adjustments before binding values. */
  {
    GtkAdjustment *ram_adj =
      GTK_ADJUSTMENT (gtk_builder_get_object (builder, "ram_adjustment"));
    GtkAdjustment *width_adj =
      GTK_ADJUSTMENT (gtk_builder_get_object (builder, "width_adjustment"));
    GtkAdjustment *height_adj =
      GTK_ADJUSTMENT (gtk_builder_get_object (builder, "height_adjustment"));
    guint max_width = 0, max_height = 0;

    gtk_adjustment_set_upper (ram_adj, nuvashalauncher_settings_get_max_memory_mib ());
    nuvashalauncher_settings_window_limits (GTK_WIDGET (self), &max_width, &max_height);
    gtk_adjustment_set_upper (width_adj, max_width);
    gtk_adjustment_set_upper (height_adj, max_height);
  }

  /* Declarative two-way bindings for all boolean and numeric settings. */
  bind_switch_setting (settings, "show-unstable-versions", builder, "unstable_versions_row");
  bind_switch_setting (settings, "show-unstable-loaders", builder, "unstable_loaders_row");
  bind_switch_setting (settings, "export-metadata", builder, "export_metadata_row");
  bind_switch_setting (settings, "delete-dependents", builder, "delete_dependents_row");
  bind_switch_setting (settings, "disable-dependents", builder, "disable_dependents_row");
  bind_switch_setting (settings, "cache-modrinth-api-responses", builder, "cache_api_row");
  bind_switch_setting (settings, "default-game-fullscreen", builder, "fullscreen_row");
  bind_switch_setting (settings, "default-use-dedicated-gpu", builder, "gpu_row");
  bind_switch_setting (settings, "default-use-gamemode", builder, "gamemode_row");
  bind_switch_setting (settings, "default-use-mangohud", builder, "mangohud_row");

  bind_spin_setting (settings, "log-line-limit", builder, "limit_row");
  bind_spin_setting (settings, "default-memory-mib", builder, "ram_row");
  bind_spin_setting (settings, "default-game-width", builder, "width_row");
  bind_spin_setting (settings, "default-game-height", builder, "height_row");

  configure_optional_tool_row (
    builder, "gamemode_row", "gamemoderun",
    nuvashalauncher_settings_get_default_use_gamemode (settings));
  configure_optional_tool_row (
    builder, "mangohud_row", "mangohud",
    nuvashalauncher_settings_get_default_use_mangohud (settings));

  /* Language combo row */
  {
    AdwComboRow *language_row =
      ADW_COMBO_ROW (gtk_builder_get_object (builder, "language_row"));
    gsize length = 0;
    const NuvashaLauncherLanguage *languages = nuvashalauncher_i18n_languages (&length);
    g_autoptr (GtkStringList) model = gtk_string_list_new (NULL);
    guint selected = 0;
    const char *current = nuvashalauncher_settings_get_language (settings);

    for (gsize i = 0; i < length; i++)
      {
        gtk_string_list_append (model, _(languages[i].name));
        if (g_strcmp0 (current, languages[i].code) == 0)
          selected = (guint) i;
      }

    adw_combo_row_set_model (language_row, G_LIST_MODEL (model));
    adw_combo_row_set_selected (language_row, selected);
    g_signal_connect_object (language_row, "notify::selected",
                             G_CALLBACK (on_language_selected), self, 0);
  }

  /* Cache expiration combo row */
  {
    AdwComboRow *cache_expiration_row =
      ADW_COMBO_ROW (gtk_builder_get_object (builder, "cache_expiration_row"));
    g_autoptr (GtkStringList) model = gtk_string_list_new (NULL);
    const char *labels[] = { _("1 hour"), _("6 hours"), _("1 day"), _("7 days") };
    const NuvashaLauncherSettingsCacheExpiration values[] = {
      NUVASHALAUNCHER_SETTINGS_CACHE_EXPIRATION_1_HOUR,
      NUVASHALAUNCHER_SETTINGS_CACHE_EXPIRATION_6_HOURS,
      NUVASHALAUNCHER_SETTINGS_CACHE_EXPIRATION_1_DAY,
      NUVASHALAUNCHER_SETTINGS_CACHE_EXPIRATION_7_DAYS
    };
    NuvashaLauncherSettingsCacheExpiration current =
      nuvashalauncher_settings_get_cache_expiration (settings);
    guint selected = 0;

    for (guint i = 0; i < G_N_ELEMENTS (labels); i++)
      {
        gtk_string_list_append (model, labels[i]);
        if (values[i] == current)
          selected = i;
      }
    adw_combo_row_set_model (cache_expiration_row, G_LIST_MODEL (model));
    adw_combo_row_set_selected (cache_expiration_row, selected);
    g_signal_connect_object (cache_expiration_row, "notify::selected",
                             G_CALLBACK (on_cache_expiration_selected), self, 0);
  }

  /* JVM arguments entry row */
  {
    AdwEntryRow *jvm_row = ADW_ENTRY_ROW (gtk_builder_get_object (builder, "jvm_row"));
    gtk_editable_set_text (
      GTK_EDITABLE (jvm_row),
      nuvashalauncher_settings_get_default_jvm_args (settings));
    g_signal_connect_object (jvm_row, "apply",
                             G_CALLBACK (on_default_jvm_args_apply), self, 0);
  }

  /* Action buttons */
  {
    GtkWidget *clear_button = GTK_WIDGET (gtk_builder_get_object (builder, "clear_cache_button"));
    GtkWidget *java_button = GTK_WIDGET (gtk_builder_get_object (builder, "java_downloader_button"));

    nuvashalauncher_ui_prepare_icon_button (clear_button, _("Clear cache"));
    g_signal_connect_object (clear_button, "clicked",
                             G_CALLBACK (on_clear_cache_clicked), self, 0);
    g_signal_connect (java_button, "clicked",
                      G_CALLBACK (on_java_downloader_open_clicked), NULL);
  }

  return dialog;
}
