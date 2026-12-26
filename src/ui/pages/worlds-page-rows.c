/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "worlds-page-private.h"
#include "app/desktop-shortcut.h"
#include "util/i18n.h"
#include "widgets/icons.h"
#include "minecraft/nbt.h"
#include "widgets/ui-feedback.h"

/* Virtualized world rows, native GTK4 drag-to-reorder, and async icon loading. */

static GtkWidget *
popover_menu_button (const char *label, GCallback cb, gpointer user_data)
{
  GtkWidget *btn = gtk_button_new_with_label (label);
  gtk_widget_add_css_class (btn, "flat");
  gtk_widget_set_halign (btn, GTK_ALIGN_FILL);
  g_signal_connect (btn, "clicked", cb, user_data);
  return btn;
}

typedef struct {
  char *level_dat_path;
  gint64 last_played;
} WorldOrderUpdate;

static void
world_order_update_free (WorldOrderUpdate *u)
{
  if (u == NULL)
    return;
  g_free (u->level_dat_path);
  g_free (u);
}

static void
reorder_worlds_thread (GTask *task,
                       gpointer source_object G_GNUC_UNUSED,
                       gpointer task_data,
                       GCancellable *cancellable G_GNUC_UNUSED)
{
  GPtrArray *updates = task_data;

  for (guint i = 0; i < updates->len; i++)
    {
      WorldOrderUpdate *u = g_ptr_array_index (updates, i);
      g_autoptr (NuvashaLauncherNbtTag) root =
        nuvashalauncher_nbt_parse_file (u->level_dat_path, NULL);
      NuvashaLauncherNbtTag *data =
        root != NULL ? nuvashalauncher_nbt_compound_get (root, "Data") : NULL;

      if (data == NULL || data->type != NUVASHALAUNCHER_NBT_COMPOUND)
        continue;

      nuvashalauncher_nbt_compound_set (
        data, nuvashalauncher_nbt_new_long ("LastPlayed", u->last_played));
      nuvashalauncher_nbt_write_file (root, u->level_dat_path, TRUE, NULL);
    }

  g_task_return_boolean (task, TRUE);
}

static void start_reorder_batch (NuvashaLauncherWorldsPage *self, GPtrArray *updates);

static void
on_reorder_worlds_done (GObject *source,
                        GAsyncResult *result,
                        gpointer user_data G_GNUC_UNUSED)
{
  NuvashaLauncherWorldsPage *self = NUVASHALAUNCHER_WORLDS_PAGE (source);

  g_task_propagate_boolean (G_TASK (result), NULL);
  self->reorder_in_flight = FALSE;

  if (self->pending_reorder_updates != NULL)
    {
      GPtrArray *pending = g_steal_pointer (&self->pending_reorder_updates);
      start_reorder_batch (self, pending);
    }
}

static void
start_reorder_batch (NuvashaLauncherWorldsPage *self, GPtrArray *updates)
{
  g_autoptr (GTask) task = g_task_new (self, NULL, on_reorder_worlds_done, NULL);

  self->reorder_in_flight = TRUE;
  g_task_set_task_data (task, updates, (GDestroyNotify) g_ptr_array_unref);
  g_task_run_in_thread (task, reorder_worlds_thread);
}

static void
reorder_world (NuvashaLauncherWorldsPage *self, guint from_index, guint to_index)
{
  gpointer item;
  gint64 max_ts = g_get_real_time () / 1000;
  GPtrArray *updates;

  if (!worlds_page_can_modify (self) ||
      self->worlds == NULL || self->store == NULL ||
      from_index == to_index ||
      from_index >= self->worlds->len ||
      to_index >= self->worlds->len)
    return;

  item = g_ptr_array_steal_index (self->worlds, from_index);
  g_ptr_array_insert (self->worlds, (gint) to_index, item);

  for (guint i = 0; i < self->worlds->len; i++)
    {
      WorldEntry *w = g_ptr_array_index (self->worlds, i);
      if (w->last_played > max_ts)
        max_ts = w->last_played;
    }

  updates = g_ptr_array_new_with_free_func ((GDestroyNotify) world_order_update_free);
  for (guint i = 0; i < self->worlds->len; i++)
    {
      WorldEntry *w = g_ptr_array_index (self->worlds, i);
      gint64 desired = max_ts - (gint64) i * 1000;
      if (w->last_played != desired)
        {
          WorldOrderUpdate *u = g_new0 (WorldOrderUpdate, 1);
          w->last_played = desired;
          u->level_dat_path = g_strdup (w->level_dat_path);
          u->last_played = desired;
          g_ptr_array_add (updates, u);
        }
    }

  worlds_page_rebuild_rows (self);

  if (updates->len > 0)
    {
      if (!self->reorder_in_flight)
        {
          start_reorder_batch (self, updates);
        }
      else
        {
          if (self->pending_reorder_updates == NULL)
            self->pending_reorder_updates =
              g_ptr_array_new_with_free_func ((GDestroyNotify) world_order_update_free);

          for (guint i = 0; i < updates->len; i++)
            {
              WorldOrderUpdate *u = g_ptr_array_index (updates, i);
              gboolean merged = FALSE;

              for (guint j = 0; j < self->pending_reorder_updates->len; j++)
                {
                  WorldOrderUpdate *existing =
                    g_ptr_array_index (self->pending_reorder_updates, j);
                  if (g_strcmp0 (existing->level_dat_path, u->level_dat_path) == 0)
                    {
                      existing->last_played = u->last_played;
                      merged = TRUE;
                      break;
                    }
                }

              if (!merged)
                {
                  g_ptr_array_index (updates, i) = NULL;
                  g_ptr_array_add (self->pending_reorder_updates, u);
                }
            }
          g_ptr_array_unref (updates);
        }
    }
  else
    {
      g_ptr_array_unref (updates);
    }
}

/* ---------------------------------------------------------- *
 * Virtualized World Row Item & Factory
 * ---------------------------------------------------------- */

typedef struct _WorldRowItem WorldRowItem;
typedef struct _WorldRowItemClass WorldRowItemClass;

struct _WorldRowItem
{
  GObject parent_instance;
  WorldEntry *world; /* borrowed from self->worlds */
  guint index;
};

struct _WorldRowItemClass
{
  GObjectClass parent_class;
};

G_DEFINE_AUTOPTR_CLEANUP_FUNC (WorldRowItem, g_object_unref)

GType world_row_item_get_type (void);
G_DEFINE_FINAL_TYPE (WorldRowItem, world_row_item, G_TYPE_OBJECT)

static void
world_row_item_class_init (WorldRowItemClass *klass G_GNUC_UNUSED)
{
}

static void
world_row_item_init (WorldRowItem *self G_GNUC_UNUSED)
{
}

static WorldRowItem *
world_row_item_new (WorldEntry *world, guint index)
{
  WorldRowItem *item = g_object_new (world_row_item_get_type (), NULL);
  item->world = world;
  item->index = index;
  return item;
}

typedef struct {
  NuvashaLauncherWorldsPage *page; /* weak pointer */
  GtkBox *card;
  GtkWidget *icon;
  GtkLabel *title;
  GtkLabel *subtitle;
  GtkWidget *join_btn;
  GtkWidget *popover;
  GtkWidget *rename_btn;
  GtkWidget *duplicate_btn;
  GtkWidget *datapacks_btn;
  GtkWidget *copy_seed_btn;
  GtkWidget *delete_btn;
  WorldRowItem *item;
  GCancellable *icon_cancellable;
} WorldRowWidgets;

static void
world_row_widgets_free (gpointer data)
{
  WorldRowWidgets *rw = data;
  if (rw == NULL)
    return;

  if (rw->icon_cancellable != NULL)
    {
      g_cancellable_cancel (rw->icon_cancellable);
      g_clear_object (&rw->icon_cancellable);
    }
  g_clear_object (&rw->item);
  if (rw->page != NULL)
    g_object_remove_weak_pointer (G_OBJECT (rw->page), (gpointer *) &rw->page);
  g_free (rw);
}

static GdkContentProvider *
on_world_drag_prepare (GtkDragSource *source G_GNUC_UNUSED,
                       double         x G_GNUC_UNUSED,
                       double         y G_GNUC_UNUSED,
                       gpointer       user_data)
{
  WorldRowWidgets *rw = user_data;
  GValue val = G_VALUE_INIT;
  GdkContentProvider *provider = NULL;

  if (rw->item == NULL || rw->item->world == NULL)
    return NULL;

  g_value_init (&val, G_TYPE_UINT);
  g_value_set_uint (&val, rw->item->index);
  provider = gdk_content_provider_new_for_value (&val);
  g_value_unset (&val);
  return provider;
}

static gboolean
on_world_drop (GtkDropTarget *target G_GNUC_UNUSED,
               const GValue  *value,
               double         x G_GNUC_UNUSED,
               double         y G_GNUC_UNUSED,
               gpointer       user_data)
{
  WorldRowWidgets *rw = user_data;
  guint from_index;
  guint to_index;


  if (!G_VALUE_HOLDS_UINT (value) || rw->page == NULL || rw->item == NULL)
    return FALSE;

  from_index = g_value_get_uint (value);
  to_index = rw->item->index;
  if (from_index != to_index)
    reorder_world (rw->page, from_index, to_index);

  return TRUE;
}

static void
on_row_join_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  WorldRowWidgets *rw = user_data;
  if (rw->page != NULL && rw->item != NULL)
    worlds_page_join_world (rw->page, rw->item->world);
}

static void
on_row_rename_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  WorldRowWidgets *rw = user_data;
  if (rw->popover != NULL)
    gtk_popover_popdown (GTK_POPOVER (rw->popover));
  if (rw->page != NULL && rw->item != NULL)
    worlds_page_rename_world (rw->page, rw->item->world);
}

static void
on_row_duplicate_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  WorldRowWidgets *rw = user_data;
  if (rw->popover != NULL)
    gtk_popover_popdown (GTK_POPOVER (rw->popover));
  if (rw->page != NULL && rw->item != NULL)
    worlds_page_duplicate_world (rw->page, rw->item->world);
}

static void
on_row_datapacks_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  WorldRowWidgets *rw = user_data;
  if (rw->popover != NULL)
    gtk_popover_popdown (GTK_POPOVER (rw->popover));
  if (rw->page != NULL && rw->item != NULL)
    worlds_page_open_datapacks (rw->page, rw->item->world);
}

static void
on_row_copy_seed_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  WorldRowWidgets *rw = user_data;
  if (rw->popover != NULL)
    gtk_popover_popdown (GTK_POPOVER (rw->popover));
  if (rw->page != NULL && rw->item != NULL)
    worlds_page_copy_seed (rw->page, rw->item->world);
}

static void
on_world_shortcut_done (GObject *source G_GNUC_UNUSED,
                        GAsyncResult *result,
                        gpointer user_data)
{
  g_autoptr (NuvashaLauncherWorldsPage) page = NUVASHALAUNCHER_WORLDS_PAGE (user_data);
  g_autoptr (GError) error = NULL;

  if (nuvashalauncher_desktop_shortcut_create_finish (result, NULL, &error))
    {
      if (page->toasts != NULL)
        worlds_page_show_toast (page, _("Shortcut created"));
    }
  else if (page->toasts != NULL && !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    {
      nuvashalauncher_ui_error_toast (GTK_WIDGET (page),
                                      GTK_WIDGET (page->toasts), error);
    }
}

static void
on_row_shortcut_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  WorldRowWidgets *rw = user_data;
  if (rw->popover != NULL)
    gtk_popover_popdown (GTK_POPOVER (rw->popover));
  if (rw->page == NULL || rw->item == NULL || rw->item->world == NULL || rw->page->instance == NULL)
    return;

  WorldEntry *w = rw->item->world;
  g_autofree char *inst_name = NULL;
  g_object_get (rw->page->instance, "name", &inst_name, NULL);
  g_autofree char *label = g_strdup_printf ("%s — %s",
                                            (w->name != NULL && w->name[0] != '\0') ? w->name : w->folder_name,
                                            inst_name != NULL ? inst_name : "Minecraft");
  nuvashalauncher_desktop_shortcut_create_async (
    rw->page->instance, label, w->folder_name, NULL, NULL, NULL,
    on_world_shortcut_done, g_object_ref (rw->page));
}

static void
on_row_delete_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  WorldRowWidgets *rw = user_data;
  if (rw->popover != NULL)
    gtk_popover_popdown (GTK_POPOVER (rw->popover));
  if (rw->page != NULL && rw->item != NULL)
    worlds_page_delete_world (rw->page, rw->item->world);
}

static void
world_factory_setup (GtkSignalListItemFactory *factory G_GNUC_UNUSED,
                     GtkListItem *list_item,
                     gpointer user_data)
{
  NuvashaLauncherWorldsPage *self = NUVASHALAUNCHER_WORLDS_PAGE (user_data);
  WorldRowWidgets *rw = g_new0 (WorldRowWidgets, 1);
  rw->page = self;
  g_object_add_weak_pointer (G_OBJECT (self), (gpointer *) &rw->page);

  AdwClamp *clamp = ADW_CLAMP (adw_clamp_new ());
  adw_clamp_set_maximum_size (clamp, 800);
  gtk_widget_set_hexpand (GTK_WIDGET (clamp), TRUE);

  rw->card = GTK_BOX (gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12));
  gtk_widget_add_css_class (GTK_WIDGET (rw->card), "card");
  gtk_widget_add_css_class (GTK_WIDGET (rw->card), "nuvashalauncher-virtual-row");
  gtk_widget_add_css_class (GTK_WIDGET (rw->card), "nuvashalauncher-content-file-row");
  gtk_widget_set_hexpand (GTK_WIDGET (rw->card), TRUE);

  rw->icon = nuvashalauncher_icon_widget_new_pack_placeholder ();
  gtk_widget_set_valign (rw->icon, GTK_ALIGN_CENTER);
  gtk_box_append (rw->card, rw->icon);

  GtkBox *labels = GTK_BOX (gtk_box_new (GTK_ORIENTATION_VERTICAL, 2));
  gtk_widget_set_hexpand (GTK_WIDGET (labels), TRUE);
  gtk_widget_set_valign (GTK_WIDGET (labels), GTK_ALIGN_CENTER);

  rw->title = GTK_LABEL (gtk_label_new (NULL));
  gtk_label_set_xalign (rw->title, 0.0f);
  gtk_label_set_ellipsize (rw->title, PANGO_ELLIPSIZE_END);
  gtk_widget_add_css_class (GTK_WIDGET (rw->title), "heading");

  rw->subtitle = GTK_LABEL (gtk_label_new (NULL));
  gtk_label_set_xalign (rw->subtitle, 0.0f);
  gtk_label_set_lines (rw->subtitle, 2);
  gtk_label_set_wrap (rw->subtitle, TRUE);
  gtk_label_set_ellipsize (rw->subtitle, PANGO_ELLIPSIZE_END);
  gtk_widget_add_css_class (GTK_WIDGET (rw->subtitle), "caption");
  gtk_widget_add_css_class (GTK_WIDGET (rw->subtitle), "dim-label");

  gtk_box_append (labels, GTK_WIDGET (rw->title));
  gtk_box_append (labels, GTK_WIDGET (rw->subtitle));
  gtk_box_append (rw->card, GTK_WIDGET (labels));

  rw->join_btn = nuvashalauncher_ui_play_button_new_for_target (NULL, NULL, NULL);
  g_signal_connect (rw->join_btn, "clicked", G_CALLBACK (on_row_join_clicked), rw);
  gtk_box_append (rw->card, rw->join_btn);

  GtkWidget *menu_btn = gtk_menu_button_new ();
  gtk_menu_button_set_icon_name (GTK_MENU_BUTTON (menu_btn), "view-more-symbolic");
  gtk_widget_add_css_class (menu_btn, "flat");
  gtk_widget_set_valign (menu_btn, GTK_ALIGN_CENTER);

  rw->popover = gtk_popover_new ();
  GtkBox *box = GTK_BOX (gtk_box_new (GTK_ORIENTATION_VERTICAL, 2));
  rw->rename_btn = popover_menu_button (_("Rename"), G_CALLBACK (on_row_rename_clicked), rw);
  rw->duplicate_btn = popover_menu_button (_("Duplicate"), G_CALLBACK (on_row_duplicate_clicked), rw);
  rw->datapacks_btn = popover_menu_button (_("Datapacks"), G_CALLBACK (on_row_datapacks_clicked), rw);
  rw->copy_seed_btn = popover_menu_button (_("Copy seed"), G_CALLBACK (on_row_copy_seed_clicked), rw);
  GtkWidget *shortcut_btn = popover_menu_button (_("Create Shortcut"), G_CALLBACK (on_row_shortcut_clicked), rw);
  rw->delete_btn = popover_menu_button (_("Delete"), G_CALLBACK (on_row_delete_clicked), rw);
  gtk_widget_add_css_class (rw->delete_btn, "destructive-action");

  gtk_box_append (box, rw->rename_btn);
  gtk_box_append (box, rw->duplicate_btn);
  gtk_box_append (box, rw->datapacks_btn);
  gtk_box_append (box, rw->copy_seed_btn);
  gtk_box_append (box, shortcut_btn);
  gtk_box_append (box, rw->delete_btn);
  gtk_popover_set_child (GTK_POPOVER (rw->popover), GTK_WIDGET (box));
  gtk_menu_button_set_popover (GTK_MENU_BUTTON (menu_btn), rw->popover);
  gtk_box_append (rw->card, menu_btn);

  GtkDragSource *drag_source = gtk_drag_source_new ();
  gtk_drag_source_set_actions (drag_source, GDK_ACTION_MOVE);
  g_signal_connect (drag_source, "prepare", G_CALLBACK (on_world_drag_prepare), rw);
  g_signal_connect (drag_source, "drag-begin", G_CALLBACK (nuvashalauncher_ui_set_drag_preview), NULL);
  gtk_widget_add_controller (GTK_WIDGET (rw->card), GTK_EVENT_CONTROLLER (drag_source));

  GtkDropTarget *drop_target = gtk_drop_target_new (G_TYPE_UINT, GDK_ACTION_MOVE);
  g_signal_connect (drop_target, "drop", G_CALLBACK (on_world_drop), rw);
  gtk_widget_add_css_class (GTK_WIDGET (rw->card), "nuvashalauncher-reorder-target");
  gtk_widget_add_controller (GTK_WIDGET (rw->card), GTK_EVENT_CONTROLLER (drop_target));

  adw_clamp_set_child (clamp, GTK_WIDGET (rw->card));
  gtk_list_item_set_child (list_item, GTK_WIDGET (clamp));
  gtk_list_item_set_activatable (list_item, FALSE);
  g_object_set_data_full (G_OBJECT (list_item), "nuvashalauncher-world-rw",
                          rw, world_row_widgets_free);
}

static void
world_factory_bind (GtkSignalListItemFactory *factory G_GNUC_UNUSED,
                    GtkListItem *list_item,
                    gpointer user_data G_GNUC_UNUSED)
{
  WorldRowWidgets *rw =
    g_object_get_data (G_OBJECT (list_item), "nuvashalauncher-world-rw");
  WorldRowItem *item = gtk_list_item_get_item (list_item);
  WorldEntry *w = item != NULL ? item->world : NULL;

  if (rw == NULL || w == NULL)
    return;

  rw->item = g_object_ref (item);
  gtk_label_set_text (rw->title, w->name != NULL ? w->name : "");

  g_autoptr (GString) sub = g_string_new (
    w->hardcore ? _("Hardcore") : worlds_page_game_type_label (w->game_type));
  if (w->allow_commands)
    g_string_append_printf (sub, "  ·  %s", _("Cheats"));
  if (w->mc_version != NULL && *w->mc_version != '\0')
    g_string_append_printf (sub, "  ·  %s", w->mc_version);
  if (w->last_played > 0)
    {
      g_autoptr (GDateTime) dt =
        g_date_time_new_from_unix_local (w->last_played / 1000);
      if (dt != NULL)
        {
          g_autofree char *ts = g_date_time_format (dt, "%Y-%m-%d %H:%M");
          g_string_append_printf (sub, "  ·  %s", ts);
        }
    }
  gtk_label_set_text (rw->subtitle, sub->str);

  gtk_widget_set_visible (rw->copy_seed_btn, w->has_seed);
  nuvashalauncher_ui_play_button_set_target (rw->join_btn, w->folder_name, NULL);
  nuvashalauncher_ui_play_button_set_launcher (
    rw->join_btn, rw->page != NULL ? rw->page->launcher : NULL);

  g_cancellable_cancel (rw->icon_cancellable);
  g_clear_object (&rw->icon_cancellable);
  rw->icon_cancellable = g_cancellable_new ();
  nuvashalauncher_icon_widget_bind_file (rw->icon, w->icon_path, rw->icon_cancellable);
}

static void
world_factory_unbind (GtkSignalListItemFactory *factory G_GNUC_UNUSED,
                      GtkListItem *list_item,
                      gpointer user_data G_GNUC_UNUSED)
{
  WorldRowWidgets *rw =
    g_object_get_data (G_OBJECT (list_item), "nuvashalauncher-world-rw");
  if (rw == NULL)
    return;

  g_cancellable_cancel (rw->icon_cancellable);
  g_clear_object (&rw->icon_cancellable);
  nuvashalauncher_icon_widget_clear (rw->icon);
  if (rw->popover != NULL)
    gtk_popover_popdown (GTK_POPOVER (rw->popover));
  nuvashalauncher_ui_play_button_set_launcher (rw->join_btn, NULL);
  nuvashalauncher_ui_play_button_set_target (rw->join_btn, NULL, NULL);
  g_clear_object (&rw->item);
}

static gboolean
worlds_filter_match (gpointer item_ptr, gpointer user_data)
{
  WorldRowItem *item = item_ptr;
  NuvashaLauncherWorldsPage *self = user_data;

  if (self == NULL || self->search_needle == NULL ||
      *self->search_needle == '\0')
    return TRUE;

  return item != NULL && item->world != NULL &&
         item->world->search_key != NULL &&
         strstr (item->world->search_key, self->search_needle) != NULL;
}

GtkListView *
worlds_page_create_list_view (NuvashaLauncherWorldsPage *self)
{
  self->store = g_list_store_new (world_row_item_get_type ());
  self->filter = gtk_custom_filter_new (worlds_filter_match, self, NULL);
  self->filter_model = gtk_filter_list_model_new (
    G_LIST_MODEL (g_object_ref (self->store)),
    GTK_FILTER (g_object_ref (self->filter)));
  g_autoptr (GtkNoSelection) selection =
    gtk_no_selection_new (G_LIST_MODEL (g_object_ref (self->filter_model)));
  g_autoptr (GtkListItemFactory) factory = gtk_signal_list_item_factory_new ();

  g_signal_connect_object (factory, "setup",
                           G_CALLBACK (world_factory_setup), self, 0);
  g_signal_connect_object (factory, "bind",
                           G_CALLBACK (world_factory_bind), self, 0);
  g_signal_connect_object (factory, "unbind",
                           G_CALLBACK (world_factory_unbind), self, 0);

  GtkWidget *list = gtk_list_view_new (
    GTK_SELECTION_MODEL (g_steal_pointer (&selection)),
    g_steal_pointer (&factory));
  gtk_widget_add_css_class (list, "nuvashalauncher-virtual-list");
  gtk_widget_add_css_class (list, "nuvashalauncher-reorder-list");
  gtk_list_view_set_single_click_activate (GTK_LIST_VIEW (list), FALSE);
  return GTK_LIST_VIEW (list);
}

void
worlds_page_clear_items (NuvashaLauncherWorldsPage *self)
{
  if (self == NULL || self->store == NULL)
    return;

  guint n = g_list_model_get_n_items (G_LIST_MODEL (self->store));
  for (guint i = 0; i < n; i++)
    {
      g_autoptr (WorldRowItem) item =
        g_list_model_get_item (G_LIST_MODEL (self->store), i);
      if (item != NULL)
        item->world = NULL;
    }
  g_list_store_remove_all (self->store);
}

void
worlds_page_filter_rows (NuvashaLauncherWorldsPage *self)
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
worlds_page_rebuild_rows (NuvashaLauncherWorldsPage *self)
{
  worlds_page_clear_items (self);

  if (self->worlds != NULL && self->worlds->len > 0 && self->store != NULL)
    {
      g_autoptr (GPtrArray) batch = g_ptr_array_new_with_free_func (g_object_unref);
      for (guint i = 0; i < self->worlds->len; i++)
        {
          WorldEntry *w = g_ptr_array_index (self->worlds, i);
          g_ptr_array_add (batch, world_row_item_new (w, i));
        }
      g_list_store_splice (self->store, 0, 0, batch->pdata, batch->len);
    }

  worlds_page_filter_rows (self);
  adw_view_stack_set_visible_child_name (
    self->stack, self->worlds != NULL && self->worlds->len > 0 ? "list" : "empty");
}
