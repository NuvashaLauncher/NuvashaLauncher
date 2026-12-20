/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* NuvashaLauncherContentPage shows installed content and the compatible Modrinth
 * catalog for one instance. The content type supplies the folder, loader
 * filter, file extensions, title, and icon.
 *
 * Async callbacks hold the page weakly: a closed page must be safe to
 * destroy while a scan, search, or version lookup is still running. */

#include "content-page.h"
#include "pages/instance/instance-page-private.h"
#include "content/content-index.h"
#include "content/content-format.h"
#include "widgets/ui-feedback.h"
#include "download/download.h"
#include "download/downloads.h"
#include "util/i18n.h"
#include "widgets/icons.h"
#include "util/settings.h"

#include <glib/gstdio.h>
#include <string.h>

#include "content-page-private.h"
#include "content/content-files-private.h"
#include "util/task.h"

G_DEFINE_FINAL_TYPE (NuvashaLauncherContentPage, nuvashalauncher_content_page, GTK_TYPE_BOX)

static void
nuvashalauncher_content_page_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  GTK_WIDGET_CLASS (nuvashalauncher_content_page_parent_class)->size_allocate (widget, width, height, baseline);

  NuvashaLauncherContentPage *self = NUVASHALAUNCHER_CONTENT_PAGE (widget);
  gboolean narrow = width > 0 && width < 720;

  if (self->bar == NULL)
    return;
  gtk_orientable_set_orientation (GTK_ORIENTABLE (self->bar),
                                  narrow ? GTK_ORIENTATION_VERTICAL
                                         : GTK_ORIENTATION_HORIZONTAL);
  gtk_widget_set_hexpand (GTK_WIDGET (self->bar_spacer), !narrow);
  gtk_widget_set_vexpand (GTK_WIDGET (self->bar_spacer), narrow);
}

void update_batch_next (NuvashaLauncherContentPage *self);
void plan_stopped (NuvashaLauncherContentPage *self);

static void
folder_open_request_free (gpointer data)
{
  PageWatch *request = data;
  page_watch_free (request);
}

static void
open_finished (GObject *source, GAsyncResult *result,
               gpointer user_data)
{
  PageWatch *request = user_data;
  g_autoptr (GError) error = NULL;

  if (!gtk_file_launcher_launch_finish (GTK_FILE_LAUNCHER (source), result, &error) &&
      !g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
    {
      g_autofree char *message =
        g_strdup_printf (_("The folder could not be opened: %s"),
                         nuvashalauncher_error_message (error));
      if (request->page != NULL)
        show_error (request->page, message, error);
    }

  folder_open_request_free (request);
}

void
nuvashalauncher_content_page_on_open_folder_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherContentPage *self = NUVASHALAUNCHER_CONTENT_PAGE (user_data);

  /* The folder may not exist yet on a fresh instance: asking the desktop
     to open a path that is not there only confuses it. Create it first,
     empty, ready for files. */
  g_autoptr (GError) create_error = NULL;
  if (!nuvashalauncher_content_ensure_folder (self->folder, &create_error))
    {
      g_autofree char *message =
        g_strdup_printf (_("Cannot create “%s”: %s"), self->folder,
                           nuvashalauncher_error_message (create_error));

      show_error (self, message, create_error);
      return;
    }

  /* Open the folder through GtkFileLauncher (XDG OpenURI portal). */
  {
    g_autoptr (GFile) file = g_file_new_for_path (self->folder);
    g_autoptr (GtkFileLauncher) launcher = gtk_file_launcher_new (file);
    GtkRoot *root = gtk_widget_get_root (GTK_WIDGET (self));
    PageWatch *request = page_watch_new (self);
    gtk_file_launcher_launch (launcher,
                              GTK_IS_WINDOW (root) ? GTK_WINDOW (root) : NULL,
                              NULL, open_finished, request);
  }
}

char *
content_page_base_directory (NuvashaLauncherContentPage *self)
{
  char *directory = NULL;

  if (self->base_directory != NULL)
    return g_strdup (self->base_directory);

  g_object_get (self->instance, "directory", &directory, NULL);
  return directory;
}

NuvashaLauncherContentPage *
nuvashalauncher_content_page_new (NuvashaLauncherInstance *instance, NuvashaLauncherContentType type)
{
  return nuvashalauncher_content_page_new_with_base (instance, type, NULL);
}

void
nuvashalauncher_content_page_bind_world_launcher (NuvashaLauncherContentPage *self,
                                                  NuvashaLauncher *launcher)
{
  g_set_object (&self->world_launcher, launcher);
}

gboolean
content_page_can_edit (NuvashaLauncherContentPage *self)
{
  if (nuvashalauncher_instance_is_updating_modpack (self->instance))
    {
      show_toast (self, _("The instance is updating its modpack."));
      return FALSE;
    }

  if (self->world_launcher == NULL ||
      !nuvashalauncher_launch_state_is_busy (nuvashalauncher_launcher_get_state (self->world_launcher)))
    return TRUE;

  show_toast (self, _("Stop Minecraft before changing this world."));
  return FALSE;
}

static void sync_content_monitors (NuvashaLauncherContentPage *self);

static gboolean
refresh_changed_content (gpointer user_data)
{
  NuvashaLauncherContentPage *self = user_data;
  self->installed.folder_refresh_source = 0;

  if (gtk_widget_get_mapped (GTK_WIDGET (self)) && self->stack != NULL &&
      g_strcmp0 (adw_view_stack_get_visible_child_name (self->stack), "installed") == 0)
    {
      sync_content_monitors (self);
      if (!self->install_model->updating)
        rescan_installed (self);
    }

  return G_SOURCE_REMOVE;
}

static void
on_content_folder_changed (GFileMonitor *monitor, GFile *file, GFile *other,
                            GFileMonitorEvent event, gpointer user_data)
{
  NuvashaLauncherContentPage *self = user_data;

  if (event == G_FILE_MONITOR_EVENT_CHANGED || event == G_FILE_MONITOR_EVENT_ATTRIBUTE_CHANGED)
    return;

  if (monitor == self->installed.parent_monitor)
    {
      g_autoptr (GFile) folder = g_file_new_for_path (self->folder);
      if (!g_file_equal (folder, file) && (other == NULL || !g_file_equal (folder, other)))
        return;
      g_clear_object (&self->installed.folder_monitor);
    }
  else
    {
      g_autofree char *name = g_file_get_basename (file);
      g_autofree char *new_name = other != NULL ? g_file_get_basename (other) : NULL;
      if (name != NULL && name[0] == '.' && (new_name == NULL || new_name[0] == '.'))
        return;
    }

  g_clear_handle_id (&self->installed.folder_refresh_source, g_source_remove);
  self->installed.folder_refresh_source = g_timeout_add (250, refresh_changed_content, self);
}

static void
sync_content_monitors (NuvashaLauncherContentPage *self)
{
  if (!gtk_widget_get_mapped (GTK_WIDGET (self)) || self->folder == NULL || self->stack == NULL ||
      g_strcmp0 (adw_view_stack_get_visible_child_name (self->stack), "installed") != 0)
    {
      g_clear_handle_id (&self->installed.folder_refresh_source, g_source_remove);
      g_clear_object (&self->installed.folder_monitor);
      g_clear_object (&self->installed.parent_monitor);
      return;
    }

  g_autoptr (GFile) folder = g_file_new_for_path (self->folder);
  if (self->installed.parent_monitor == NULL)
    {
      g_autoptr (GFile) parent = g_file_get_parent (folder);
      self->installed.parent_monitor = g_file_monitor_directory (
        parent, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL);
      if (self->installed.parent_monitor != NULL)
        g_signal_connect_object (self->installed.parent_monitor, "changed",
                                 G_CALLBACK (on_content_folder_changed), self, 0);
    }
  if (self->installed.folder_monitor == NULL && g_file_test (self->folder, G_FILE_TEST_IS_DIR))
    {
      self->installed.folder_monitor = g_file_monitor_directory (
        folder, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL);
      if (self->installed.folder_monitor != NULL)
        g_signal_connect_object (self->installed.folder_monitor, "changed",
                                 G_CALLBACK (on_content_folder_changed), self, 0);
    }
}

static void
on_content_view_changed (NuvashaLauncherContentPage *self)
{
  sync_content_monitors (self);
  if (self->installed.parent_monitor != NULL && self->installed.loaded &&
      !self->install_model->updating)
    rescan_installed (self);
}

NuvashaLauncherContentPage *
nuvashalauncher_content_page_new_with_base (NuvashaLauncherInstance *instance,
                                            NuvashaLauncherContentType type,
                                            const char *base_directory)
{
  NuvashaLauncherContentPage *self = NULL;
  g_autofree char *directory = NULL;
  const char *loader = NULL;
  NuvashaLauncherLoader value = NUVASHALAUNCHER_LOADER_VANILLA;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE (instance), NULL);

  self = g_object_new (NUVASHALAUNCHER_TYPE_CONTENT_PAGE, NULL);
  self->instance = g_object_ref (instance);
  self->type = type;
  self->minecraft_version = instance_string (instance, "minecraft-version");
  self->browse.model = nuvashalauncher_content_browser_model_new ();
  self->installed.scan = g_cancellable_new ();

  if (base_directory != NULL && *base_directory != '\0')
    {
      self->base_directory = g_strdup (base_directory);
      self->folder = nuvashalauncher_content_folder_path (base_directory, type);
    }
  else
    {
      g_object_get (instance, "directory", &directory, NULL);
      if (directory != NULL)
        self->folder = nuvashalauncher_content_folder_path (directory, type);
    }

  /* Mods require a non-vanilla loader. */
  g_object_get (instance, "loader", &value, NULL);

  if (nuvashalauncher_content_type_needs_loader (type))
    {
      if (value == NUVASHALAUNCHER_LOADER_VANILLA)
        {
          adw_status_page_set_icon_name (self->no_loader_status,
                                         nuvashalauncher_content_type_icon (type));
          gtk_widget_set_visible (GTK_WIDGET (self->no_loader_status), TRUE);
          gtk_widget_set_visible (GTK_WIDGET (self->toasts), FALSE);
          self->stack = NULL;
          return self;
        }
    }

  /* Modrinth expects lowercase loader names. */
  g_object_get (instance, "loader", &value, NULL);
  loader = nuvashalauncher_loader_to_string (value);
  self->loader = loader != NULL ? g_strdup (loader) : NULL;

  self->installed.identifying = FALSE;

  nuvashalauncher_content_page_build_installed (self);
  nuvashalauncher_content_page_build_browse (self);

  g_signal_connect_object (self->stack, "notify::visible-child-name",
                           G_CALLBACK (nuvashalauncher_content_page_on_stack_switched),
                           self, 0);

  g_signal_connect_object (self->stack, "notify::visible-child-name",
                           G_CALLBACK (on_content_view_changed), self, G_CONNECT_SWAPPED);
  g_signal_connect (self, "map", G_CALLBACK (on_content_view_changed), NULL);
  g_signal_connect (self, "unmap", G_CALLBACK (on_content_view_changed), NULL);

  nuvashalauncher_content_page_build_bar (self);
  nuvashalauncher_content_page_sync_toolbar (self);

  return self;
}

static void
nuvashalauncher_content_page_dispose (GObject *object)
{
  NuvashaLauncherContentPage *self = NUVASHALAUNCHER_CONTENT_PAGE (object);

  if (self->header_bar != NULL)
    nuvashalauncher_content_page_detach_header (self, self->header_bar);
  watch_widget (&self->header_bar, NULL);

  /* The widget tree may be freed while the page is still answering a
   * request of its own: nothing of it is touched afterwards. */
  self->toasts = NULL;
  self->banner = NULL;
  self->stack = NULL;
  self->bar = NULL;
  self->bar_spacer = NULL;
  self->switcher_installed = NULL;
  self->switcher_browse = NULL;
  /* Release the toolbar widgets retained by the page. */
  g_clear_object (&self->installed.actions);
  g_clear_object (&self->search_stack);
  g_clear_object (&self->header_search_clamp);
  g_clear_object (&self->switcher);
  if (self->installed.update_popover != NULL &&
      gtk_widget_get_parent (GTK_WIDGET (self->installed.update_popover)) != NULL)
    gtk_widget_unparent (GTK_WIDGET (self->installed.update_popover));
  watch_widget (&self->installed.update_popover, NULL);
  self->installed.list_view = NULL;
  self->installed.scroller = NULL;
  self->installed.status = NULL;
  self->installed.loading = NULL;
  self->installed.update_content = NULL;
  self->installed.update_spinner = NULL;
  self->installed.update_phase = NULL;
  self->installed.update_count = NULL;
  self->installed.update_bar = NULL;
  self->installed.update_cancel = NULL;
  self->installed.search_bar = NULL;
  self->installed.search_entry = NULL;
  self->installed.search_button = NULL;
  self->installed.update_all = NULL;
  self->browse.list_view = NULL;
  self->browse.results_scroller = NULL;
  self->browse.results_status = NULL;
  self->browse.results_loading = NULL;
  self->browse.search_bar = NULL;
  self->browse.search_entry = NULL;
  self->browse.filter_box = NULL;
  self->browse.filter_popover = NULL;
  self->browse.loading_more = NULL;
  self->browse.retry_row = NULL;
  self->browse.retry_label = NULL;

  if (self->browse.model->debounce_source != 0)
    {
      /* Through the model, which is where this source is registered: a
         scope left holding the id would take down whatever source is
         given the same id next. */
      nuvashalauncher_task_scope_remove_source (self->browse.model->scope,
                                    self->browse.model->debounce_source);
      self->browse.model->debounce_source = 0;
    }

  nuvashalauncher_content_page_stop_update_check (self);
  g_clear_handle_id (&self->installed.folder_refresh_source, g_source_remove);
  g_clear_object (&self->installed.folder_monitor);
  g_clear_object (&self->installed.parent_monitor);
  g_clear_handle_id (&self->installed.index_flush_source, g_source_remove);
  g_cancellable_cancel (self->installed.scan);
  g_clear_object (&self->installed.scan);
  g_cancellable_cancel (self->installed.update_cancellable);
  g_clear_object (&self->installed.update_cancellable);

  self->install_model->updating = FALSE;

  g_clear_object (&self->world_launcher);
  g_clear_object (&self->instance);
  if (self->installed.filter != NULL)
    gtk_custom_filter_set_filter_func (self->installed.filter, NULL, NULL, NULL);
  nuvashalauncher_content_page_clear_installed_items (self);
  g_clear_object (&self->installed.filter_model);
  g_clear_object (&self->installed.filter);
  g_clear_object (&self->installed.store);
  g_clear_object (&self->browse.store);

  gtk_widget_dispose_template (GTK_WIDGET (self), NUVASHALAUNCHER_TYPE_CONTENT_PAGE);
  G_OBJECT_CLASS (nuvashalauncher_content_page_parent_class)->dispose (object);
}

static void
nuvashalauncher_content_page_finalize (GObject *object)
{
  NuvashaLauncherContentPage *self = NUVASHALAUNCHER_CONTENT_PAGE (object);

  g_clear_pointer (&self->installed.files, g_ptr_array_unref);
  g_clear_pointer (&self->installed.items, g_hash_table_unref);
  g_clear_pointer (&self->installed.auto_disabled, g_hash_table_unref);
  g_clear_pointer (&self->installed.search_needle, g_free);
  g_clear_pointer (&self->browse.selected_projects, g_hash_table_unref);
  nuvashalauncher_content_browser_model_free (self->browse.model);
  self->browse.model = NULL;
  nuvashalauncher_content_install_model_free (self->install_model);
  self->install_model = NULL;
  g_free (self->minecraft_version);
  g_free (self->loader);
  g_free (self->base_directory);
  g_free (self->folder);

  G_OBJECT_CLASS (nuvashalauncher_content_page_parent_class)->finalize (object);
}

static void
nuvashalauncher_content_page_class_init (NuvashaLauncherContentPageClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  object_class->dispose = nuvashalauncher_content_page_dispose;
  object_class->finalize = nuvashalauncher_content_page_finalize;
  widget_class->size_allocate = nuvashalauncher_content_page_size_allocate;

  gtk_widget_class_set_template_from_resource (
    widget_class, "/io/github/nuvashalauncher/nuvashalauncher/ui/content-page.ui");
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherContentPage, no_loader_status);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherContentPage, toasts);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherContentPage, banner);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherContentPage, bar);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherContentPage, bar_spacer);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherContentPage, switcher);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherContentPage, switcher_installed);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherContentPage, switcher_browse);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherContentPage, stack);
}

static void
nuvashalauncher_content_page_init (NuvashaLauncherContentPage *self)
{
  self->install_model = nuvashalauncher_content_install_model_new ();
  gtk_widget_init_template (GTK_WIDGET (self));
  g_object_ref (self->switcher);
}

PageWatch *
page_watch_new (NuvashaLauncherContentPage *self)
{
  PageWatch *watch = g_new0 (PageWatch, 1);

  watch->page = self;
  g_object_add_weak_pointer (G_OBJECT (self), (gpointer *) &watch->page);
  return watch;
}

void
page_watch_free (PageWatch *watch)
{
  if (watch == NULL)
    return;

  if (watch->operation != NULL)
    nuvashalauncher_task_scope_unref (watch->operation);

  if (watch->page != NULL)
    g_object_remove_weak_pointer (G_OBJECT (watch->page),
                                  (gpointer *) &watch->page);

  g_free (watch);
}

/* Points @field at @widget and watches it: when the widget is destroyed
 * the field becomes NULL before anything can touch it. Used for the
 * widgets of the page of a project, which the page owns. */
void
watch_widget (gpointer field, GtkWidget *widget)
{
  GtkWidget **target = field;

  if (*target != NULL)
    g_object_remove_weak_pointer (G_OBJECT (*target), field);

  *target = widget;

  if (widget != NULL)
    g_object_add_weak_pointer (G_OBJECT (widget), field);
}

void
show_toast (NuvashaLauncherContentPage *self, const char *message)
{
  nuvashalauncher_ui_show_toast (GTK_WIDGET (self), GTK_WIDGET (self->toasts), message);
}

void
on_banner_dismiss (AdwBanner *banner G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherContentPage *self = NUVASHALAUNCHER_CONTENT_PAGE (user_data);

  if (self->banner != NULL)
    adw_banner_set_revealed (ADW_BANNER (self->banner), FALSE);
}
