/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Editable-row save callbacks for NuvashaLauncherInstancePage settings. */
#include "instance-page-settings-private.h"
#include "util/i18n.h"
#include "java/java.h"
#include "dialogs/java-downloader-dialog.h"
#include "minecraft/minecraft-versions.h"
#include "modpack/modpack.h"
#include "util/task.h"
#include "widgets/ui-feedback.h"
#include "widgets/version-row.h"

/* ---------------------------------------------------------- *
 * Saving the editable rows
 * ---------------------------------------------------------- */

void
instance_settings_on_name_apply (AdwEntryRow *row, gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);
  const char *text = gtk_editable_get_text (GTK_EDITABLE (row));
  g_autofree char *current = instance_string (self->instance, "name");
  g_autoptr (GError) error = NULL;

  if (g_strcmp0 (text, current) == 0)
    return;

  if (!nuvashalauncher_instance_manager_rename (self->manager, self->instance, text,
                                    &error))
    {
      /* The edit never reached the file: the row shows the stored name
       * again instead of a name that does not exist. */
      instance_page_show_error (self, error);
      gtk_editable_set_text (GTK_EDITABLE (row), current);
      return;
    }

  g_autofree char *renamed = instance_string (self->instance, "name");

  gtk_editable_set_text (GTK_EDITABLE (row), renamed);
}

void
instance_settings_on_jvm_args_apply (AdwEntryRow *row, gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);
  const char *text = gtk_editable_get_text (GTK_EDITABLE (row));
  g_autofree char *current = instance_string (self->instance, "jvm-args");
  g_autoptr (GError) error = NULL;

  if (g_strcmp0 (text, current) == 0)
    return;

  /* NuvashaLauncherInstanceManager validates before it writes, so an empty line
   * fails here and never reaches instances.json. */
  if (!nuvashalauncher_instance_manager_set_string (self->manager, self->instance,
                                        "jvm-args", text, &error))
    {
      nuvashalauncher_instance_set_string (self->instance, "jvm-args", current, NULL);
      instance_page_show_error (self, error);
      gtk_editable_set_text (GTK_EDITABLE (row), current);
      return;
    }
}

void
instance_settings_on_memory_changed (GtkAdjustment *adjustment, gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);
  guint value = (guint) gtk_adjustment_get_value (adjustment);
  guint current = 0;
  g_autoptr (GError) error = NULL;

  g_object_get (self->instance, "memory-mib", &current, NULL);
  if (value == current)
    return;

  if (!nuvashalauncher_instance_manager_set_memory_mib (self->manager, self->instance,
                                                        value, &error))
    {
      guint fallback = current > 0
                         ? current
                         : nuvashalauncher_settings_get_default_memory_mib (self->settings);
      instance_page_show_error (self, error);
      gtk_adjustment_set_value (adjustment, fallback);
      return;
    }

  if (self->min_memory_adjustment != NULL)
    {
      gtk_adjustment_set_upper (self->min_memory_adjustment, value);
      if (gtk_adjustment_get_value (self->min_memory_adjustment) > value)
        gtk_adjustment_set_value (self->min_memory_adjustment, value);
    }
}

void
instance_settings_on_min_memory_changed (GtkAdjustment *adjustment, gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);
  guint value = (guint) gtk_adjustment_get_value (adjustment);
  guint current = 0;
  g_autoptr (GError) error = NULL;

  g_object_get (self->instance, "min-memory-mib", &current, NULL);
  if (value == current)
    return;

  if (!nuvashalauncher_instance_manager_set_min_memory_mib (self->manager, self->instance,
                                                            value, &error))
    {
      guint fallback = current > 0
                         ? current
                         : nuvashalauncher_settings_get_default_min_memory_mib (self->settings);
      instance_page_show_error (self, error);
      gtk_adjustment_set_value (adjustment, fallback);
    }
}

void
instance_settings_on_permgen_changed (GtkAdjustment *adjustment, gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);
  guint value = (guint) gtk_adjustment_get_value (adjustment);
  guint current = 0;
  g_autoptr (GError) error = NULL;

  g_object_get (self->instance, "permgen-mib", &current, NULL);
  if (value == current)
    return;

  if (!nuvashalauncher_instance_manager_set_permgen_mib (self->manager, self->instance,
                                                         value, &error))
    {
      guint fallback = current > 0
                         ? current
                         : nuvashalauncher_settings_get_default_permgen_mib (self->settings);
      instance_page_show_error (self, error);
      gtk_adjustment_set_value (adjustment, fallback);
    }
}

void
instance_settings_on_account_selected (GObject *object,
                                       GParamSpec *pspec G_GNUC_UNUSED,
                                       gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);
  if (self->account_row_syncing)
    return;

  AdwComboRow *row = ADW_COMBO_ROW (object);
  GPtrArray *ids = g_object_get_data (G_OBJECT (row), "nuvashalauncher-account-ids");
  guint selected = adw_combo_row_get_selected (row);
  const char *next_id = NULL;
  g_autofree char *current = NULL;
  g_autoptr (GError) error = NULL;

  if (ids != NULL && selected > 0 && selected - 1 < ids->len)
    next_id = g_ptr_array_index (ids, selected - 1);

  g_object_get (self->instance, "account-id", &current, NULL);
  if (g_strcmp0 (current, next_id) == 0)
    return;

  if (!nuvashalauncher_instance_manager_set_string (self->manager, self->instance,
                                                    "account-id", next_id, &error))
    {
      instance_page_show_error (self, error);
      guint revert = 0;
      if (current != NULL && ids != NULL)
        {
          for (guint i = 0; i < ids->len; i++)
            if (g_strcmp0 (g_ptr_array_index (ids, i), current) == 0)
              {
                revert = i + 1;
                break;
              }
        }
      self->account_row_syncing = TRUE;
      adw_combo_row_set_selected (row, revert);
      self->account_row_syncing = FALSE;
    }
}

static void
window_override_controls_save (WindowOverrideControls *ctrl, GObject *changed)
{
  NuvashaLauncherInstancePage *self = ctrl->page;
  guint width = 0, height = 0;
  gint fullscreen = -1;
  g_autoptr (GError) error = NULL;

  if (ctrl->syncing)
    return;

  g_object_get (self->instance,
                "game-width", &width,
                "game-height", &height,
                "game-fullscreen", &fullscreen,
                NULL);

  if (changed == G_OBJECT (ctrl->width_row))
    width = (guint) adw_spin_row_get_value (ctrl->width_row);
  else if (changed == G_OBJECT (ctrl->height_row))
    height = (guint) adw_spin_row_get_value (ctrl->height_row);
  else if (changed == G_OBJECT (ctrl->fullscreen_row))
    fullscreen = adw_switch_row_get_active (ctrl->fullscreen_row) ? 1 : 0;
  else
    return;

  if (!nuvashalauncher_instance_manager_set_window_settings (
        self->manager, self->instance, width, height, fullscreen, &error))
    instance_page_show_error (self, error);
}

void
instance_settings_on_window_override_changed (GObject *object,
                            GParamSpec *pspec G_GNUC_UNUSED,
                            gpointer user_data)
{
  window_override_controls_save (user_data, object);
}


static void
performance_override_controls_save (PerformanceOverrideControls *ctrl, GObject *changed)
{
  NuvashaLauncherInstancePage *self = ctrl->page;
  gint gpu = -1, gamemode = -1, mangohud = -1;
  g_autoptr (GError) error = NULL;

  if (ctrl->syncing)
    return;

  gtk_widget_set_sensitive (GTK_WIDGET (ctrl->gamemode_row),
                            ctrl->has_gamemode ||
                            adw_switch_row_get_active (ctrl->gamemode_row));
  gtk_widget_set_sensitive (GTK_WIDGET (ctrl->mangohud_row),
                            ctrl->has_mangohud ||
                            adw_switch_row_get_active (ctrl->mangohud_row));

  g_object_get (self->instance,
                "use-dedicated-gpu", &gpu,
                "use-gamemode", &gamemode,
                "use-mangohud", &mangohud,
                NULL);

  if (changed == G_OBJECT (ctrl->gpu_row))
    gpu = adw_switch_row_get_active (ctrl->gpu_row) ? 1 : 0;
  else if (changed == G_OBJECT (ctrl->gamemode_row))
    gamemode = adw_switch_row_get_active (ctrl->gamemode_row) ? 1 : 0;
  else if (changed == G_OBJECT (ctrl->mangohud_row))
    mangohud = adw_switch_row_get_active (ctrl->mangohud_row) ? 1 : 0;
  else
    return;

  if (!nuvashalauncher_instance_manager_set_performance_settings (
        self->manager, self->instance, gpu, gamemode, mangohud, &error))
    instance_page_show_error (self, error);
}

void
instance_settings_on_performance_override_changed (GObject *object,
                                 GParamSpec *pspec G_GNUC_UNUSED,
                                 gpointer user_data)
{
  performance_override_controls_save (user_data, object);
}


static void
version_wait_free (VersionWait *wait)
{
  g_object_unref (wait->page);
  g_free (wait);
}

VersionWait *
instance_settings_version_wait_new (NuvashaLauncherInstancePage *self, guint generation)
{
  VersionWait *wait = g_new (VersionWait, 1);
  wait->generation = generation;
  wait->page = g_object_ref (self);
  return wait;
}

void
instance_settings_on_manifest_loaded (GObject *source G_GNUC_UNUSED,
                    GAsyncResult *result,
                    gpointer user_data);

/* Store a selected version only after the version list has loaded. */
void
instance_settings_on_version_selected (GObject *object, GParamSpec *pspec G_GNUC_UNUSED,
                     gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);
  NuvashaLauncherVersionRow *row = NUVASHALAUNCHER_VERSION_ROW (object);
  const char *version = nuvashalauncher_version_row_get_selected (row);
  g_autofree char *current =
    instance_string (self->instance, "minecraft-version");
  g_autoptr (GError) error = NULL;

  if (version == NULL)
    return;

  if (g_strcmp0 (version, current) == 0)
    return;

  if (!nuvashalauncher_instance_manager_set_string (self->manager, self->instance,
                                        "minecraft-version", version,
                                        &error))
    {
      /* The edit never reached the file: the instance and the row go
       * back to the version that is still stored. */
      nuvashalauncher_instance_set_string (self->instance, "minecraft-version", current,
                               NULL);
      instance_page_show_error (self, error);
      nuvashalauncher_version_row_select (row, current);
      return;
    }

  /* Resource Packs and Shader Packs are narrowed to the Minecraft
     version, so they are built again for the version that was picked. */
  rebuild_content_pages (self);

  /* A loader has one set of versions per Minecraft version, so the list
     is asked again for the version that was picked. */
  nuvashalauncher_loader_row_load (self->loader_row, self->settings,
                       nuvashalauncher_loader_row_get_loader (self->loader_row),
                       self->loader_version, version);

  /* Its javaVersion requirement may differ: check the compatibility
   * warning again, using the manifest cache. */
  if (self->versions_operation != NULL)
    {
      nuvashalauncher_task_scope_cancel (self->versions_operation);
      nuvashalauncher_task_scope_unref (self->versions_operation);
    }
  self->versions_operation = nuvashalauncher_version_manifest_fetch_async (
    NUVASHALAUNCHER_VERSION_MANIFEST_URL, instance_settings_on_manifest_loaded,
    instance_settings_version_wait_new (self, ++self->versions_generation));
}


/* ---------------------------------------------------------- *
 * The loader and the version of it
 * ---------------------------------------------------------- */

/* The loader and its version are what the instance runs, so they are
   written through the manager the way the Minecraft version above is. A
   version the row answers nothing for is nothing to store. */
void
instance_settings_on_loader_changed (NuvashaLauncherLoaderRow *row, gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);
  NuvashaLauncherLoader loader = nuvashalauncher_loader_row_get_loader (row);
  const char *version = nuvashalauncher_loader_row_get_version (row);
  g_autofree char *minecraft =
    instance_string (self->instance, "minecraft-version");
  g_autoptr (GError) error = NULL;

  /* A running game has the loader it started with; the change is not
     written down under it. */
  if (nuvashalauncher_launch_state_is_busy (nuvashalauncher_launcher_get_state (self->launcher)))
    return;

  gboolean versionless = loader == NUVASHALAUNCHER_LOADER_VANILLA ||
                         loader == NUVASHALAUNCHER_LOADER_CUSTOM;

  /* While the row is loading, or when the loader has no version for this
     Minecraft version, there is no choice to store. */
  if (!versionless && version == NULL)
    return;

  /* A load that settled on the version the instance already runs is not
     a change. */
  if (loader == self->loader &&
      g_strcmp0 (versionless ? NULL : version,
                 self->loader_version) == 0)
    return;

  if (!nuvashalauncher_instance_manager_set_loader (
        self->manager, self->instance, loader,
        versionless ? NULL : version, &error))
    {
      /* The edit never reached the file: the instance and the row go back
         to the loader the instance runs. */
      nuvashalauncher_instance_set_loader (self->instance, self->loader,
                               self->loader_version, NULL);
      instance_page_show_error (self, error);
      nuvashalauncher_loader_row_load (row, self->settings, self->loader,
                           self->loader_version, minecraft);
      return;
    }

  self->loader = loader;
  g_free (self->loader_version);
  self->loader_version = g_strdup (versionless ? NULL : version);

  /* A mod runs on a loader, and a resource pack or a shader pack is
     loaded by the game, so all three content pages depend on what was
     picked here and are built again. */
  rebuild_content_pages (self);
}


/* ---------------------------------------------------------- *
 * The Java row
 * ---------------------------------------------------------- */

void
instance_settings_java_status_refresh (NuvashaLauncherInstancePage *self)
{
  NuvashaLauncherJavaRow *row = NUVASHALAUNCHER_JAVA_ROW (self->java_row);
  const NuvashaLauncherJava *effective = NULL;
  const char *message = NULL;
  GPtrArray *detected;
  g_autofree char *current = NULL;

  if (self->java_row == NULL || !nuvashalauncher_java_row_get_ready (row))
    return;

  detected = nuvashalauncher_java_row_get_detected (row);
  current = instance_string (self->instance, "java-path");

  /* The first entry names the runtime the automatic choice stands for,
     and that same runtime is taken out of the list below so it is not
     shown twice. */
  nuvashalauncher_java_row_set_required_major (row, self->required_java);
  if (self->permgen_row != NULL)
    gtk_widget_set_visible (self->permgen_row,
                            self->required_java <= 0 || self->required_java < 8);

  if (message == NULL && self->required_java > 0)
    {
      effective = nuvashalauncher_java_select (detected, current, self->required_java);

      if (effective == NULL && current != NULL &&
          !nuvashalauncher_java_is_executable (current))
        message = _("Check that the selected Java executable "
                     "still exists and can run.");
      else if (effective != NULL &&
               effective->major_version < self->required_java)
        {
          g_autofree char *description = g_strdup_printf (
            _("This game requires Java %d or later. Java %d is selected."),
            self->required_java, effective->major_version);

          adw_action_row_set_subtitle (ADW_ACTION_ROW (row), description);
          return;
        }
    }

  /* A usable JVM needs AWT's X11 bridge; warn for a headless runtime
   * even when nothing else is wrong with the selection. */
  if (message == NULL)
    {
      if (effective == NULL)
        effective = nuvashalauncher_java_select (detected, current, 0);

      if (effective != NULL && effective->headless)
        message = _("Select a Java runtime with desktop support, not a headless installation.");
    }

  adw_action_row_set_subtitle (ADW_ACTION_ROW (row), message);
}

static void
on_description_loaded (GObject *source G_GNUC_UNUSED,
                       GAsyncResult *result,
                       gpointer user_data)
{
  VersionWait *wait = user_data;
  NuvashaLauncherInstancePage *self = wait->page;
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherVersionDescription) description =
    nuvashalauncher_version_load_finish (result, &error);

  if (wait->generation != self->versions_generation)
    {
      version_wait_free (wait);
      return;
    }

  /* The answer is in: the read that brought it is finished with. */
  nuvashalauncher_task_scope_unref (self->versions_operation);
  self->versions_operation = NULL;

  if (description != NULL && description->java_version != NULL)
    self->required_java = description->java_version->major_version;
  else
    self->required_java = 0;

  instance_settings_java_status_refresh (self);
  version_wait_free (wait);
}

void
instance_settings_on_manifest_loaded (GObject *source G_GNUC_UNUSED,
                    GAsyncResult *result,
                    gpointer user_data)
{
  VersionWait *wait = user_data;
  NuvashaLauncherInstancePage *self = wait->page;
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherVersionManifest) manifest =
    nuvashalauncher_version_manifest_fetch_finish (result, &error);
  if (wait->generation != self->versions_generation || self->instance == NULL)
    {
      version_wait_free (wait);
      return;
    }

  g_autofree char *version = instance_string (self->instance,
                                              "minecraft-version");

  /* The manifest is in: the read that brought it is finished with. */
  nuvashalauncher_task_scope_unref (self->versions_operation);
  self->versions_operation = NULL;

  if (manifest == NULL)
    {
      instance_settings_java_status_refresh (self);
      version_wait_free (wait);
      return;
    }

  self->versions_operation = nuvashalauncher_version_load_async (
    manifest, version, on_description_loaded,
    instance_settings_version_wait_new (self, wait->generation));
  version_wait_free (wait);
}

/* Picks the row of the Java entry the user has chosen and writes it to
 * the instance: NULL for the automatic choice, which is what an
 * instance keeps unless the user names a runtime here. On writing
 * failure the row and the instance go back to the stored path and the
 * row says why. */
void
instance_settings_on_java_selected (GObject *object, GParamSpec *pspec G_GNUC_UNUSED,
                  gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);
  NuvashaLauncherJavaRow *row = NUVASHALAUNCHER_JAVA_ROW (object);
  const char *path = nuvashalauncher_java_row_get_selected_path (row);
  g_autofree char *current = instance_string (self->instance, "java-path");
  g_autoptr (GError) error = NULL;
  const char *next;

  if (path == NULL)
    return; /* still loading or failed: nothing valid to store */

  next = (path[0] != '\0') ? path : NULL;

  if (g_strcmp0 (current, next) == 0)
    {
      instance_settings_java_status_refresh (self);
      return;
    }

  if (!nuvashalauncher_instance_manager_set_string (self->manager, self->instance,
                                        "java-path", next, &error))
    {
      nuvashalauncher_instance_set_string (self->instance, "java-path", current, NULL);
      instance_page_show_error (self, error);
      nuvashalauncher_java_row_select_path (row, current);
      return;
    }

  instance_settings_java_status_refresh (self);
}


void
instance_settings_on_java_downloader_open_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);
  NuvashaLauncherJavaDownloaderDialog *dialog =
    nuvashalauncher_java_downloader_dialog_new (self->java_row, self->required_java);

  adw_dialog_present (ADW_DIALOG (dialog), instance_page_dialog_parent (self));
}

/* ---------------------------------------------------------- *
 * The icon row
 * ---------------------------------------------------------- */

/* A button that shows a folder, the path it is about and the arrow that
 * says pressing it chooses another one. The label is handed back so the
 * row can put the new path in it after the choice. */
GtkWidget *
instance_settings_path_button (const char *path, GtkLabel **label)
{
  GtkButton *button = GTK_BUTTON (gtk_button_new ());
  GtkBox *box = GTK_BOX (gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6));
  GtkImage *image = GTK_IMAGE (gtk_image_new_from_icon_name ("folder-symbolic"));
  g_autofree char *name =
    (path != NULL && *path != '\0') ? g_path_get_basename (path) : NULL;
  GtkLabel *text = GTK_LABEL (gtk_label_new (name));
  GtkImage *arrow = GTK_IMAGE (gtk_image_new_from_icon_name ("pan-end-symbolic"));

  gtk_label_set_ellipsize (GTK_LABEL (text), PANGO_ELLIPSIZE_END);
  gtk_label_set_max_width_chars (GTK_LABEL (text), 30);
  gtk_widget_set_tooltip_text (GTK_WIDGET (text), path);

  gtk_widget_set_valign (GTK_WIDGET (image), GTK_ALIGN_CENTER);
  gtk_widget_set_valign (GTK_WIDGET (text), GTK_ALIGN_CENTER);
  gtk_widget_set_valign (GTK_WIDGET (arrow), GTK_ALIGN_CENTER);

  gtk_box_append (GTK_BOX (box), GTK_WIDGET (image));
  gtk_box_append (GTK_BOX (box), GTK_WIDGET (text));
  gtk_box_append (GTK_BOX (box), GTK_WIDGET (arrow));
  gtk_button_set_child (GTK_BUTTON (button), GTK_WIDGET (box));

  if (label != NULL)
    *label = GTK_LABEL (text);

  return GTK_WIDGET (button);
}

void
instance_settings_update_icon_row (NuvashaLauncherInstancePage *self)
{
  g_autofree char *icon = instance_string (self->instance, "icon");

  if (self->icon_path_label == NULL)
    return;

  if (icon != NULL && *icon != '\0')
    {
      g_autofree char *name = g_path_get_basename (icon);
      gtk_label_set_text (GTK_LABEL (self->icon_path_label), name);
      gtk_widget_set_tooltip_text (GTK_WIDGET (self->icon_path_label), icon);
    }
  else
    {
      gtk_label_set_text (GTK_LABEL (self->icon_path_label), _("Default"));
      gtk_widget_set_tooltip_text (GTK_WIDGET (self->icon_path_label), NULL);
    }
}

static void
on_icon_chosen (GObject *source, GAsyncResult *result, gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);
  g_autoptr (GError) error = NULL;
  g_autoptr (GFile) file =
    gtk_file_dialog_open_finish (GTK_FILE_DIALOG (source), result, &error);

  if (file == NULL)
    {
      instance_page_report_chooser_error (self, error);

      g_object_unref (self);
      return;
    }

  g_autofree char *path = g_file_get_path (file);

  if (path == NULL)
    {
      instance_page_show_toast (self, _("The icon must be a file on this computer"));
      g_object_unref (self);
      return;
    }

  g_autofree char *previous = instance_string (self->instance, "icon");

  if (!nuvashalauncher_instance_manager_set_string (self->manager, self->instance,
                                        "icon", path, &error))
    {
      nuvashalauncher_instance_set_string (self->instance, "icon", previous, NULL);
      instance_page_show_error (self, error);
      g_object_unref (self);
      return;
    }

  instance_settings_update_icon_row (self);
  g_object_unref (self);
}

void
instance_settings_on_change_icon_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);
  g_autoptr (GtkFileDialog) dialog = gtk_file_dialog_new ();
  g_autoptr (GtkFileFilter) filter = gtk_file_filter_new ();
  g_autoptr (GListStore) filters = g_list_store_new (GTK_TYPE_FILE_FILTER);

  gtk_file_dialog_set_title (dialog, _("Choose an Icon"));
   gtk_file_filter_set_name (filter, _("Images"));
  gtk_file_filter_add_mime_type (filter, "image/*");
  g_list_store_append (filters, filter);
  gtk_file_dialog_set_filters (dialog, G_LIST_MODEL (filters));

  gtk_file_dialog_set_modal (dialog, FALSE);
  gtk_file_dialog_open (dialog,
                        NULL,
                        NULL, on_icon_chosen, g_object_ref (self));
}


/* ---------------------------------------------------------- *
 * Rows
 * ---------------------------------------------------------- */

/* A row whose title, its whole area and its suffix button all do the
 * same thing. */
GtkWidget *
instance_settings_button_row (AdwPreferencesGroup *group,
            const char          *title,
            const char          *subtitle,
            const char          *icon_name,
            GCallback            callback,
            gpointer             user_data)
{
  AdwActionRow *row = ADW_ACTION_ROW (adw_action_row_new ());
  GtkButton *button = GTK_BUTTON (gtk_button_new_from_icon_name (icon_name));

  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row), title);
  adw_action_row_set_subtitle (ADW_ACTION_ROW (row), subtitle);

  gtk_widget_set_valign (GTK_WIDGET (button), GTK_ALIGN_CENTER);
  nuvashalauncher_ui_prepare_icon_button (GTK_WIDGET (button), title);

  g_signal_connect_object (button, "clicked", callback, user_data, 0);

  adw_action_row_add_suffix (ADW_ACTION_ROW (row), GTK_WIDGET (button));
  adw_action_row_set_activatable_widget (ADW_ACTION_ROW (row), GTK_WIDGET (button));
  adw_preferences_group_add (group, GTK_WIDGET (row));

  return GTK_WIDGET (row);
}

