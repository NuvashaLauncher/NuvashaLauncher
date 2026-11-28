/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "servers-page-private.h"
#include "i18n.h"
#include "icons.h"
#include "ui-feedback.h"

#include <math.h>

static void
reorder_server (NuvashaLauncherServersPage *self, guint from_index, guint to_index)
{
  g_autoptr (GError) error = NULL;
  gpointer item;

  if (self->servers == NULL || self->group == NULL ||
      from_index == to_index ||
      from_index >= self->servers->len ||
      to_index >= self->servers->len)
    return;

  item = g_ptr_array_steal_index (self->servers, from_index);
  g_ptr_array_insert (self->servers, (gint) to_index, item);

  if (!servers_page_save_dat (self, &error))
    nuvashalauncher_ui_error_toast (GTK_WIDGET (self), GTK_WIDGET (self->toasts), error);

  servers_page_rebuild_rows (self);
}

void
servers_page_apply_icon (NuvashaLauncherServersPage *self,
                   GtkWidget *icon,
                   const char *icon_b64)
{
  if (icon == NULL || icon_b64 == NULL || *icon_b64 == '\0')
    return;

  GdkTexture *cached = self->icon_cache != NULL
    ? g_hash_table_lookup (self->icon_cache, icon_b64)
    : NULL;

  if (cached != NULL)
    {
      nuvashalauncher_icon_widget_set_texture (icon, cached);
      return;
    }

  gsize raw_len = 0;
  g_autofree guchar *raw = g_base64_decode (icon_b64, &raw_len);
  if (raw != NULL && raw_len > 0)
    {
      g_autoptr (GBytes) bytes = g_bytes_new (raw, raw_len);
      g_autoptr (GdkTexture) texture = gdk_texture_new_from_bytes (bytes, NULL);
      if (texture != NULL)
        {
          if (self->icon_cache != NULL)
            g_hash_table_replace (self->icon_cache, g_strdup (icon_b64),
                                  g_object_ref (texture));
          nuvashalauncher_icon_widget_set_texture (icon, texture);
        }
    }
}

static GdkTexture *
server_fallback_pack_texture (NuvashaLauncherServersPage *self)
{
  static const char *fallback_key = "__pack_png_fallback__";
  GdkTexture *cached = self->icon_cache != NULL
    ? g_hash_table_lookup (self->icon_cache, fallback_key)
    : NULL;

  if (cached != NULL)
    return g_object_ref (cached);

  GdkTexture *texture = gdk_texture_new_from_resource (
    "/com/github/NuvashaLauncher/NuvashaLauncher/fallback.png");
  if (texture != NULL && self->icon_cache != NULL)
    g_hash_table_replace (self->icon_cache, g_strdup (fallback_key),
                          g_object_ref (texture));
  return texture;
}

static GtkWidget *
server_icon_widget (NuvashaLauncherServersPage *self, const char *icon_b64)
{
  GtkWidget *icon = nuvashalauncher_icon_widget_new ("network-server-symbolic");
  g_autoptr (GdkTexture) fallback = server_fallback_pack_texture (self);

  if (fallback != NULL)
    nuvashalauncher_icon_widget_set_texture (icon, fallback);

  servers_page_apply_icon (self, icon, icon_b64);
  return icon;
}

void
servers_page_update_row_status (GtkWidget *row, const ServerEntry *s)
{
  GtkWidget *dot = g_object_get_data (G_OBJECT (row), "nuvashalauncher-dot");
  GtkLabel *ping_label = g_object_get_data (G_OBJECT (row), "nuvashalauncher-ping");
  GtkLabel *subtitle_label = g_object_get_data (G_OBJECT (row), "nuvashalauncher-subtitle");

  if (dot != NULL)
    {
      gtk_widget_remove_css_class (dot, "nuvashalauncher-server-dot-online");
      gtk_widget_remove_css_class (dot, "nuvashalauncher-server-dot-offline");
      gtk_widget_remove_css_class (dot, "nuvashalauncher-server-dot-checking");

      if (!s->ping_done)
        gtk_widget_add_css_class (dot, "nuvashalauncher-server-dot-checking");
      else if (s->online)
        gtk_widget_add_css_class (dot, "nuvashalauncher-server-dot-online");
      else
        gtk_widget_add_css_class (dot, "nuvashalauncher-server-dot-offline");
    }

  if (ping_label != NULL)
    {
      if (s->ping_done && s->online && s->ping_ms >= 0)
        {
          g_autofree char *ping_str = g_strdup_printf ("%" G_GINT64_FORMAT " ms", s->ping_ms);
          gtk_label_set_text (ping_label, ping_str);
          gtk_widget_set_visible (GTK_WIDGET (ping_label), TRUE);
        }
      else
        {
          gtk_widget_set_visible (GTK_WIDGET (ping_label), FALSE);
        }
    }

  if (subtitle_label != NULL)
    {
      if (!s->ping_done)
        {
          gtk_label_set_text (subtitle_label, _("Checking…"));
        }
      else if (!s->online)
        {
          gtk_label_set_text (subtitle_label, _("Offline"));
        }
      else if (s->players_online >= 0 && s->players_max >= 0)
        {
          g_autofree char *players_str = g_strdup_printf (
            _("%lld / %lld players"),
            (long long) s->players_online, (long long) s->players_max);
          gtk_label_set_text (subtitle_label, players_str);
        }
      else
        {
          gtk_label_set_text (subtitle_label, _("Online"));
        }
    }
}

static GtkWidget *
server_popover_menu_button (const char *label, guint index, GtkWidget *popover,
                            GCallback cb, NuvashaLauncherServersPage *self)
{
  GtkWidget *btn = gtk_button_new_with_label (label);
  gtk_widget_add_css_class (btn, "flat");
  gtk_widget_set_halign (btn, GTK_ALIGN_FILL);
  g_object_set_data (G_OBJECT (btn), "nuvashalauncher-idx", GUINT_TO_POINTER (index));
  g_object_set_data (G_OBJECT (btn), "nuvashalauncher-popover", popover);
  g_signal_connect_object (btn, "clicked", cb, self, 0);
  return btn;
}

typedef struct {
  NuvashaLauncherServersPage *page;
  guint from_index;
  guint target_index;
  double start_y;
  double ghost_origin_x;
  double ghost_origin_y;
  gboolean dragging;
  GtkWidget *highlighted_row;
  GtkWidget *ghost;
} ServerRowDrag;

static void
clear_server_drag_visuals (ServerRowDrag *drag)
{
  if (drag->highlighted_row != NULL)
    {
      gtk_widget_remove_css_class (drag->highlighted_row, "nuvashalauncher-drop-target");
      drag->highlighted_row = NULL;
    }

  if (drag->ghost != NULL)
    {
      if (drag->page != NULL && drag->page->drag_layer != NULL &&
          gtk_widget_get_parent (drag->ghost) == GTK_WIDGET (drag->page->drag_layer))
        gtk_fixed_remove (drag->page->drag_layer, drag->ghost);
      drag->ghost = NULL;
    }
}

static void
server_row_drag_free (gpointer data)
{
  ServerRowDrag *drag = data;
  if (drag == NULL)
    return;
  clear_server_drag_visuals (drag);
  g_free (drag);
}

static void
on_server_drag_begin (GtkGestureDrag *gesture,
                      double start_x G_GNUC_UNUSED,
                      double start_y,
                      gpointer user_data)
{
  ServerRowDrag *drag = user_data;
  GtkWidget *row = gtk_event_controller_get_widget (GTK_EVENT_CONTROLLER (gesture));

  drag->from_index = GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (row), "nuvashalauncher-idx"));
  drag->target_index = drag->from_index;
  drag->start_y = start_y;
  drag->dragging = FALSE;
  clear_server_drag_visuals (drag);
}

static void
on_server_drag_update (GtkGestureDrag *gesture,
                       double offset_x G_GNUC_UNUSED,
                       double offset_y,
                       gpointer user_data)
{
  ServerRowDrag *drag = user_data;
  NuvashaLauncherServersPage *self = drag->page;
  GtkWidget *row = gtk_event_controller_get_widget (GTK_EVENT_CONTROLLER (gesture));
  double cur_y;

  if (self == NULL || self->rows == NULL)
    return;

  if (!drag->dragging)
    {
      if (fabs (offset_y) < 8.0)
        return;
      drag->dragging = TRUE;

      if (self->drag_layer != NULL)
        {
          graphene_rect_t bounds;
          if (gtk_widget_compute_bounds (row, GTK_WIDGET (self->drag_layer), &bounds))
            {
              g_autoptr (GdkPaintable) paintable = gtk_widget_paintable_new (row);
              GtkWidget *pic = gtk_picture_new_for_paintable (paintable);
              gtk_widget_set_size_request (pic,
                                           (int) bounds.size.width,
                                           (int) bounds.size.height);
              gtk_widget_set_can_target (pic, FALSE);
              gtk_widget_add_css_class (pic, "nuvashalauncher-drag-ghost");
              drag->ghost_origin_x = bounds.origin.x;
              drag->ghost_origin_y = bounds.origin.y;
              gtk_fixed_put (self->drag_layer, pic,
                             drag->ghost_origin_x,
                             drag->ghost_origin_y + offset_y);
              drag->ghost = pic;
            }
        }
    }
  else if (drag->ghost != NULL && self->drag_layer != NULL)
    {
      gtk_fixed_move (self->drag_layer, drag->ghost,
                      drag->ghost_origin_x,
                      drag->ghost_origin_y + offset_y);
    }

  cur_y = drag->start_y + offset_y;
  guint best = drag->from_index;
  GtkWidget *best_row = NULL;

  for (guint i = 0; i < self->rows->len; i++)
    {
      GtkWidget *cand = g_ptr_array_index (self->rows, i);
      graphene_rect_t bounds;

      if (!gtk_widget_get_visible (cand))
        continue;
      if (!gtk_widget_compute_bounds (cand, row, &bounds))
        continue;

      if (cur_y >= bounds.origin.y &&
          cur_y <= bounds.origin.y + bounds.size.height)
        {
          best = i;
          best_row = cand;
          break;
        }
    }

  drag->target_index = best;
  if (drag->highlighted_row != best_row)
    {
      if (drag->highlighted_row != NULL)
        {
          gtk_widget_remove_css_class (drag->highlighted_row, "nuvashalauncher-drop-target");
          drag->highlighted_row = NULL;
        }
      if (best_row != NULL && best_row != row)
        {
          gtk_widget_add_css_class (best_row, "nuvashalauncher-drop-target");
          drag->highlighted_row = best_row;
        }
    }
}

static void
on_server_drag_end (GtkGestureDrag *gesture G_GNUC_UNUSED,
                    double offset_x G_GNUC_UNUSED,
                    double offset_y G_GNUC_UNUSED,
                    gpointer user_data)
{
  ServerRowDrag *drag = user_data;
  guint from = drag->from_index;
  guint to = drag->target_index;
  gboolean was_dragging = drag->dragging;

  clear_server_drag_visuals (drag);
  drag->dragging = FALSE;

  if (was_dragging && from != to && drag->page != NULL)
    reorder_server (drag->page, from, to);
}

static GtkWidget *
build_server_row (NuvashaLauncherServersPage *self, ServerEntry *s, guint index)
{
  AdwPreferencesRow *row = ADW_PREFERENCES_ROW (adw_preferences_row_new ());
  GtkBox *hbox = GTK_BOX (gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12));
  GtkWidget *icon = server_icon_widget (self, s->icon_b64);
  GtkBox *vbox = GTK_BOX (gtk_box_new (GTK_ORIENTATION_VERTICAL, 2));
  GtkBox *title_box = GTK_BOX (gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6));
  GtkLabel *name_label = GTK_LABEL (gtk_label_new (
    s->name != NULL && *s->name != '\0' ? s->name : (s->ip != NULL ? s->ip : "")));
  GtkWidget *dot = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkLabel *ping_label = GTK_LABEL (gtk_label_new (""));
  GtkLabel *subtitle_label = GTK_LABEL (gtk_label_new (""));
  GtkWidget *play_btn;
  GtkWidget *menu_btn;
  GtkWidget *popover;
  GtkBox *menu_box;
  GtkWidget *del_btn;
  GtkGesture *drag_gesture;
  ServerRowDrag *drag_state;

  gtk_widget_add_css_class (GTK_WIDGET (row), "nuvashalauncher-content-file-row");
  gtk_widget_add_css_class (GTK_WIDGET (hbox), "nuvashalauncher-server-row-box");

  gtk_widget_set_valign (icon, GTK_ALIGN_CENTER);
  gtk_box_append (hbox, icon);

  gtk_widget_set_hexpand (GTK_WIDGET (vbox), TRUE);
  gtk_widget_set_valign (GTK_WIDGET (vbox), GTK_ALIGN_CENTER);

  gtk_label_set_ellipsize (name_label, PANGO_ELLIPSIZE_END);
  gtk_label_set_xalign (name_label, 0.0f);
  gtk_box_append (title_box, GTK_WIDGET (name_label));

  gtk_widget_set_valign (dot, GTK_ALIGN_CENTER);
  gtk_widget_set_size_request (dot, 8, 8);
  gtk_box_append (title_box, dot);

  gtk_widget_add_css_class (GTK_WIDGET (ping_label), "dim-label");
  gtk_widget_add_css_class (GTK_WIDGET (ping_label), "caption");
  gtk_widget_set_valign (GTK_WIDGET (ping_label), GTK_ALIGN_CENTER);
  gtk_widget_set_visible (GTK_WIDGET (ping_label), FALSE);
  gtk_box_append (title_box, GTK_WIDGET (ping_label));

  gtk_box_append (vbox, GTK_WIDGET (title_box));

  gtk_widget_add_css_class (GTK_WIDGET (subtitle_label), "dim-label");
  gtk_widget_add_css_class (GTK_WIDGET (subtitle_label), "caption");
  gtk_label_set_ellipsize (subtitle_label, PANGO_ELLIPSIZE_END);
  gtk_label_set_xalign (subtitle_label, 0.0f);
  gtk_box_append (vbox, GTK_WIDGET (subtitle_label));

  gtk_box_append (hbox, GTK_WIDGET (vbox));

  play_btn = nuvashalauncher_ui_play_button_new_for_target (self->launcher, NULL, s->ip);
  g_object_set_data (G_OBJECT (play_btn), "nuvashalauncher-idx", GUINT_TO_POINTER (index));
  g_signal_connect_object (play_btn, "clicked", G_CALLBACK (servers_page_on_join_clicked), self, 0);
  gtk_box_append (hbox, play_btn);

  menu_btn = gtk_menu_button_new ();
  gtk_menu_button_set_icon_name (GTK_MENU_BUTTON (menu_btn), "view-more-symbolic");
  gtk_widget_add_css_class (menu_btn, "flat");
  gtk_widget_set_valign (menu_btn, GTK_ALIGN_CENTER);

  popover = gtk_popover_new ();
  menu_box = GTK_BOX (gtk_box_new (GTK_ORIENTATION_VERTICAL, 2));
  gtk_box_append (menu_box,
                  server_popover_menu_button (_("Edit"), index, popover,
                                              G_CALLBACK (servers_page_on_edit_clicked), self));
  del_btn = server_popover_menu_button (_("Delete"), index, popover,
                                        G_CALLBACK (servers_page_on_delete_clicked), self);
  gtk_widget_add_css_class (del_btn, "destructive-action");
  gtk_box_append (menu_box, del_btn);
  gtk_popover_set_child (GTK_POPOVER (popover), GTK_WIDGET (menu_box));
  gtk_menu_button_set_popover (GTK_MENU_BUTTON (menu_btn), popover);
  gtk_box_append (hbox, menu_btn);

  gtk_list_box_row_set_child (GTK_LIST_BOX_ROW (row), GTK_WIDGET (hbox));

  g_object_set_data (G_OBJECT (row), "nuvashalauncher-idx", GUINT_TO_POINTER (index));
  g_object_set_data (G_OBJECT (row), "nuvashalauncher-icon", icon);
  g_object_set_data (G_OBJECT (row), "nuvashalauncher-dot", dot);
  g_object_set_data (G_OBJECT (row), "nuvashalauncher-ping", ping_label);
  g_object_set_data (G_OBJECT (row), "nuvashalauncher-subtitle", subtitle_label);

  servers_page_update_row_status (GTK_WIDGET (row), s);

  drag_state = g_new0 (ServerRowDrag, 1);
  drag_state->page = self;
  g_object_set_data_full (G_OBJECT (row), "nuvashalauncher-drag-state",
                          drag_state, server_row_drag_free);

  drag_gesture = gtk_gesture_drag_new ();
  gtk_gesture_single_set_button (GTK_GESTURE_SINGLE (drag_gesture), GDK_BUTTON_PRIMARY);
  g_signal_connect (drag_gesture, "drag-begin", G_CALLBACK (on_server_drag_begin), drag_state);
  g_signal_connect (drag_gesture, "drag-update", G_CALLBACK (on_server_drag_update), drag_state);
  g_signal_connect (drag_gesture, "drag-end", G_CALLBACK (on_server_drag_end), drag_state);
  gtk_widget_add_controller (GTK_WIDGET (row), GTK_EVENT_CONTROLLER (drag_gesture));

  return GTK_WIDGET (row);
}

void
servers_page_filter_rows (NuvashaLauncherServersPage *self)
{
  const char *query = self->search_bar != NULL
    ? gtk_editable_get_text (GTK_EDITABLE (self->search_bar))
    : "";
  g_autofree char *needle = (query != NULL && *query != '\0')
    ? g_utf8_casefold (query, -1)
    : NULL;

  for (guint i = 0; i < self->rows->len && i < self->servers->len; i++)
    {
      GtkWidget *row = g_ptr_array_index (self->rows, i);
      ServerEntry *s = g_ptr_array_index (self->servers, i);
      gboolean visible = needle == NULL || *needle == '\0' ||
                         (s->search_key != NULL &&
                          strstr (s->search_key, needle) != NULL);

      gtk_widget_set_visible (row, visible);
    }
}

void
servers_page_rebuild_rows (NuvashaLauncherServersPage *self)
{
  for (guint i = 0; i < self->rows->len; i++)
    adw_preferences_group_remove (self->group, g_ptr_array_index (self->rows, i));
  g_ptr_array_set_size (self->rows, 0);

  for (guint i = 0; i < self->servers->len; i++)
    {
      ServerEntry *s = g_ptr_array_index (self->servers, i);
      GtkWidget *row = build_server_row (self, s, i);
      g_ptr_array_add (self->rows, row);
      adw_preferences_group_add (self->group, row);
    }

  servers_page_filter_rows (self);
  adw_view_stack_set_visible_child_name (
    self->stack, self->servers->len > 0 ? "list" : "empty");
}
