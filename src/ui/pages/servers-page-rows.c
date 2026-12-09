/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "servers-page-private.h"
#include "util/i18n.h"
#include "widgets/icons.h"
#include "widgets/ui-feedback.h"

#include <gdk-pixbuf/gdk-pixbuf.h>

/* Virtualized server rows, native GTK4 drag-to-reorder, and async icon decode. */

static void
reorder_server (NuvashaLauncherServersPage *self, guint from_index, guint to_index)
{
  gpointer item;

  if (self->servers == NULL || self->store == NULL ||
      from_index == to_index ||
      from_index >= self->servers->len ||
      to_index >= self->servers->len)
    return;

  item = g_ptr_array_steal_index (self->servers, from_index);
  g_ptr_array_insert (self->servers, (gint) to_index, item);

  servers_page_save_dat_async (self);
  servers_page_rebuild_rows (self);
}

static GdkTexture *
server_fallback_pack_texture (NuvashaLauncherServersPage *self)
{
  if (self != NULL && self->fallback_texture != NULL)
    return self->fallback_texture;

  GdkTexture *texture = gdk_texture_new_from_resource (
    "/io/github/nuvashalauncher/nuvashalauncher/fallback.png");
  if (texture != NULL && self != NULL)
    self->fallback_texture = texture;
  return texture;
}

typedef struct {
  NuvashaLauncherServersPage *page; /* weak pointer */
  char *icon_b64;
} ServerIconDecodeReq;

static void
server_icon_decode_req_free (ServerIconDecodeReq *req)
{
  if (req == NULL)
    return;
  if (req->page != NULL)
    g_object_remove_weak_pointer (G_OBJECT (req->page), (gpointer *) &req->page);
  g_free (req->icon_b64);
  g_free (req);
}

static void
server_icon_decode_thread (GTask        *task,
                           gpointer      source_object G_GNUC_UNUSED,
                           gpointer      task_data,
                           GCancellable *cancellable)
{
  const char *icon_b64 = task_data;
  gsize raw_len = 0;
  g_autofree guchar *raw = NULL;
  g_autoptr (GInputStream) stream = NULL;
  GdkPixbuf *pixbuf = NULL;

  if ((cancellable != NULL && g_cancellable_is_cancelled (cancellable)) ||
      icon_b64 == NULL || *icon_b64 == '\0')
    {
      g_task_return_pointer (task, NULL, NULL);
      return;
    }

  raw = g_base64_decode (icon_b64, &raw_len);
  if (raw == NULL || raw_len == 0)
    {
      g_task_return_pointer (task, NULL, NULL);
      return;
    }

  stream = g_memory_input_stream_new_from_data (raw, (gssize) raw_len, NULL);
  pixbuf = gdk_pixbuf_new_from_stream_at_scale (
    stream, NUVASHALAUNCHER_ICON_SIZE, NUVASHALAUNCHER_ICON_SIZE,
    TRUE, cancellable, NULL);

  if (pixbuf != NULL)
    g_task_return_pointer (task, pixbuf, g_object_unref);
  else
    g_task_return_pointer (task, NULL, NULL);
}

static void
on_server_icon_decoded (GObject      *source,
                        GAsyncResult *result,
                        gpointer      user_data)
{
  ServerIconDecodeReq *req = user_data;
  GCancellable *cancellable = g_task_get_cancellable (G_TASK (result));
  g_autoptr (GdkPixbuf) pixbuf =
    g_task_propagate_pointer (G_TASK (result), NULL);

  if (cancellable == NULL || !g_cancellable_is_cancelled (cancellable))
    {
      if (pixbuf != NULL && source != NULL && GTK_IS_STACK (source))
        {
          g_autoptr (GdkTexture) texture = NULL;

          G_GNUC_BEGIN_IGNORE_DEPRECATIONS
          texture = gdk_texture_new_for_pixbuf (pixbuf);
          G_GNUC_END_IGNORE_DEPRECATIONS

          if (texture != NULL)
            {
              if (req->page != NULL && req->page->icon_cache != NULL &&
                  req->icon_b64 != NULL)
                {
                  if (g_hash_table_size (req->page->icon_cache) >= 256)
                    g_hash_table_remove_all (req->page->icon_cache);
                  g_hash_table_replace (req->page->icon_cache,
                                        g_strdup (req->icon_b64),
                                        g_object_ref (texture));
                }
              nuvashalauncher_icon_widget_set_texture (GTK_WIDGET (source), texture);
            }
        }
    }

  server_icon_decode_req_free (req);
}

static void
servers_page_bind_icon (NuvashaLauncherServersPage *self,
                        GtkWidget                  *icon,
                        const char                 *icon_b64,
                        GCancellable               *cancellable)
{
  GdkTexture *fallback = server_fallback_pack_texture (self);
  if (fallback != NULL)
    nuvashalauncher_icon_widget_set_texture (icon, fallback);
  else
    nuvashalauncher_icon_widget_clear (icon);

  if (icon == NULL || icon_b64 == NULL || *icon_b64 == '\0')
    return;

  GdkTexture *cached = self != NULL && self->icon_cache != NULL
                         ? g_hash_table_lookup (self->icon_cache, icon_b64)
                         : NULL;
  if (cached != NULL)
    {
      nuvashalauncher_icon_widget_set_texture (icon, cached);
      return;
    }

  ServerIconDecodeReq *req = g_new0 (ServerIconDecodeReq, 1);
  if (self != NULL)
    {
      req->page = self;
      g_object_add_weak_pointer (G_OBJECT (self), (gpointer *) &req->page);
    }
  req->icon_b64 = g_strdup (icon_b64);

  g_autoptr (GTask) task =
    g_task_new (icon, cancellable, on_server_icon_decoded, req);
  g_task_set_task_data (task, g_strdup (icon_b64), g_free);
  g_task_run_in_thread (task, server_icon_decode_thread);
}

static GtkWidget *
server_popover_menu_button (const char *label, GCallback cb, gpointer user_data)
{
  GtkWidget *btn = gtk_button_new_with_label (label);
  gtk_widget_add_css_class (btn, "flat");
  gtk_widget_set_halign (btn, GTK_ALIGN_FILL);
  g_signal_connect (btn, "clicked", cb, user_data);
  return btn;
}

/* ---------------------------------------------------------- *
 * Virtualized Server Row Item & Factory
 * ---------------------------------------------------------- */

typedef struct _ServerRowItem ServerRowItem;
typedef struct _ServerRowItemClass ServerRowItemClass;

struct _ServerRowItem
{
  GObject parent_instance;
  ServerEntry *entry; /* borrowed from self->servers */
  guint index;
};

struct _ServerRowItemClass
{
  GObjectClass parent_class;
};

G_DEFINE_AUTOPTR_CLEANUP_FUNC (ServerRowItem, g_object_unref)

enum {
  SERVER_ITEM_SIGNAL_CHANGED,
  SERVER_ITEM_N_SIGNALS
};

static guint server_item_signals[SERVER_ITEM_N_SIGNALS];

GType server_row_item_get_type (void);
G_DEFINE_TYPE (ServerRowItem, server_row_item, G_TYPE_OBJECT)

static void
server_row_item_class_init (ServerRowItemClass *klass)
{
  server_item_signals[SERVER_ITEM_SIGNAL_CHANGED] =
    g_signal_new ("changed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0,
                  NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void
server_row_item_init (ServerRowItem *self G_GNUC_UNUSED)
{
}

static ServerRowItem *
server_row_item_new (ServerEntry *entry, guint index)
{
  ServerRowItem *item = g_object_new (server_row_item_get_type (), NULL);
  item->entry = entry;
  item->index = index;
  return item;
}

typedef struct {
  NuvashaLauncherServersPage *page; /* weak pointer */
  GtkBox *card;
  GtkWidget *icon;
  GtkLabel *name_label;
  GtkWidget *dot;
  GtkLabel *ping_label;
  GtkLabel *subtitle_label;
  GtkWidget *play_btn;
  GtkWidget *popover;
  GtkWidget *edit_btn;
  GtkWidget *del_btn;
  ServerRowItem *item;
  gulong changed_handler;
  GCancellable *icon_cancellable;
  char *bound_icon_b64;
  gboolean icon_bound;
} ServerRowWidgets;

static void
server_row_widgets_free (gpointer data)
{
  ServerRowWidgets *rw = data;
  if (rw == NULL)
    return;

  if (rw->icon_cancellable != NULL)
    {
      g_cancellable_cancel (rw->icon_cancellable);
      g_clear_object (&rw->icon_cancellable);
    }
  g_clear_signal_handler (&rw->changed_handler, rw->item);
  g_clear_object (&rw->item);
  g_clear_pointer (&rw->bound_icon_b64, g_free);
  if (rw->page != NULL)
    g_object_remove_weak_pointer (G_OBJECT (rw->page), (gpointer *) &rw->page);
  g_free (rw);
}

static void
sync_server_row (ServerRowWidgets *rw)
{
  ServerRowItem *item = rw->item;
  ServerEntry *s = item != NULL ? item->entry : NULL;

  if (s == NULL)
    return;

  const char *display_name =
    (s->name != NULL && *s->name != '\0') ? s->name
                                          : (s->ip != NULL ? s->ip : "");
  gtk_label_set_text (rw->name_label, display_name);

  if (rw->dot != NULL)
    {
      gtk_widget_remove_css_class (rw->dot, "nuvashalauncher-server-dot-online");
      gtk_widget_remove_css_class (rw->dot, "nuvashalauncher-server-dot-offline");
      gtk_widget_remove_css_class (rw->dot, "nuvashalauncher-server-dot-checking");

      if (!s->ping_done)
        gtk_widget_add_css_class (rw->dot, "nuvashalauncher-server-dot-checking");
      else if (s->online)
        gtk_widget_add_css_class (rw->dot, "nuvashalauncher-server-dot-online");
      else
        gtk_widget_add_css_class (rw->dot, "nuvashalauncher-server-dot-offline");
    }

  if (rw->ping_label != NULL)
    {
      if (s->ping_done && s->online && s->ping_ms >= 0)
        {
          g_autofree char *ping_str =
            g_strdup_printf ("%" G_GINT64_FORMAT " ms", s->ping_ms);
          gtk_label_set_text (rw->ping_label, ping_str);
          gtk_widget_set_visible (GTK_WIDGET (rw->ping_label), TRUE);
        }
      else
        {
          gtk_widget_set_visible (GTK_WIDGET (rw->ping_label), FALSE);
        }
    }

  if (rw->subtitle_label != NULL)
    {
      if (!s->ping_done)
        {
          gtk_label_set_text (rw->subtitle_label, _("Checking…"));
        }
      else if (!s->online)
        {
          gtk_label_set_text (rw->subtitle_label, _("Offline"));
        }
      else if (s->players_online >= 0 && s->players_max >= 0)
        {
          g_autofree char *players_str = g_strdup_printf (
            _("%lld / %lld players"),
            (long long) s->players_online, (long long) s->players_max);
          gtk_label_set_text (rw->subtitle_label, players_str);
        }
      else
        {
          gtk_label_set_text (rw->subtitle_label, _("Online"));
        }
    }

  if (!rw->icon_bound || g_strcmp0 (rw->bound_icon_b64, s->icon_b64) != 0)
    {
      g_cancellable_cancel (rw->icon_cancellable);
      g_clear_object (&rw->icon_cancellable);
      rw->icon_cancellable = g_cancellable_new ();
      g_clear_pointer (&rw->bound_icon_b64, g_free);
      rw->bound_icon_b64 = g_strdup (s->icon_b64);
      rw->icon_bound = TRUE;
      servers_page_bind_icon (rw->page, rw->icon, s->icon_b64, rw->icon_cancellable);
    }
}

static void
on_server_item_changed (ServerRowItem *item G_GNUC_UNUSED, gpointer user_data)
{
  sync_server_row (user_data);
}

static GdkContentProvider *
on_server_drag_prepare (GtkDragSource *source G_GNUC_UNUSED,
                        double         x G_GNUC_UNUSED,
                        double         y G_GNUC_UNUSED,
                        gpointer       user_data)
{
  ServerRowWidgets *rw = user_data;
  GValue val = G_VALUE_INIT;
  GdkContentProvider *provider = NULL;

  if (rw->item == NULL || rw->item->entry == NULL)
    return NULL;

  g_value_init (&val, G_TYPE_UINT);
  g_value_set_uint (&val, rw->item->index);
  provider = gdk_content_provider_new_for_value (&val);
  g_value_unset (&val);
  return provider;
}

static void
on_server_drag_begin (GtkDragSource *source,
                      GdkDrag       *drag G_GNUC_UNUSED,
                      gpointer       user_data)
{
  ServerRowWidgets *rw = user_data;
  if (rw->card != NULL)
    {
      g_autoptr (GdkPaintable) paintable =
        gtk_widget_paintable_new (GTK_WIDGET (rw->card));
      gtk_drag_source_set_icon (source, paintable, 0, 0);
    }
}

static GdkDragAction
on_server_drop_enter (GtkDropTarget *target G_GNUC_UNUSED,
                      double         x G_GNUC_UNUSED,
                      double         y G_GNUC_UNUSED,
                      gpointer       user_data)
{
  ServerRowWidgets *rw = user_data;
  if (rw->card != NULL)
    gtk_widget_add_css_class (GTK_WIDGET (rw->card), "nuvashalauncher-drop-target");
  return GDK_ACTION_MOVE;
}

static void
on_server_drop_leave (GtkDropTarget *target G_GNUC_UNUSED,
                      gpointer       user_data)
{
  ServerRowWidgets *rw = user_data;
  if (rw->card != NULL)
    gtk_widget_remove_css_class (GTK_WIDGET (rw->card), "nuvashalauncher-drop-target");
}

static gboolean
on_server_drop (GtkDropTarget *target G_GNUC_UNUSED,
                const GValue  *value,
                double         x G_GNUC_UNUSED,
                double         y G_GNUC_UNUSED,
                gpointer       user_data)
{
  ServerRowWidgets *rw = user_data;
  guint from_index;
  guint to_index;

  if (rw->card != NULL)
    gtk_widget_remove_css_class (GTK_WIDGET (rw->card), "nuvashalauncher-drop-target");

  if (!G_VALUE_HOLDS_UINT (value) || rw->page == NULL || rw->item == NULL)
    return FALSE;

  from_index = g_value_get_uint (value);
  to_index = rw->item->index;
  if (from_index != to_index)
    reorder_server (rw->page, from_index, to_index);

  return TRUE;
}

static void
on_server_row_join_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  ServerRowWidgets *rw = user_data;
  if (rw->page != NULL && rw->item != NULL)
    servers_page_join_server (rw->page, rw->item->index);
}

static void
on_server_row_edit_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  ServerRowWidgets *rw = user_data;
  if (rw->popover != NULL)
    gtk_popover_popdown (GTK_POPOVER (rw->popover));
  if (rw->page != NULL && rw->item != NULL)
    servers_page_present_dialog (rw->page, TRUE, rw->item->index);
}

static void
on_server_row_delete_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  ServerRowWidgets *rw = user_data;
  if (rw->popover != NULL)
    gtk_popover_popdown (GTK_POPOVER (rw->popover));
  if (rw->page != NULL && rw->item != NULL)
    servers_page_delete_server (rw->page, rw->item->index);
}

static void
server_factory_setup (GtkSignalListItemFactory *factory G_GNUC_UNUSED,
                      GtkListItem *list_item,
                      gpointer user_data)
{
  NuvashaLauncherServersPage *self = NUVASHALAUNCHER_SERVERS_PAGE (user_data);
  ServerRowWidgets *rw = g_new0 (ServerRowWidgets, 1);
  rw->page = self;
  g_object_add_weak_pointer (G_OBJECT (self), (gpointer *) &rw->page);

  AdwClamp *clamp = ADW_CLAMP (adw_clamp_new ());
  adw_clamp_set_maximum_size (clamp, 800);
  gtk_widget_set_hexpand (GTK_WIDGET (clamp), TRUE);

  rw->card = GTK_BOX (gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12));
  gtk_widget_add_css_class (GTK_WIDGET (rw->card), "card");
  gtk_widget_add_css_class (GTK_WIDGET (rw->card), "nuvashalauncher-virtual-row");
  gtk_widget_add_css_class (GTK_WIDGET (rw->card), "nuvashalauncher-content-file-row");
  gtk_widget_add_css_class (GTK_WIDGET (rw->card), "nuvashalauncher-server-row-box");
  gtk_widget_set_hexpand (GTK_WIDGET (rw->card), TRUE);

  rw->icon = nuvashalauncher_icon_widget_new ("network-server-symbolic");
  gtk_widget_set_valign (rw->icon, GTK_ALIGN_CENTER);
  gtk_box_append (rw->card, rw->icon);

  GtkBox *vbox = GTK_BOX (gtk_box_new (GTK_ORIENTATION_VERTICAL, 2));
  gtk_widget_set_hexpand (GTK_WIDGET (vbox), TRUE);
  gtk_widget_set_valign (GTK_WIDGET (vbox), GTK_ALIGN_CENTER);

  GtkBox *title_box = GTK_BOX (gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6));

  rw->name_label = GTK_LABEL (gtk_label_new (NULL));
  gtk_label_set_ellipsize (rw->name_label, PANGO_ELLIPSIZE_END);
  gtk_label_set_xalign (rw->name_label, 0.0f);
  gtk_widget_add_css_class (GTK_WIDGET (rw->name_label), "heading");
  gtk_box_append (title_box, GTK_WIDGET (rw->name_label));

  rw->dot = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_valign (rw->dot, GTK_ALIGN_CENTER);
  gtk_widget_set_size_request (rw->dot, 8, 8);
  gtk_box_append (title_box, rw->dot);

  rw->ping_label = GTK_LABEL (gtk_label_new (""));
  gtk_widget_add_css_class (GTK_WIDGET (rw->ping_label), "dim-label");
  gtk_widget_add_css_class (GTK_WIDGET (rw->ping_label), "caption");
  gtk_widget_set_valign (GTK_WIDGET (rw->ping_label), GTK_ALIGN_CENTER);
  gtk_widget_set_visible (GTK_WIDGET (rw->ping_label), FALSE);
  gtk_box_append (title_box, GTK_WIDGET (rw->ping_label));

  gtk_box_append (vbox, GTK_WIDGET (title_box));

  rw->subtitle_label = GTK_LABEL (gtk_label_new (""));
  gtk_widget_add_css_class (GTK_WIDGET (rw->subtitle_label), "dim-label");
  gtk_widget_add_css_class (GTK_WIDGET (rw->subtitle_label), "caption");
  gtk_label_set_ellipsize (rw->subtitle_label, PANGO_ELLIPSIZE_END);
  gtk_label_set_xalign (rw->subtitle_label, 0.0f);
  gtk_box_append (vbox, GTK_WIDGET (rw->subtitle_label));

  gtk_box_append (rw->card, GTK_WIDGET (vbox));

  rw->play_btn = nuvashalauncher_ui_play_button_new_for_target (NULL, NULL, NULL);
  g_signal_connect (rw->play_btn, "clicked", G_CALLBACK (on_server_row_join_clicked), rw);
  gtk_box_append (rw->card, rw->play_btn);

  GtkWidget *menu_btn = gtk_menu_button_new ();
  gtk_menu_button_set_icon_name (GTK_MENU_BUTTON (menu_btn), "view-more-symbolic");
  gtk_widget_add_css_class (menu_btn, "flat");
  gtk_widget_set_valign (menu_btn, GTK_ALIGN_CENTER);

  rw->popover = gtk_popover_new ();
  GtkBox *menu_box = GTK_BOX (gtk_box_new (GTK_ORIENTATION_VERTICAL, 2));
  rw->edit_btn = server_popover_menu_button (_("Edit"), G_CALLBACK (on_server_row_edit_clicked), rw);
  rw->del_btn = server_popover_menu_button (_("Delete"), G_CALLBACK (on_server_row_delete_clicked), rw);
  gtk_widget_add_css_class (rw->del_btn, "destructive-action");
  gtk_box_append (menu_box, rw->edit_btn);
  gtk_box_append (menu_box, rw->del_btn);
  gtk_popover_set_child (GTK_POPOVER (rw->popover), GTK_WIDGET (menu_box));
  gtk_menu_button_set_popover (GTK_MENU_BUTTON (menu_btn), rw->popover);
  gtk_box_append (rw->card, menu_btn);

  GtkDragSource *drag_source = gtk_drag_source_new ();
  gtk_drag_source_set_actions (drag_source, GDK_ACTION_MOVE);
  g_signal_connect (drag_source, "prepare", G_CALLBACK (on_server_drag_prepare), rw);
  g_signal_connect (drag_source, "drag-begin", G_CALLBACK (on_server_drag_begin), rw);
  gtk_widget_add_controller (GTK_WIDGET (rw->card), GTK_EVENT_CONTROLLER (drag_source));

  GtkDropTarget *drop_target = gtk_drop_target_new (G_TYPE_UINT, GDK_ACTION_MOVE);
  g_signal_connect (drop_target, "enter", G_CALLBACK (on_server_drop_enter), rw);
  g_signal_connect (drop_target, "leave", G_CALLBACK (on_server_drop_leave), rw);
  g_signal_connect (drop_target, "drop", G_CALLBACK (on_server_drop), rw);
  gtk_widget_add_controller (GTK_WIDGET (rw->card), GTK_EVENT_CONTROLLER (drop_target));

  adw_clamp_set_child (clamp, GTK_WIDGET (rw->card));
  gtk_list_item_set_child (list_item, GTK_WIDGET (clamp));
  gtk_list_item_set_activatable (list_item, FALSE);
  g_object_set_data_full (G_OBJECT (list_item), "nuvashalauncher-server-rw",
                          rw, server_row_widgets_free);
}

static void
server_factory_bind (GtkSignalListItemFactory *factory G_GNUC_UNUSED,
                     GtkListItem *list_item,
                     gpointer user_data G_GNUC_UNUSED)
{
  ServerRowWidgets *rw =
    g_object_get_data (G_OBJECT (list_item), "nuvashalauncher-server-rw");
  ServerRowItem *item = gtk_list_item_get_item (list_item);
  ServerEntry *s = item != NULL ? item->entry : NULL;

  if (rw == NULL || s == NULL)
    return;

  rw->item = g_object_ref (item);
  rw->changed_handler = g_signal_connect (item, "changed",
                                          G_CALLBACK (on_server_item_changed), rw);

  nuvashalauncher_ui_play_button_set_target (rw->play_btn, NULL, s->ip);
  nuvashalauncher_ui_play_button_set_launcher (
    rw->play_btn, rw->page != NULL ? rw->page->launcher : NULL);

  rw->icon_bound = FALSE;
  g_clear_pointer (&rw->bound_icon_b64, g_free);
  sync_server_row (rw);
}

static void
server_factory_unbind (GtkSignalListItemFactory *factory G_GNUC_UNUSED,
                       GtkListItem *list_item,
                       gpointer user_data G_GNUC_UNUSED)
{
  ServerRowWidgets *rw =
    g_object_get_data (G_OBJECT (list_item), "nuvashalauncher-server-rw");
  if (rw == NULL)
    return;

  g_cancellable_cancel (rw->icon_cancellable);
  g_clear_object (&rw->icon_cancellable);
  g_clear_pointer (&rw->bound_icon_b64, g_free);
  rw->icon_bound = FALSE;
  nuvashalauncher_icon_widget_clear (rw->icon);
  if (rw->popover != NULL)
    gtk_popover_popdown (GTK_POPOVER (rw->popover));
  if (rw->card != NULL)
    gtk_widget_remove_css_class (GTK_WIDGET (rw->card), "nuvashalauncher-drop-target");
  nuvashalauncher_ui_play_button_set_launcher (rw->play_btn, NULL);
  nuvashalauncher_ui_play_button_set_target (rw->play_btn, NULL, NULL);
  g_clear_signal_handler (&rw->changed_handler, rw->item);
  g_clear_object (&rw->item);
}

static gboolean
servers_filter_match (gpointer item_ptr, gpointer user_data)
{
  ServerRowItem *item = item_ptr;
  NuvashaLauncherServersPage *self = user_data;

  if (self == NULL || self->search_needle == NULL ||
      *self->search_needle == '\0')
    return TRUE;

  return item != NULL && item->entry != NULL &&
         item->entry->search_key != NULL &&
         strstr (item->entry->search_key, self->search_needle) != NULL;
}

GtkListView *
servers_page_create_list_view (NuvashaLauncherServersPage *self)
{
  self->store = g_list_store_new (server_row_item_get_type ());
  self->filter = gtk_custom_filter_new (servers_filter_match, self, NULL);
  self->filter_model = gtk_filter_list_model_new (
    G_LIST_MODEL (g_object_ref (self->store)),
    GTK_FILTER (g_object_ref (self->filter)));
  g_autoptr (GtkNoSelection) selection =
    gtk_no_selection_new (G_LIST_MODEL (g_object_ref (self->filter_model)));
  g_autoptr (GtkListItemFactory) factory = gtk_signal_list_item_factory_new ();

  g_signal_connect_object (factory, "setup",
                           G_CALLBACK (server_factory_setup), self, 0);
  g_signal_connect_object (factory, "bind",
                           G_CALLBACK (server_factory_bind), self, 0);
  g_signal_connect_object (factory, "unbind",
                           G_CALLBACK (server_factory_unbind), self, 0);

  GtkWidget *list = gtk_list_view_new (
    GTK_SELECTION_MODEL (g_steal_pointer (&selection)),
    g_steal_pointer (&factory));
  gtk_widget_add_css_class (list, "nuvashalauncher-virtual-list");
  gtk_list_view_set_single_click_activate (GTK_LIST_VIEW (list), FALSE);
  return GTK_LIST_VIEW (list);
}

void
servers_page_clear_items (NuvashaLauncherServersPage *self)
{
  if (self == NULL || self->store == NULL)
    return;

  guint n = g_list_model_get_n_items (G_LIST_MODEL (self->store));
  for (guint i = 0; i < n; i++)
    {
      g_autoptr (ServerRowItem) item =
        g_list_model_get_item (G_LIST_MODEL (self->store), i);
      if (item != NULL)
        item->entry = NULL;
    }
  g_list_store_remove_all (self->store);
}

void
servers_page_notify_item_changed (NuvashaLauncherServersPage *self, guint index)
{
  if (self == NULL || self->store == NULL)
    return;

  guint n = g_list_model_get_n_items (G_LIST_MODEL (self->store));
  if (index >= n)
    return;

  g_autoptr (ServerRowItem) item =
    g_list_model_get_item (G_LIST_MODEL (self->store), index);
  if (item != NULL)
    g_signal_emit (item, server_item_signals[SERVER_ITEM_SIGNAL_CHANGED], 0);
}

void
servers_page_filter_rows (NuvashaLauncherServersPage *self)
{
  const char *query = self->search_bar != NULL
    ? gtk_editable_get_text (GTK_EDITABLE (self->search_bar))
    : "";

  g_clear_pointer (&self->search_needle, g_free);
  if (query != NULL && *query != '\0')
    self->search_needle = g_utf8_casefold (query, -1);

  if (self->filter != NULL)
    gtk_filter_changed (GTK_FILTER (self->filter), GTK_FILTER_CHANGE_DIFFERENT);
}

void
servers_page_rebuild_rows (NuvashaLauncherServersPage *self)
{
  servers_page_clear_items (self);

  if (self->servers != NULL && self->servers->len > 0 && self->store != NULL)
    {
      g_autoptr (GPtrArray) batch = g_ptr_array_new_with_free_func (g_object_unref);
      for (guint i = 0; i < self->servers->len; i++)
        {
          ServerEntry *s = g_ptr_array_index (self->servers, i);
          g_ptr_array_add (batch, server_row_item_new (s, i));
        }
      g_list_store_splice (self->store, 0, 0, batch->pdata, batch->len);
    }

  servers_page_filter_rows (self);
  adw_view_stack_set_visible_child_name (
    self->stack, self->servers != NULL && self->servers->len > 0 ? "list" : "empty");
}
