/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "config.h"
#include "worlds-page-private.h"
#include "util/task.h"
#include "app/desktop-shortcut.h"
#include "util/i18n.h"
#include "widgets/icons.h"
#include "minecraft/nbt.h"
#include "widgets/reorder-list.h"
#include "widgets/ui-feedback.h"

#define ROW_WIDGETS_KEY "nuvashalauncher-world-rw"

/* Virtualized world rows, native GTK4 drag-to-reorder, and async icon loading. */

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
  self->reorder_in_flight = TRUE;
  nuvashalauncher_task_scope_run_worker (
    nuvashalauncher_task_scope_new (self, NULL, on_reorder_worlds_done, NULL),
    reorder_worlds_thread, updates, (GDestroyNotify) g_ptr_array_unref);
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
  GtkWidget *icon;
  GtkLabel *title;
  GtkLabel *subtitle;
  GtkWidget *join_btn;
  GtkWidget *popover;
  GtkWidget *copy_seed_btn;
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

  if (rw->item == NULL || rw->item->world == NULL)
    return NULL;

  return gdk_content_provider_new_typed (G_TYPE_UINT, rw->item->index);
}

static gboolean
on_world_drop (GtkDropTarget *target G_GNUC_UNUSED,
               const GValue  *value,
               double         x G_GNUC_UNUSED,
               double         y G_GNUC_UNUSED,
               gpointer       user_data)
{
  WorldRowWidgets *rw = user_data;
  if (!G_VALUE_HOLDS_UINT (value) || rw->page == NULL || rw->item == NULL)
    return FALSE;

  guint from_index = g_value_get_uint (value);
  guint to_index = rw->item->index;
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

  g_autoptr (GtkBuilder) builder =
    gtk_builder_new_from_resource (NUVASHALAUNCHER_RESOURCE_PATH "/ui/world-row.ui");
  GtkWidget *root = GTK_WIDGET (gtk_builder_get_object (builder, "root"));
  GtkBox *card = GTK_BOX (gtk_builder_get_object (builder, "card"));
  GtkWidget *labels = GTK_WIDGET (gtk_builder_get_object (builder, "labels"));

  nuvashalauncher_reorder_row_attach_dnd (
    GTK_WIDGET (card), G_CALLBACK (on_world_drag_prepare), G_CALLBACK (on_world_drop), rw);

  rw->icon = nuvashalauncher_icon_widget_new_pack_placeholder ();
  gtk_widget_set_valign (rw->icon, GTK_ALIGN_CENTER);
  gtk_box_prepend (card, rw->icon);

  rw->title = GTK_LABEL (gtk_builder_get_object (builder, "title"));
  rw->subtitle = GTK_LABEL (gtk_builder_get_object (builder, "subtitle"));
  rw->popover = GTK_WIDGET (gtk_builder_get_object (builder, "popover"));
  rw->copy_seed_btn = GTK_WIDGET (gtk_builder_get_object (builder, "copy_seed_btn"));

  rw->join_btn = nuvashalauncher_ui_play_button_new_for_target (NULL, NULL, NULL);
  g_signal_connect (rw->join_btn, "clicked", G_CALLBACK (on_row_join_clicked), rw);
  gtk_box_insert_child_after (card, rw->join_btn, labels);

  g_signal_connect (gtk_builder_get_object (builder, "rename_btn"), "clicked",
                    G_CALLBACK (on_row_rename_clicked), rw);
  g_signal_connect (gtk_builder_get_object (builder, "duplicate_btn"), "clicked",
                    G_CALLBACK (on_row_duplicate_clicked), rw);
  g_signal_connect (gtk_builder_get_object (builder, "datapacks_btn"), "clicked",
                    G_CALLBACK (on_row_datapacks_clicked), rw);
  g_signal_connect (rw->copy_seed_btn, "clicked",
                    G_CALLBACK (on_row_copy_seed_clicked), rw);
  g_signal_connect (gtk_builder_get_object (builder, "shortcut_btn"), "clicked",
                    G_CALLBACK (on_row_shortcut_clicked), rw);
  g_signal_connect (gtk_builder_get_object (builder, "delete_btn"), "clicked",
                    G_CALLBACK (on_row_delete_clicked), rw);

  gtk_list_item_set_child (list_item, root);
  gtk_list_item_set_activatable (list_item, FALSE);
  g_object_set_data_full (G_OBJECT (list_item), ROW_WIDGETS_KEY,
                          rw, world_row_widgets_free);
}

static void
world_factory_bind (GtkSignalListItemFactory *factory G_GNUC_UNUSED,
                    GtkListItem *list_item,
                    gpointer user_data G_GNUC_UNUSED)
{
  WorldRowWidgets *rw =
    g_object_get_data (G_OBJECT (list_item), ROW_WIDGETS_KEY);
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
    g_object_get_data (G_OBJECT (list_item), ROW_WIDGETS_KEY);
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
  return nuvashalauncher_reorder_list_new (
    self->filter_model, GTK_WIDGET (self), G_CALLBACK (world_factory_setup),
    G_CALLBACK (world_factory_bind), G_CALLBACK (world_factory_unbind));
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
  nuvashalauncher_ui_update_search_filter (self->search_bar, &self->search_needle, self->filter);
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
