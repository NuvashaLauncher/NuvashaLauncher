/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#define _GNU_SOURCE

#include "config.h"
#include "loaders/loaders.h"
#include "util/task.h"
#include "java/java.h"
#include "main-window-private.h"
#include "pages/instance/instance-page.h"
#include "util/i18n.h"
#include "widgets/texture-lru.h"
#include "widgets/ui-feedback.h"

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <glib/gstdio.h>
#include <sys/stat.h>

#define INSTANCE_ROW_ICON_PIXEL_SIZE 48
#define INSTANCE_ICON_LRU_MAX 256

/* Virtualized instance-list row rendering and actions. */

static NuvashaLauncherAppTextureCache instance_icon_cache = {
  .max_entries = INSTANCE_ICON_LRU_MAX,
};

__attribute__ ((destructor)) static void
clear_cached_instance_row_caches (void)
{
  nuvashalauncher_app_texture_cache_dispose (&instance_icon_cache);
}

void
nuvashalauncher_instance_icon_cache_clear (void)
{
  nuvashalauncher_app_texture_cache_clear (&instance_icon_cache);
}

static GdkTexture *
get_fallback_pack_texture (void)
{
  static const char *cache_key = "resource:" NUVASHALAUNCHER_RESOURCE_PATH "/fallback.png";
  GdkTexture *cached =
    nuvashalauncher_app_texture_cache_lookup (&instance_icon_cache, cache_key);

  if (cached != NULL)
    return g_object_ref (cached);

  GdkTexture *texture = gdk_texture_new_from_resource (
    NUVASHALAUNCHER_RESOURCE_PATH "/fallback.png");
  if (texture != NULL)
    nuvashalauncher_app_texture_cache_insert (&instance_icon_cache, cache_key, texture);
  return texture;
}

typedef struct {
  NuvashaLauncherMainWindow *main_window; /* borrowed */
  GtkListItem *list_item;                /* borrowed */
  GtkImage *image;
  GtkLabel *title;
  GtkLabel *subtitle;
  GtkLabel *meta;
  GtkWidget *card;
  GtkWidget *play;

  NuvashaLauncherInstance *instance; /* borrowed while bound */
  GCancellable *icon_cancellable;
  gulong name_handler;
  gulong version_handler;
  gulong loader_handler;
  gulong icon_handler;
  gulong play_seconds_handler;
  gulong last_played_handler;
  guint refresh_timeout;
} InstanceRowWidgets;

static void
disconnect_instance_row (InstanceRowWidgets *rw)
{
  g_clear_handle_id (&rw->refresh_timeout, g_source_remove);
  if (rw->instance != NULL)
    {
      g_clear_signal_handler (&rw->name_handler, rw->instance);
      g_clear_signal_handler (&rw->version_handler, rw->instance);
      g_clear_signal_handler (&rw->loader_handler, rw->instance);
      g_clear_signal_handler (&rw->icon_handler, rw->instance);
      g_clear_signal_handler (&rw->play_seconds_handler, rw->instance);
      g_clear_signal_handler (&rw->last_played_handler, rw->instance);
      rw->instance = NULL;
    }
  if (rw->icon_cancellable != NULL)
    {
      g_cancellable_cancel (rw->icon_cancellable);
      g_clear_object (&rw->icon_cancellable);
    }
}

static void
instance_row_widgets_free (gpointer ptr)
{
  InstanceRowWidgets *rw = ptr;

  if (rw == NULL)
    return;
  disconnect_instance_row (rw);
  g_free (rw);
}

static void
set_placeholder_icon (GtkImage *image)
{
  g_autoptr (GdkTexture) texture = get_fallback_pack_texture ();

  if (texture != NULL)
    gtk_image_set_from_paintable (image, GDK_PAINTABLE (texture));
  else
    gtk_image_set_from_icon_name (image, "applications-games-symbolic");
}

typedef struct {
  char *primary_path;
  char *default_path;
  char *cache_key;
  int pixel_size;
  GdkPixbuf *pixbuf;
} InstanceIconRequest;

static void
instance_icon_request_free (gpointer ptr)
{
  InstanceIconRequest *req = ptr;

  if (req == NULL)
    return;
  g_free (req->primary_path);
  g_free (req->default_path);
  g_free (req->cache_key);
  g_clear_object (&req->pixbuf);
  g_free (req);
}

static GdkPixbuf *
load_scaled_icon (const char *path, int size)
{
  GStatBuf st;

  if (path == NULL || *path == '\0' || size <= 0)
    return NULL;
  if (g_stat (path, &st) != 0 || !S_ISREG (st.st_mode))
    return NULL;

  return gdk_pixbuf_new_from_file_at_scale (path, size, size, TRUE, NULL);
}

static void
instance_icon_worker_thread (GTask        *task,
                             gpointer      source_object G_GNUC_UNUSED,
                             gpointer      task_data,
                             GCancellable *cancellable)
{
  InstanceIconRequest *req = task_data;
  if (!g_cancellable_is_cancelled (cancellable))
    req->pixbuf = load_scaled_icon (req->primary_path, req->pixel_size);
  if (req->pixbuf == NULL && !g_cancellable_is_cancelled (cancellable))
    req->pixbuf = load_scaled_icon (req->default_path, req->pixel_size);

  g_task_return_boolean (task, req->pixbuf != NULL);
}

static void
on_instance_icon_loaded (GObject      *source,
                         GAsyncResult *result,
                         gpointer      user_data G_GNUC_UNUSED)
{
  GtkImage *image = GTK_IMAGE (source);
  GTask *task = G_TASK (result);

  if (g_cancellable_is_cancelled (g_task_get_cancellable (task)))
    return;

  InstanceIconRequest *req = g_task_get_task_data (task);
  if (!g_task_propagate_boolean (task, NULL) || req == NULL || req->pixbuf == NULL)
    {
      set_placeholder_icon (image);
      return;
    }

  g_autoptr (GdkTexture) texture = nuvashalauncher_texture_from_pixbuf (req->pixbuf);
  if (texture == NULL)
    return;

  if (req->cache_key != NULL)
    nuvashalauncher_app_texture_cache_insert (&instance_icon_cache, req->cache_key, texture);

  gtk_image_set_from_paintable (image, GDK_PAINTABLE (texture));
}

void
nuvashalauncher_load_instance_icon (GtkImage                 *image,
                                    NuvashaLauncherInstance *instance,
                                    int                       size,
                                    gboolean                  force_reload,
                                    GCancellable            **pending)
{
  g_cancellable_cancel (*pending);
  g_clear_object (pending);

  g_autofree char *path = NULL;
  g_autofree char *default_path = nuvashalauncher_instance_default_icon_path ();

  g_object_get (instance, "icon", &path, NULL);

  const char *lookup_key = (path != NULL && *path != '\0') ? path : default_path;

  int scale = MAX (1, gtk_widget_get_scale_factor (GTK_WIDGET (image)));
  int pixel_size = size * scale;
  g_autofree char *scaled_key =
    lookup_key != NULL ? g_strdup_printf ("%s@%dpx", lookup_key, pixel_size) : NULL;

  if (!force_reload && scaled_key != NULL)
    {
      GdkTexture *cached =
        nuvashalauncher_app_texture_cache_lookup (&instance_icon_cache, scaled_key);
      if (cached != NULL)
        {
          gtk_image_set_from_paintable (image, GDK_PAINTABLE (cached));
          return;
        }
    }

  set_placeholder_icon (image);
  if (scaled_key == NULL)
    return;

  InstanceIconRequest *req = g_new0 (InstanceIconRequest, 1);
  req->primary_path = g_steal_pointer (&path);
  req->default_path = g_steal_pointer (&default_path);
  req->cache_key = g_steal_pointer (&scaled_key);
  req->pixel_size = pixel_size;

  *pending = g_cancellable_new ();
  nuvashalauncher_task_scope_run_worker (
    nuvashalauncher_task_scope_new (G_OBJECT (image), *pending, on_instance_icon_loaded, NULL),
    instance_icon_worker_thread, req, instance_icon_request_free);
}

static void
row_start_icon_load (InstanceRowWidgets *rw, gboolean force_reload)
{
  if (rw->instance != NULL)
    nuvashalauncher_load_instance_icon (rw->image, rw->instance, INSTANCE_ROW_ICON_PIXEL_SIZE,
                                       force_reload, &rw->icon_cancellable);
}

static void
on_row_icon_changed (GObject *object G_GNUC_UNUSED,
                     GParamSpec *pspec G_GNUC_UNUSED,
                     gpointer user_data)
{
  row_start_icon_load (user_data, TRUE);
}

static char *
format_compact_meta (gint64 last_played, guint64 play_seconds)
{
  g_autofree char *recency = NULL;
  g_autofree char *duration = NULL;

  if (last_played > 0)
    {
      gint64 now = g_get_real_time () / G_USEC_PER_SEC;
      gint64 diff = now > last_played ? now - last_played : 0;

      g_autoptr (GDateTime) played = g_date_time_new_from_unix_local (last_played);
      g_autoptr (GDateTime) today = g_date_time_new_now_local ();
      g_autoptr (GDateTime) yesterday = g_date_time_add_days (today, -1);

      if (played != NULL &&
          g_date_time_get_year (played) == g_date_time_get_year (yesterday) &&
          g_date_time_get_day_of_year (played) == g_date_time_get_day_of_year (yesterday))
        recency = g_strdup (_("Yesterday"));
      else if (diff < 3600)
        recency = g_strdup_printf (_("%lldm ago"), (long long) MAX (1, diff / 60));
      else if (diff < 86400)
        recency = g_strdup_printf (_("%lldh ago"), (long long) (diff / 3600));
      else if (diff < 86400 * 30)
        recency = g_strdup_printf (_("%lldd ago"), (long long) (diff / 86400));
      else
        {
          long long months = diff / (86400 * 30);
          recency = g_strdup_printf (ngettext ("%lld month ago", "%lld months ago", months),
                                     months);
        }
    }

  if (play_seconds >= 3600)
    duration = g_strdup_printf (_("%lluh"), (unsigned long long) (play_seconds / 3600));
  else if (play_seconds >= 60)
    duration = g_strdup_printf (_("%llum"), (unsigned long long) (play_seconds / 60));

  if (recency != NULL && duration != NULL)
    return g_strdup_printf ("%s · %s", recency, duration);
  if (recency != NULL)
    return g_steal_pointer (&recency);
  return g_steal_pointer (&duration);
}

static void
row_update_labels (InstanceRowWidgets *rw)
{
  g_autofree char *name = NULL;
  g_autofree char *minecraft_version = NULL;
  g_autofree char *subtitle = NULL;
  g_autofree char *meta = NULL;
  NuvashaLauncherLoader loader = NUVASHALAUNCHER_LOADER_VANILLA;
  guint64 play_seconds = 0;
  gint64 last_played = 0;
  const char *loader_name = NULL;

  if (rw->instance == NULL)
    return;

  g_object_get (rw->instance,
                "name", &name,
                "minecraft-version", &minecraft_version,
                "loader", &loader,
                "play-seconds", &play_seconds,
                "last-played-at", &last_played,
                NULL);

  loader_name = nuvashalauncher_loader_display_name (loader);
  if (loader_name != NULL && loader_name[0] != '\0')
    {
      subtitle = g_strdup_printf ("%s %s",
                                  minecraft_version != NULL ? minecraft_version : "",
                                  loader_name);
    }
  else
    subtitle = g_strdup (minecraft_version != NULL ? minecraft_version : "");

  gtk_label_set_text (rw->title, name != NULL ? name : "");
  gtk_label_set_text (rw->subtitle, subtitle);

  meta = format_compact_meta (last_played, play_seconds);
  gtk_label_set_text (rw->meta, meta != NULL ? meta : "");
  gtk_widget_set_visible (GTK_WIDGET (rw->meta), meta != NULL && *meta != '\0');
}

static gboolean
refresh_row_time (gpointer user_data)
{
  row_update_labels (user_data);
  return G_SOURCE_CONTINUE;
}

static void
on_row_labels_changed (GObject *object G_GNUC_UNUSED,
                       GParamSpec *pspec G_GNUC_UNUSED,
                       gpointer user_data)
{
  row_update_labels (user_data);
}

static void
on_settings_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  InstanceRowWidgets *rw = user_data;

  if (rw->main_window != NULL && rw->instance != NULL)
    open_instance_dialog (rw->main_window, rw->instance);
}

static void
on_play_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  InstanceRowWidgets *rw = user_data;
  NuvashaLauncherMainWindow *self = rw->main_window;

  if (self == NULL || self->model == NULL || self->model->manager == NULL ||
      rw->instance == NULL)
    return;

  const char *id = nuvashalauncher_instance_get_id (rw->instance);
  NuvashaLauncher *launcher = window_launcher (self, id);

  if (launcher == NULL)
    return;

  /* Stop busy instances; start idle ones. */
  if (nuvashalauncher_launch_state_is_busy (nuvashalauncher_launcher_get_state (launcher)))
    nuvashalauncher_ui_confirm_stop (GTK_WIDGET (self), launcher);
  else
    {
      NuvashaLauncherInstance *instance = nuvashalauncher_launcher_get_instance (launcher);
      g_autofree char *java_path = NULL;

      if (instance != NULL)
        g_object_get (instance, "java-path", &java_path, NULL);
      if (java_path != NULL &&
          !nuvashalauncher_java_is_executable (java_path))
        nuvashalauncher_instance_manager_set_string (self->model->manager, instance,
                                                     "java-path", NULL, NULL);

      nuvashalauncher_launcher_set_quick_play (launcher, NULL, NULL);
      nuvashalauncher_launcher_start (launcher);
    }
}

static GdkContentProvider *
on_instance_drag_prepare (GtkDragSource *source G_GNUC_UNUSED,
                          double x G_GNUC_UNUSED, double y G_GNUC_UNUSED,
                          gpointer user_data)
{
  InstanceRowWidgets *rw = user_data;
  if (rw->instance == NULL)
    return NULL;
  if (rw->main_window->ui.search_needle != NULL &&
      rw->main_window->ui.search_needle[0] != '\0')
    return NULL;

  return gdk_content_provider_new_typed (NUVASHALAUNCHER_TYPE_INSTANCE, rw->instance);
}

static gboolean
on_instance_drop (GtkDropTarget *target G_GNUC_UNUSED, const GValue *value,
                   double x G_GNUC_UNUSED, double y G_GNUC_UNUSED, gpointer user_data)
{
  InstanceRowWidgets *rw = user_data;

  if (rw->instance == NULL || !G_VALUE_HOLDS (value, NUVASHALAUNCHER_TYPE_INSTANCE))
    return FALSE;

  NuvashaLauncherInstanceManager *manager = rw->main_window->model->manager;
  GListStore *store = nuvashalauncher_instance_manager_get_instances (manager);
  NuvashaLauncherInstance *dragged = g_value_get_object (value);
  guint from, to;

  if (dragged == NULL || !g_list_store_find (store, dragged, &from) ||
      !g_list_store_find (store, rw->instance, &to))
    return FALSE;

  if (from == to)
    return TRUE;

  guint first = MIN (from, to);
  guint count = MAX (from, to) - first + 1;
  g_autoptr (GPtrArray) original = g_ptr_array_new_with_free_func (g_object_unref);
  g_autofree gpointer *reordered = g_new (gpointer, count);
  for (guint i = 0; i < count; i++)
    g_ptr_array_add (original, g_list_model_get_item (G_LIST_MODEL (store), first + i));

  for (guint i = 0, j = 0; i < count; i++)
    {
      if (first + i == to)
        reordered[i] = dragged;
      else
        {
          if (first + j == from)
            j++;
          reordered[i] = original->pdata[j++];
        }
    }

  g_list_store_splice (store, first, count, reordered, count);
  g_autoptr (GError) error = NULL;
  if (!nuvashalauncher_instance_manager_save (manager, &error))
    {
      g_list_store_splice (store, first, count, original->pdata, count);
      g_warning ("Could not save instance order: %s", error->message);
      return FALSE;
    }
  return TRUE;
}

static void
instance_row_setup (GtkSignalListItemFactory *factory G_GNUC_UNUSED,
                    GtkListItem              *list_item,
                    gpointer                  user_data)
{
  NuvashaLauncherMainWindow *self = NUVASHALAUNCHER_MAIN_WINDOW (user_data);
  InstanceRowWidgets *rw = g_new0 (InstanceRowWidgets, 1);

  rw->main_window = self;
  rw->list_item = list_item;

  g_autoptr (GtkBuilder) builder =
    gtk_builder_new_from_resource (NUVASHALAUNCHER_RESOURCE_PATH "/ui/instance-row.ui");
  GtkBox *card = GTK_BOX (gtk_builder_get_object (builder, "card"));

  rw->card = GTK_WIDGET (card);
  rw->image = GTK_IMAGE (gtk_builder_get_object (builder, "image"));
  rw->title = GTK_LABEL (gtk_builder_get_object (builder, "title"));
  rw->subtitle = GTK_LABEL (gtk_builder_get_object (builder, "subtitle"));
  rw->meta = GTK_LABEL (gtk_builder_get_object (builder, "meta"));

  GtkWidget *settings_button = GTK_WIDGET (gtk_builder_get_object (builder, "settings_button"));
  g_signal_connect (settings_button, "clicked", G_CALLBACK (on_settings_clicked), rw);

  rw->play = nuvashalauncher_ui_play_button_new (NULL);
  g_signal_connect (rw->play, "clicked", G_CALLBACK (on_play_clicked), rw);
  gtk_box_append (card, rw->play);

  GtkDragSource *drag = gtk_drag_source_new ();
  gtk_drag_source_set_actions (drag, GDK_ACTION_MOVE);
  g_signal_connect (drag, "prepare", G_CALLBACK (on_instance_drag_prepare), rw);
  g_signal_connect (drag, "drag-begin", G_CALLBACK (nuvashalauncher_ui_set_drag_preview), NULL);
  gtk_widget_add_controller (GTK_WIDGET (card), GTK_EVENT_CONTROLLER (drag));

  GtkDropTarget *drop = gtk_drop_target_new (NUVASHALAUNCHER_TYPE_INSTANCE, GDK_ACTION_MOVE);
  g_signal_connect (drop, "drop", G_CALLBACK (on_instance_drop), rw);
  gtk_widget_add_controller (GTK_WIDGET (card), GTK_EVENT_CONTROLLER (drop));

  gtk_list_item_set_child (list_item, GTK_WIDGET (card));
  g_object_set_data_full (G_OBJECT (list_item), "nuvashalauncher-row-widgets",
                          rw, instance_row_widgets_free);
}

static void
instance_row_bind (GtkSignalListItemFactory *factory G_GNUC_UNUSED,
                   GtkListItem              *list_item,
                   gpointer                  user_data G_GNUC_UNUSED)
{
  InstanceRowWidgets *rw =
    g_object_get_data (G_OBJECT (list_item), "nuvashalauncher-row-widgets");
  NuvashaLauncherInstance *instance = gtk_list_item_get_item (list_item);

  if (rw == NULL || instance == NULL)
    return;

  rw->instance = instance;
  rw->refresh_timeout = g_timeout_add_seconds (60, refresh_row_time, rw);
  row_update_labels (rw);

  rw->name_handler = g_signal_connect (
    instance, "notify::name", G_CALLBACK (on_row_labels_changed), rw);
  rw->version_handler = g_signal_connect (
    instance, "notify::minecraft-version", G_CALLBACK (on_row_labels_changed), rw);
  rw->loader_handler = g_signal_connect (
    instance, "notify::loader", G_CALLBACK (on_row_labels_changed), rw);
  rw->icon_handler = g_signal_connect (
    instance, "notify::icon", G_CALLBACK (on_row_icon_changed), rw);
  rw->play_seconds_handler = g_signal_connect (
    instance, "notify::play-seconds", G_CALLBACK (on_row_labels_changed), rw);
  rw->last_played_handler = g_signal_connect (
    instance, "notify::last-played-at", G_CALLBACK (on_row_labels_changed), rw);

  const char *id = nuvashalauncher_instance_get_id (instance);
  NuvashaLauncher *launcher = window_launcher (rw->main_window, id);

  nuvashalauncher_ui_play_button_set_launcher (rw->play, launcher);
  row_start_icon_load (rw, FALSE);
}

static void
instance_row_unbind (GtkSignalListItemFactory *factory G_GNUC_UNUSED,
                     GtkListItem              *list_item,
                     gpointer                  user_data G_GNUC_UNUSED)
{
  InstanceRowWidgets *rw =
    g_object_get_data (G_OBJECT (list_item), "nuvashalauncher-row-widgets");

  if (rw == NULL)
    return;


  disconnect_instance_row (rw);

  nuvashalauncher_ui_play_button_set_launcher (rw->play, NULL);
}

static void
instance_row_teardown (GtkSignalListItemFactory *factory G_GNUC_UNUSED,
                       GtkListItem              *list_item,
                       gpointer                  user_data G_GNUC_UNUSED)
{
  g_object_set_data (G_OBJECT (list_item), "nuvashalauncher-row-widgets", NULL);
}

GtkListItemFactory *
create_instance_row_factory (NuvashaLauncherMainWindow *self)
{
  GtkListItemFactory *factory = gtk_signal_list_item_factory_new ();

  g_signal_connect_object (factory, "setup", G_CALLBACK (instance_row_setup), self, 0);
  g_signal_connect (factory, "bind", G_CALLBACK (instance_row_bind), NULL);
  g_signal_connect (factory, "unbind", G_CALLBACK (instance_row_unbind), NULL);
  g_signal_connect (factory, "teardown", G_CALLBACK (instance_row_teardown), NULL);

  return factory;
}
