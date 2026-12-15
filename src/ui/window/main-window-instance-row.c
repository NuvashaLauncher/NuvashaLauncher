/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#define _GNU_SOURCE

#include "main-window-private.h"
#include "pages/instance/instance-page.h"
#include "util/i18n.h"
#include "widgets/ui-feedback.h"

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <glib/gstdio.h>
#include <sys/stat.h>

#define INSTANCE_ROW_ICON_PIXEL_SIZE 48
#define INSTANCE_ICON_LRU_MAX 256

/* Virtualized instance-list row rendering and actions. */

typedef struct {
  char *key;
  GdkTexture *texture;
} CachedInstanceIcon;

typedef struct {
  GHashTable *map; /* key -> GList* (node in order) */
  GQueue order;    /* head = MRU, tail = LRU */
} InstanceIconLru;

static GdkTexture *cached_fallback_pack_texture = NULL;
static GApplication *cached_instance_row_app = NULL;
static InstanceIconLru *cached_instance_icon_lru = NULL;

static void
cached_instance_icon_free (gpointer data)
{
  CachedInstanceIcon *entry = data;

  if (entry == NULL)
    return;
  g_free (entry->key);
  g_clear_object (&entry->texture);
  g_free (entry);
}

static void
instance_icon_lru_free (gpointer data)
{
  InstanceIconLru *lru = data;

  if (lru == NULL)
    return;
  /* Unref map first while keys stored inside entries are still valid. */
  g_clear_pointer (&lru->map, g_hash_table_unref);
  g_queue_clear_full (&lru->order, cached_instance_icon_free);
  g_free (lru);
}

static void
on_instance_row_app_weak_notify (gpointer  data G_GNUC_UNUSED,
                                 GObject  *where_the_object_was)
{
  if ((GObject *) cached_instance_row_app == where_the_object_was)
    {
      cached_instance_row_app = NULL;
      g_clear_object (&cached_fallback_pack_texture);
      g_clear_pointer (&cached_instance_icon_lru, instance_icon_lru_free);
    }
}

__attribute__ ((destructor)) static void
clear_cached_instance_row_caches (void)
{
  if (cached_instance_row_app != NULL)
    {
      g_object_weak_unref (G_OBJECT (cached_instance_row_app),
                           on_instance_row_app_weak_notify, NULL);
      cached_instance_row_app = NULL;
    }
  g_clear_object (&cached_fallback_pack_texture);
  g_clear_pointer (&cached_instance_icon_lru, instance_icon_lru_free);
}

static GApplication *
ensure_instance_row_app (void)
{
  GApplication *app = g_application_get_default ();

  if (app == NULL)
    return NULL;

  if (cached_instance_row_app != app)
    {
      if (cached_instance_row_app != NULL)
        g_object_weak_unref (G_OBJECT (cached_instance_row_app),
                             on_instance_row_app_weak_notify, NULL);
      g_clear_object (&cached_fallback_pack_texture);
      g_clear_pointer (&cached_instance_icon_lru, instance_icon_lru_free);
      cached_instance_row_app = app;
      g_object_weak_ref (G_OBJECT (app), on_instance_row_app_weak_notify, NULL);
    }

  return app;
}

static GdkTexture *
get_fallback_pack_texture (void)
{
  GApplication *app = ensure_instance_row_app ();

  if (app != NULL && cached_fallback_pack_texture != NULL)
    return g_object_ref (cached_fallback_pack_texture);

  GdkTexture *texture = gdk_texture_new_from_resource (
    "/io/github/nuvashalauncher/nuvashalauncher/fallback.png");
  if (texture != NULL && app != NULL)
    cached_fallback_pack_texture = g_object_ref (texture);
  return texture;
}

static InstanceIconLru *
instance_icon_cache (void)
{
  if (ensure_instance_row_app () == NULL)
    return NULL;

  if (cached_instance_icon_lru == NULL)
    {
      cached_instance_icon_lru = g_new0 (InstanceIconLru, 1);
      cached_instance_icon_lru->map = g_hash_table_new (g_str_hash, g_str_equal);
    }

  return cached_instance_icon_lru;
}

static GdkTexture *
instance_icon_cache_lookup (InstanceIconLru *lru, const char *key)
{
  if (lru == NULL || key == NULL)
    return NULL;

  GList *node = g_hash_table_lookup (lru->map, key);
  if (node == NULL)
    return NULL;

  if (node != lru->order.head)
    {
      g_queue_unlink (&lru->order, node);
      g_queue_push_head_link (&lru->order, node);
    }

  return ((CachedInstanceIcon *) node->data)->texture;
}

static void
instance_icon_cache_insert (InstanceIconLru *lru,
                            const char      *key,
                            GdkTexture      *texture)
{
  if (lru == NULL || key == NULL || texture == NULL)
    return;

  GList *existing = g_hash_table_lookup (lru->map, key);
  if (existing != NULL)
    {
      CachedInstanceIcon *entry = existing->data;
      g_set_object (&entry->texture, texture);
      if (existing != lru->order.head)
        {
          g_queue_unlink (&lru->order, existing);
          g_queue_push_head_link (&lru->order, existing);
        }
      return;
    }

  CachedInstanceIcon *entry = g_new0 (CachedInstanceIcon, 1);
  entry->key = g_strdup (key);
  entry->texture = g_object_ref (texture);
  g_queue_push_head (&lru->order, entry);
  g_hash_table_insert (lru->map, entry->key, lru->order.head);

  while (lru->order.length > INSTANCE_ICON_LRU_MAX)
    {
      GList *tail = g_queue_pop_tail_link (&lru->order);
      CachedInstanceIcon *evicted = tail->data;
      g_hash_table_remove (lru->map, evicted->key);
      cached_instance_icon_free (evicted);
      g_list_free_1 (tail);
    }
}

typedef struct {
  NuvashaLauncherMainWindow *main_window; /* borrowed */
  GtkListItem *list_item;                /* borrowed */
  GtkImage *image;
  GtkLabel *title;
  GtkLabel *subtitle;
  GtkWidget *card;
  GtkWidget *play;

  NuvashaLauncherInstance *instance; /* borrowed while bound */
  GCancellable *icon_cancellable;
  gulong name_handler;
  gulong version_handler;
  gulong loader_handler;
  gulong icon_handler;
} InstanceRowWidgets;

static void
instance_row_widgets_free (gpointer ptr)
{
  InstanceRowWidgets *rw = ptr;

  if (rw == NULL)
    return;
  if (rw->instance != NULL)
    {
      g_clear_signal_handler (&rw->name_handler, rw->instance);
      g_clear_signal_handler (&rw->version_handler, rw->instance);
      g_clear_signal_handler (&rw->loader_handler, rw->instance);
      g_clear_signal_handler (&rw->icon_handler, rw->instance);
      rw->instance = NULL;
    }
  if (rw->icon_cancellable != NULL)
    {
      g_cancellable_cancel (rw->icon_cancellable);
      g_clear_object (&rw->icon_cancellable);
    }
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

static void
instance_icon_worker_thread (GTask        *task,
                             gpointer      source_object G_GNUC_UNUSED,
                             gpointer      task_data,
                             GCancellable *cancellable)
{
  InstanceIconRequest *req = task_data;
  GStatBuf st;
  const char *chosen = NULL;

  if (g_cancellable_is_cancelled (cancellable))
    {
      g_task_return_boolean (task, FALSE);
      return;
    }

  if (req->primary_path != NULL && req->primary_path[0] != '\0' &&
      g_stat (req->primary_path, &st) == 0 && S_ISREG (st.st_mode))
    chosen = req->primary_path;
  else if (req->default_path != NULL && req->default_path[0] != '\0' &&
           g_stat (req->default_path, &st) == 0 && S_ISREG (st.st_mode))
    chosen = req->default_path;

  if (chosen != NULL)
    {
      int size = req->pixel_size > 0 ? req->pixel_size : INSTANCE_ROW_ICON_PIXEL_SIZE;
      req->pixbuf = gdk_pixbuf_new_from_file_at_scale (chosen, size, size, TRUE, NULL);
    }

  g_task_return_boolean (task, req->pixbuf != NULL);
}

static void
on_instance_icon_loaded (GObject      *source G_GNUC_UNUSED,
                         GAsyncResult *result,
                         gpointer      user_data)
{
  g_autoptr (GtkListItem) list_item = GTK_LIST_ITEM (user_data);
  GTask *task = G_TASK (result);
  GCancellable *cancellable = g_task_get_cancellable (task);

  if (g_cancellable_is_cancelled (cancellable))
    return;

  InstanceRowWidgets *rw =
    g_object_get_data (G_OBJECT (list_item), "nuvashalauncher-row-widgets");
  if (rw == NULL || rw->icon_cancellable != cancellable)
    return;

  g_clear_object (&rw->icon_cancellable);

  InstanceIconRequest *req = g_task_get_task_data (task);
  if (!g_task_propagate_boolean (task, NULL) || req == NULL || req->pixbuf == NULL)
    return;

  G_GNUC_BEGIN_IGNORE_DEPRECATIONS
  g_autoptr (GdkTexture) texture = gdk_texture_new_for_pixbuf (req->pixbuf);
  G_GNUC_END_IGNORE_DEPRECATIONS
  if (texture == NULL)
    return;

  if (req->cache_key != NULL)
    instance_icon_cache_insert (instance_icon_cache (), req->cache_key, texture);

  gtk_image_set_from_paintable (rw->image, GDK_PAINTABLE (texture));
}

static void
row_start_icon_load (InstanceRowWidgets *rw, gboolean force_reload)
{
  if (rw->instance == NULL)
    return;

  if (rw->icon_cancellable != NULL)
    {
      g_cancellable_cancel (rw->icon_cancellable);
      g_clear_object (&rw->icon_cancellable);
    }

  g_autofree char *path = NULL;
  g_autofree char *default_path = nuvashalauncher_instance_default_icon_path ();

  g_object_get (rw->instance, "icon", &path, NULL);

  const char *lookup_key = (path != NULL && *path != '\0') ? path : default_path;

  int scale = MAX (1, gtk_widget_get_scale_factor (GTK_WIDGET (rw->image)));
  int pixel_size = INSTANCE_ROW_ICON_PIXEL_SIZE * scale;
  g_autofree char *scaled_key =
    lookup_key != NULL ? g_strdup_printf ("%s@%dx", lookup_key, scale) : NULL;

  if (!force_reload && scaled_key != NULL)
    {
      GdkTexture *cached =
        instance_icon_cache_lookup (instance_icon_cache (), scaled_key);
      if (cached != NULL)
        {
          gtk_image_set_from_paintable (rw->image, GDK_PAINTABLE (cached));
          return;
        }
    }

  set_placeholder_icon (rw->image);

  if (scaled_key == NULL)
    return;

  InstanceIconRequest *req = g_new0 (InstanceIconRequest, 1);
  req->primary_path = g_steal_pointer (&path);
  req->default_path = g_steal_pointer (&default_path);
  req->cache_key = g_steal_pointer (&scaled_key);
  req->pixel_size = pixel_size;

  rw->icon_cancellable = g_cancellable_new ();
  g_autoptr (GTask) task = g_task_new (NULL, rw->icon_cancellable,
                                       on_instance_icon_loaded,
                                       g_object_ref (rw->list_item));
  g_task_set_task_data (task, req, instance_icon_request_free);
  g_task_run_in_thread (task, instance_icon_worker_thread);
}

static void
on_row_icon_changed (GObject *object G_GNUC_UNUSED,
                     GParamSpec *pspec G_GNUC_UNUSED,
                     gpointer user_data)
{
  row_start_icon_load (user_data, TRUE);
}

static void
row_update_labels (InstanceRowWidgets *rw)
{
  g_autofree char *name = NULL;
  g_autofree char *minecraft_version = NULL;
  g_autofree char *subtitle = NULL;
  NuvashaLauncherLoader loader = NUVASHALAUNCHER_LOADER_VANILLA;
  const char *loader_name = NULL;

  if (rw->instance == NULL)
    return;

  g_object_get (rw->instance,
                "name", &name,
                "minecraft-version", &minecraft_version,
                "loader", &loader,
                NULL);

  loader_name = nuvashalauncher_loader_to_string (loader);
  if (loader_name != NULL && loader_name[0] != '\0')
    {
      g_autofree char *capitalized = g_strdup (loader_name);

      /* "fabric" is written as "Fabric" in the row. */
      capitalized[0] = g_ascii_toupper (capitalized[0]);
      subtitle = g_strdup_printf ("%s %s",
                                  minecraft_version != NULL ? minecraft_version : "",
                                  capitalized);
    }
  else
    subtitle = g_strdup (minecraft_version != NULL ? minecraft_version : "");

  gtk_label_set_text (rw->title, name != NULL ? name : "");
  gtk_label_set_text (rw->subtitle, subtitle);
}

static void
on_row_labels_changed (GObject *object G_GNUC_UNUSED,
                       GParamSpec *pspec G_GNUC_UNUSED,
                       gpointer user_data)
{
  row_update_labels (user_data);
}

static void
on_play_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  InstanceRowWidgets *rw = user_data;
  NuvashaLauncherMainWindow *self = rw->main_window;

  if (self == NULL || rw->instance == NULL)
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
          !(g_file_test (java_path, G_FILE_TEST_IS_REGULAR) &&
            g_file_test (java_path, G_FILE_TEST_IS_EXECUTABLE)))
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

  AdwClamp *clamp = ADW_CLAMP (adw_clamp_new ());
  adw_clamp_set_maximum_size (clamp, 860);
  adw_clamp_set_tightening_threshold (clamp, 600);

  GtkBox *card = GTK_BOX (gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12));
  rw->card = GTK_WIDGET (card);
  gtk_widget_add_css_class (GTK_WIDGET (card), "card");
  gtk_widget_add_css_class (GTK_WIDGET (card), "activatable");
  gtk_widget_add_css_class (GTK_WIDGET (card), "nuvashalauncher-virtual-row");
  gtk_widget_add_css_class (GTK_WIDGET (card), "nuvashalauncher-instance-row");
  gtk_widget_set_hexpand (GTK_WIDGET (card), TRUE);

  rw->image = GTK_IMAGE (gtk_image_new_from_icon_name ("applications-games-symbolic"));
  gtk_image_set_pixel_size (rw->image, INSTANCE_ROW_ICON_PIXEL_SIZE);
  gtk_widget_set_size_request (GTK_WIDGET (rw->image),
                               INSTANCE_ROW_ICON_PIXEL_SIZE,
                               INSTANCE_ROW_ICON_PIXEL_SIZE);
  gtk_widget_set_valign (GTK_WIDGET (rw->image), GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (GTK_WIDGET (rw->image), "nuvashalauncher-instance-icon");
  gtk_widget_set_overflow (GTK_WIDGET (rw->image), GTK_OVERFLOW_HIDDEN);

  GtkBox *text_box = GTK_BOX (gtk_box_new (GTK_ORIENTATION_VERTICAL, 2));
  gtk_widget_set_valign (GTK_WIDGET (text_box), GTK_ALIGN_CENTER);
  gtk_widget_set_hexpand (GTK_WIDGET (text_box), TRUE);

  rw->title = GTK_LABEL (gtk_label_new (NULL));
  gtk_label_set_xalign (rw->title, 0.0f);
  gtk_label_set_ellipsize (rw->title, PANGO_ELLIPSIZE_END);
  gtk_label_set_single_line_mode (rw->title, TRUE);
  gtk_widget_add_css_class (GTK_WIDGET (rw->title), "heading");

  rw->subtitle = GTK_LABEL (gtk_label_new (NULL));
  gtk_label_set_xalign (rw->subtitle, 0.0f);
  gtk_label_set_ellipsize (rw->subtitle, PANGO_ELLIPSIZE_END);
  gtk_label_set_single_line_mode (rw->subtitle, TRUE);
  gtk_widget_add_css_class (GTK_WIDGET (rw->subtitle), "dim-label");
  gtk_widget_add_css_class (GTK_WIDGET (rw->subtitle), "caption");

  gtk_box_append (text_box, GTK_WIDGET (rw->title));
  gtk_box_append (text_box, GTK_WIDGET (rw->subtitle));

  rw->play = nuvashalauncher_ui_play_button_new (NULL);
  g_signal_connect (rw->play, "clicked", G_CALLBACK (on_play_clicked), rw);

  gtk_box_append (card, GTK_WIDGET (rw->image));
  gtk_box_append (card, GTK_WIDGET (text_box));
  gtk_box_append (card, rw->play);

  GtkDragSource *drag = gtk_drag_source_new ();
  gtk_drag_source_set_actions (drag, GDK_ACTION_MOVE);
  g_signal_connect (drag, "prepare", G_CALLBACK (on_instance_drag_prepare), rw);
  g_signal_connect (drag, "drag-begin", G_CALLBACK (nuvashalauncher_ui_set_drag_preview), NULL);
  gtk_widget_add_controller (GTK_WIDGET (card), GTK_EVENT_CONTROLLER (drag));

  GtkDropTarget *drop = gtk_drop_target_new (NUVASHALAUNCHER_TYPE_INSTANCE, GDK_ACTION_MOVE);
  g_signal_connect (drop, "drop", G_CALLBACK (on_instance_drop), rw);
  gtk_widget_add_css_class (GTK_WIDGET (clamp), "nuvashalauncher-reorder-target");
  gtk_widget_add_controller (GTK_WIDGET (clamp), GTK_EVENT_CONTROLLER (drop));

  adw_clamp_set_child (clamp, GTK_WIDGET (card));
  gtk_list_item_set_child (list_item, GTK_WIDGET (clamp));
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
  row_update_labels (rw);

  rw->name_handler = g_signal_connect (
    instance, "notify::name", G_CALLBACK (on_row_labels_changed), rw);
  rw->version_handler = g_signal_connect (
    instance, "notify::minecraft-version", G_CALLBACK (on_row_labels_changed), rw);
  rw->loader_handler = g_signal_connect (
    instance, "notify::loader", G_CALLBACK (on_row_labels_changed), rw);
  rw->icon_handler = g_signal_connect (
    instance, "notify::icon", G_CALLBACK (on_row_icon_changed), rw);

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


  if (rw->instance != NULL)
    {
      g_clear_signal_handler (&rw->name_handler, rw->instance);
      g_clear_signal_handler (&rw->version_handler, rw->instance);
      g_clear_signal_handler (&rw->loader_handler, rw->instance);
      g_clear_signal_handler (&rw->icon_handler, rw->instance);
      rw->instance = NULL;
    }

  if (rw->icon_cancellable != NULL)
    {
      g_cancellable_cancel (rw->icon_cancellable);
      g_clear_object (&rw->icon_cancellable);
    }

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

  g_signal_connect (factory, "setup", G_CALLBACK (instance_row_setup), self);
  g_signal_connect (factory, "bind", G_CALLBACK (instance_row_bind), NULL);
  g_signal_connect (factory, "unbind", G_CALLBACK (instance_row_unbind), NULL);
  g_signal_connect (factory, "teardown", G_CALLBACK (instance_row_teardown), NULL);

  return factory;
}
