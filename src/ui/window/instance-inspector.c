/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#define _GNU_SOURCE

#include "config.h"
#include "instance-inspector.h"
#include "main-window-private.h"
#include "content/content-files.h"
#include "minecraft/saved-games.h"
#include "util/i18n.h"
#include "util/task.h"
#include "util/fs.h"
#include "loaders/loaders.h"
#include "widgets/ui-feedback.h"

#define INSPECTOR_ICON_PIXEL_SIZE 56

struct _NuvashaLauncherInstanceInspector
{
  GtkBox parent_instance;

  NuvashaLauncherInstance *instance;
  NuvashaLauncherTaskScope *scan_scope;
  GCancellable *icon_cancellable;

  GSignalGroup *instance_signals;
  guint scan_timeout;
  guint scan_generation;

  GtkImage *icon_image;
  GtkLabel *name_label;
  GtkLabel *subtitle_label;

  GtkLabel *time_played_label;
  GtkLabel *launches_label;
  GtkLabel *total_size_label;
  GtkLabel *created_on_label;

  AdwActionRow *mods_row;
  AdwActionRow *resource_packs_row;
  AdwActionRow *shader_packs_row;
  AdwActionRow *worlds_row;
  AdwActionRow *servers_row;
  AdwActionRow *folder_row;
  AdwActionRow *logs_row;

  GtkLabel *mods_badge;
  GtkLabel *resource_packs_badge;
  GtkLabel *shader_packs_badge;
  GtkLabel *worlds_badge;
  GtkLabel *servers_badge;
};

enum {
  SIGNAL_OPEN_PAGE,
  N_SIGNALS
};

static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE (NuvashaLauncherInstanceInspector,
                     nuvashalauncher_instance_inspector,
                     GTK_TYPE_BOX)

typedef struct {
  guint generation;
  char *directory;

  gint64 scanned_at;
  guint64 total_size;
  gint64 created_at;
  guint mods_count;
  guint resource_packs_count;
  guint shader_packs_count;
  guint worlds_count;
  guint servers_count;
} InspectorScanData;

static void
inspector_scan_data_free (gpointer ptr)
{
  InspectorScanData *data = ptr;

  if (data == NULL)
    return;
  g_free (data->directory);
  g_free (data);
}

static void
update_inspector_icon (NuvashaLauncherInstanceInspector *self, gboolean force_reload)
{
  if (self->instance != NULL && gtk_widget_get_mapped (GTK_WIDGET (self)))
    nuvashalauncher_load_instance_icon (self->icon_image, self->instance,
                                       INSPECTOR_ICON_PIXEL_SIZE, force_reload,
                                       &self->icon_cancellable);
}

static void
inspector_scan_worker (GTask        *task,
                       gpointer      source_object G_GNUC_UNUSED,
                       gpointer      task_data,
                       GCancellable *cancellable)
{
  InspectorScanData *data = task_data;

  if (g_cancellable_is_cancelled (cancellable))
    {
      g_task_return_boolean (task, FALSE);
      return;
    }

  if (data->directory != NULL && data->directory[0] != '\0')
    {
      g_autofree char *saves_dir = g_build_filename (data->directory, "saves", NULL);
      g_autofree char *servers_path =
        g_build_filename (data->directory, NUVASHALAUNCHER_SERVERS_FILE, NULL);

      data->mods_count = nuvashalauncher_content_count (
        data->directory, NUVASHALAUNCHER_CONTENT_MOD, cancellable);
      data->resource_packs_count = nuvashalauncher_content_count (
        data->directory, NUVASHALAUNCHER_CONTENT_RESOURCE_PACK, cancellable);
      data->shader_packs_count = nuvashalauncher_content_count (
        data->directory, NUVASHALAUNCHER_CONTENT_SHADER_PACK, cancellable);

      g_autoptr (GPtrArray) worlds = nuvashalauncher_read_worlds (saves_dir, TRUE, cancellable);
      data->worlds_count = worlds != NULL ? worlds->len : 0;

      g_autoptr (GPtrArray) servers = nuvashalauncher_read_servers (servers_path, cancellable);
      data->servers_count = servers != NULL ? servers->len : 0;

      data->total_size = nuvashalauncher_fs_directory_size_recursive (data->directory, cancellable);
      data->created_at = nuvashalauncher_fs_directory_created_timestamp (data->directory);
    }

  g_task_return_boolean (task, !g_cancellable_is_cancelled (cancellable));
}

static void
set_badge_count (GtkLabel *label, guint count)
{
  gtk_widget_set_visible (GTK_WIDGET (label), count > 0);
  if (count == 0)
    {
      gtk_label_set_text (label, "");
      return;
    }

  g_autofree char *text = g_strdup_printf ("%u", count);
  gtk_label_set_text (label, text);
}

static void
apply_scan (NuvashaLauncherInstanceInspector *self, const InspectorScanData *data)
{
  g_autofree char *size_text = g_format_size (data->total_size);
  gtk_label_set_text (self->total_size_label, size_text);

  gint64 created_at = 0;
  g_object_get (self->instance, "created-at", &created_at, NULL);
  if (created_at <= 0 && data->created_at > 0)
    {
      g_autofree char *created_text = nuvashalauncher_ui_format_timestamp (data->created_at, FALSE, "—");
      gtk_label_set_text (self->created_on_label, created_text);
    }

  set_badge_count (self->mods_badge, data->mods_count);
  set_badge_count (self->resource_packs_badge, data->resource_packs_count);
  set_badge_count (self->shader_packs_badge, data->shader_packs_count);
  set_badge_count (self->worlds_badge, data->worlds_count);
  set_badge_count (self->servers_badge, data->servers_count);
}

static void
on_inspector_scan_done (GObject      *source G_GNUC_UNUSED,
                        GAsyncResult *result,
                        gpointer      user_data)
{
  NuvashaLauncherInstanceInspector *self = NUVASHALAUNCHER_INSTANCE_INSPECTOR (user_data);
  GTask *task = G_TASK (result);
  InspectorScanData *data = g_task_get_task_data (task);

  if (data->generation != self->scan_generation)
    return;

  g_clear_pointer (&self->scan_scope, nuvashalauncher_task_scope_unref);
  if (!g_task_propagate_boolean (task, NULL))
    return;

  InspectorScanData *snapshot = g_memdup2 (data, sizeof *data);
  snapshot->directory = g_strdup (data->directory);
  snapshot->scanned_at = g_get_monotonic_time ();
  g_object_set_data_full (G_OBJECT (self->instance), "inspector-snapshot",
                          snapshot, inspector_scan_data_free);
  apply_scan (self, snapshot);
}

static gboolean
run_scan (gpointer user_data)
{
  NuvashaLauncherInstanceInspector *self = user_data;
  InspectorScanData *data = g_new0 (InspectorScanData, 1);

  self->scan_timeout = 0;
  data->generation = self->scan_generation;
  g_object_get (self->instance, "directory", &data->directory, NULL);

  self->scan_scope = nuvashalauncher_task_scope_new (
    G_OBJECT (self), NULL, on_inspector_scan_done, self);
  nuvashalauncher_task_scope_run_worker (
    nuvashalauncher_task_scope_ref (self->scan_scope),
    inspector_scan_worker, data, inspector_scan_data_free);
  return G_SOURCE_REMOVE;
}

static void
stop_jobs (NuvashaLauncherInstanceInspector *self)
{
  self->scan_generation++;
  g_clear_handle_id (&self->scan_timeout, g_source_remove);
  if (self->scan_scope != NULL)
    {
      nuvashalauncher_task_scope_cancel (self->scan_scope);
      g_clear_pointer (&self->scan_scope, nuvashalauncher_task_scope_unref);
    }
  g_cancellable_cancel (self->icon_cancellable);
  g_clear_object (&self->icon_cancellable);
}

static void
load_details (NuvashaLauncherInstanceInspector *self)
{
  stop_jobs (self);
  gtk_label_set_text (self->total_size_label, "—");
  set_badge_count (self->mods_badge, 0);
  set_badge_count (self->resource_packs_badge, 0);
  set_badge_count (self->shader_packs_badge, 0);
  set_badge_count (self->worlds_badge, 0);
  set_badge_count (self->servers_badge, 0);

  if (self->instance == NULL || !gtk_widget_get_mapped (GTK_WIDGET (self)))
    return;

  update_inspector_icon (self, FALSE);
  const InspectorScanData *snapshot =
    g_object_get_data (G_OBJECT (self->instance), "inspector-snapshot");
  g_autofree char *directory = NULL;
  g_object_get (self->instance, "directory", &directory, NULL);
  if (snapshot != NULL && g_strcmp0 (directory, snapshot->directory) == 0 &&
      g_get_monotonic_time () - snapshot->scanned_at < 30 * G_USEC_PER_SEC)
    apply_scan (self, snapshot);
  else
    self->scan_timeout = g_timeout_add (180, run_scan, self);
}

static void
update_inspector_metadata (NuvashaLauncherInstanceInspector *self)
{
  if (self->instance == NULL)
    return;

  g_autofree char *name = NULL;
  g_autofree char *mc_version = NULL;
  g_autofree char *loader_version = NULL;
  NuvashaLauncherLoader loader = NUVASHALAUNCHER_LOADER_VANILLA;
  guint64 play_seconds = 0;
  gint64 created_at = 0;
  guint launches = 0;

  g_object_get (self->instance,
                "name", &name,
                "minecraft-version", &mc_version,
                "loader", &loader,
                "loader-version", &loader_version,
                "play-seconds", &play_seconds,
                "launch-count", &launches,
                "created-at", &created_at,
                NULL);

  gtk_label_set_text (self->name_label, name != NULL ? name : "");

  const char *loader_str = nuvashalauncher_loader_display_name (loader);
  g_autofree char *subtitle = NULL;
  if (loader_str != NULL && *loader_str != '\0')
    {
      if (loader != NUVASHALAUNCHER_LOADER_VANILLA &&
          loader_version != NULL && *loader_version != '\0')
        {
          const char *clean = nuvashalauncher_loader_version_strip_mc (
            loader, mc_version, loader_version);
          subtitle = g_strdup_printf ("Minecraft %s · %s %s",
                                      mc_version != NULL ? mc_version : "",
                                      loader_str, clean);
        }
      else
        subtitle = g_strdup_printf ("Minecraft %s · %s",
                                    mc_version != NULL ? mc_version : "",
                                    loader_str);
    }
  else
    subtitle = g_strdup_printf ("Minecraft %s", mc_version != NULL ? mc_version : "");

  gtk_label_set_text (self->subtitle_label, subtitle);

  g_autofree char *played_text = nuvashalauncher_ui_format_duration (play_seconds, _("Not played yet"));
  g_autofree char *launches_text = g_strdup_printf ("%u", launches);
  const InspectorScanData *snapshot =
    g_object_get_data (G_OBJECT (self->instance), "inspector-snapshot");
  if (created_at <= 0 && snapshot != NULL)
    created_at = snapshot->created_at;
  g_autofree char *created_text =
    nuvashalauncher_ui_format_timestamp (created_at, FALSE, "—");
  gtk_label_set_text (self->time_played_label, played_text);
  gtk_label_set_text (self->launches_label, launches_text);
  gtk_label_set_text (self->created_on_label, created_text);
}

static void
on_metadata_changed (GObject    *object G_GNUC_UNUSED,
                     GParamSpec *pspec G_GNUC_UNUSED,
                     gpointer    user_data)
{
  update_inspector_metadata (NUVASHALAUNCHER_INSTANCE_INSPECTOR (user_data));
}

static void
on_icon_changed (GObject    *object G_GNUC_UNUSED,
                 GParamSpec *pspec G_GNUC_UNUSED,
                 gpointer    user_data)
{
  update_inspector_icon (NUVASHALAUNCHER_INSTANCE_INSPECTOR (user_data), TRUE);
}

static void
on_directory_changed (GObject    *object,
                      GParamSpec *pspec G_GNUC_UNUSED,
                      gpointer    user_data)
{
  nuvashalauncher_instance_inspector_refresh (NUVASHALAUNCHER_INSTANCE_INSPECTOR (user_data),
                                              NUVASHALAUNCHER_INSTANCE (object));
}

static void
on_open_page_triggered (GtkWidget *widget, gpointer user_data)
{
  NuvashaLauncherInstanceInspector *self = NUVASHALAUNCHER_INSTANCE_INSPECTOR (user_data);
  const char *page_name = g_object_get_data (G_OBJECT (widget), "nuvashalauncher-page-name");

  if (page_name != NULL)
    g_signal_emit (self, signals[SIGNAL_OPEN_PAGE], 0, page_name);
}

static void
on_folder_opened (GObject *source, GAsyncResult *result, gpointer user_data)
{
  g_autoptr (NuvashaLauncherInstanceInspector) self = user_data;
  g_autoptr (GError) error = NULL;
  GtkRoot *root = gtk_widget_get_root (GTK_WIDGET (self));

  if (!gtk_file_launcher_launch_finish (GTK_FILE_LAUNCHER (source), result, &error) &&
      !g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED) &&
      !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED) &&
      NUVASHALAUNCHER_IS_MAIN_WINDOW (root))
    nuvashalauncher_ui_error_toast (
      GTK_WIDGET (self), GTK_WIDGET (NUVASHALAUNCHER_MAIN_WINDOW (root)->ui.toast_overlay), error);
}

static void
on_folder_activated (AdwActionRow *row G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherInstanceInspector *self = NUVASHALAUNCHER_INSTANCE_INSPECTOR (user_data);
  g_autofree char *directory = NULL;

  if (self->instance == NULL)
    return;

  g_object_get (self->instance, "directory", &directory, NULL);
  if (directory == NULL || *directory == '\0')
    return;

  GtkRoot *root = gtk_widget_get_root (GTK_WIDGET (self));
  GtkWindow *parent = GTK_IS_WINDOW (root) ? GTK_WINDOW (root) : NULL;
  g_autoptr (GFile) file = g_file_new_for_path (directory);
  g_autoptr (GtkFileLauncher) launcher = gtk_file_launcher_new (file);
  gtk_file_launcher_launch (launcher, parent, NULL, on_folder_opened, g_object_ref (self));
}

static void
bind_page_trigger (NuvashaLauncherInstanceInspector *self,
                   GtkWidget                        *widget,
                   const char                       *signal_name,
                   const char                       *page_name)
{
  g_object_set_data (G_OBJECT (widget), "nuvashalauncher-page-name", (gpointer) page_name);
  g_signal_connect_object (widget, signal_name, G_CALLBACK (on_open_page_triggered), self, 0);
}

void
nuvashalauncher_instance_inspector_set_instance (NuvashaLauncherInstanceInspector *self,
                                                 NuvashaLauncherInstance          *instance)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_INSTANCE_INSPECTOR (self));

  if (!g_set_object (&self->instance, instance))
    return;

  g_signal_group_set_target (self->instance_signals, instance);
  gtk_widget_set_sensitive (GTK_WIDGET (self), instance != NULL);
  gtk_image_clear (self->icon_image);
  if (instance == NULL)
    {
      gtk_label_set_text (self->name_label, "");
      gtk_label_set_text (self->subtitle_label, "");
      gtk_label_set_text (self->time_played_label, "");
      gtk_label_set_text (self->launches_label, "");
      gtk_label_set_text (self->created_on_label, "");
    }
  else
    update_inspector_metadata (self);
  load_details (self);
}

void
nuvashalauncher_instance_inspector_refresh (NuvashaLauncherInstanceInspector *self,
                                            NuvashaLauncherInstance          *instance)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_INSTANCE_INSPECTOR (self));

  g_return_if_fail (NUVASHALAUNCHER_IS_INSTANCE (instance));

  g_object_set_data (G_OBJECT (instance), "inspector-snapshot", NULL);
  if (self->instance != instance)
    return;

  update_inspector_metadata (self);
  load_details (self);
}

NuvashaLauncherInstance *
nuvashalauncher_instance_inspector_get_instance (NuvashaLauncherInstanceInspector *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE_INSPECTOR (self), NULL);

  return self->instance;
}

static void
nuvashalauncher_instance_inspector_dispose (GObject *object)
{
  NuvashaLauncherInstanceInspector *self = NUVASHALAUNCHER_INSTANCE_INSPECTOR (object);

  stop_jobs (self);
  g_clear_object (&self->instance_signals);
  g_clear_object (&self->instance);
  gtk_widget_dispose_template (GTK_WIDGET (self), NUVASHALAUNCHER_TYPE_INSTANCE_INSPECTOR);

  G_OBJECT_CLASS (nuvashalauncher_instance_inspector_parent_class)->dispose (object);
}

static void
nuvashalauncher_instance_inspector_class_init (NuvashaLauncherInstanceInspectorClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  object_class->dispose = nuvashalauncher_instance_inspector_dispose;

  signals[SIGNAL_OPEN_PAGE] = g_signal_new (
    "open-page", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST,
    0, NULL, NULL, NULL, G_TYPE_NONE, 1, G_TYPE_STRING);

  gtk_widget_class_set_template_from_resource (
    widget_class, NUVASHALAUNCHER_RESOURCE_PATH "/ui/instance-inspector.ui");
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherInstanceInspector, icon_image);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherInstanceInspector, name_label);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherInstanceInspector, subtitle_label);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherInstanceInspector, time_played_label);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherInstanceInspector, launches_label);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherInstanceInspector, total_size_label);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherInstanceInspector, created_on_label);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherInstanceInspector, mods_row);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherInstanceInspector, resource_packs_row);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherInstanceInspector, shader_packs_row);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherInstanceInspector, worlds_row);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherInstanceInspector, servers_row);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherInstanceInspector, folder_row);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherInstanceInspector, logs_row);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherInstanceInspector, mods_badge);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherInstanceInspector, resource_packs_badge);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherInstanceInspector, shader_packs_badge);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherInstanceInspector, worlds_badge);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherInstanceInspector, servers_badge);
}

static void
nuvashalauncher_instance_inspector_init (NuvashaLauncherInstanceInspector *self)
{
  static const char *metadata[] = {
    "notify::name", "notify::minecraft-version", "notify::loader", "notify::loader-version",
    "notify::play-seconds", "notify::launch-count", "notify::created-at"
  };

  gtk_widget_init_template (GTK_WIDGET (self));
  gtk_widget_set_sensitive (GTK_WIDGET (self), FALSE);
  self->instance_signals = g_signal_group_new (NUVASHALAUNCHER_TYPE_INSTANCE);
  for (guint i = 0; i < G_N_ELEMENTS (metadata); i++)
    g_signal_group_connect_object (self->instance_signals, metadata[i],
                                   G_CALLBACK (on_metadata_changed), self, 0);
  g_signal_group_connect_object (self->instance_signals, "notify::icon",
                                 G_CALLBACK (on_icon_changed), self, 0);
  g_signal_group_connect_object (self->instance_signals, "notify::directory",
                                 G_CALLBACK (on_directory_changed), self, 0);
  g_signal_connect_swapped (self, "map", G_CALLBACK (load_details), self);
  g_signal_connect_swapped (self, "unmap", G_CALLBACK (stop_jobs), self);

  bind_page_trigger (self, GTK_WIDGET (self->mods_row), "activated", "mods");
  bind_page_trigger (self, GTK_WIDGET (self->resource_packs_row), "activated", "resource-packs");
  bind_page_trigger (self, GTK_WIDGET (self->shader_packs_row), "activated", "shader-packs");
  bind_page_trigger (self, GTK_WIDGET (self->worlds_row), "activated", "worlds");
  bind_page_trigger (self, GTK_WIDGET (self->servers_row), "activated", "servers");
  bind_page_trigger (self, GTK_WIDGET (self->logs_row), "activated", "logs");
  g_signal_connect_object (self->folder_row, "activated",
                           G_CALLBACK (on_folder_activated), self, 0);
}

NuvashaLauncherInstanceInspector *
nuvashalauncher_instance_inspector_new (void)
{
  return g_object_new (NUVASHALAUNCHER_TYPE_INSTANCE_INSPECTOR, NULL);
}
