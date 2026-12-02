/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "servers-page-private.h"
#include "i18n.h"
#include "nbt.h"
#include "server-ping.h"
#include "ui-feedback.h"

#define SERVER_PING_CONCURRENCY 6
#define SERVER_SAVE_DEBOUNCE_MS 250

void
servers_page_entry_refresh_search_key (ServerEntry *s)
{
  g_autofree char *name_folded = s->name != NULL ? g_utf8_casefold (s->name, -1) : NULL;
  g_autofree char *ip_folded = s->ip != NULL ? g_utf8_casefold (s->ip, -1) : NULL;

  g_free (s->search_key);
  s->search_key = g_strconcat (name_folded != NULL ? name_folded : "",
                               " ", ip_folded != NULL ? ip_folded : "",
                               NULL);
}

void
servers_page_entry_free (ServerEntry *s)
{
  if (s == NULL)
    return;
  g_free (s->name);
  g_free (s->ip);
  g_free (s->icon_b64);
  g_free (s->search_key);
  g_free (s);
}

G_DEFINE_FINAL_TYPE (NuvashaLauncherServersPage, nuvashalauncher_servers_page, GTK_TYPE_BOX)

static NuvashaLauncherNbtTag *
build_servers_nbt (NuvashaLauncherServersPage *self)
{
  NuvashaLauncherNbtTag *root =
    nuvashalauncher_nbt_tag_new (NUVASHALAUNCHER_NBT_COMPOUND, "");
  NuvashaLauncherNbtTag *list =
    nuvashalauncher_nbt_new_list ("servers", NUVASHALAUNCHER_NBT_COMPOUND);

  for (guint i = 0; self->servers != NULL && i < self->servers->len; i++)
    {
      ServerEntry *s = g_ptr_array_index (self->servers, i);
      NuvashaLauncherNbtTag *c =
        nuvashalauncher_nbt_tag_new (NUVASHALAUNCHER_NBT_COMPOUND, NULL);

      nuvashalauncher_nbt_compound_set (
        c, nuvashalauncher_nbt_new_string ("name", s->name));
      nuvashalauncher_nbt_compound_set (
        c, nuvashalauncher_nbt_new_string ("ip", s->ip));

      if (s->has_accept_textures || s->accept_textures != 0)
        nuvashalauncher_nbt_compound_set (
          c, nuvashalauncher_nbt_new_byte ("acceptTextures", s->accept_textures));
      if (s->icon_b64 != NULL && *s->icon_b64 != '\0')
        nuvashalauncher_nbt_compound_set (
          c, nuvashalauncher_nbt_new_string ("icon", s->icon_b64));
      if (s->has_hidden)
        nuvashalauncher_nbt_compound_set (
          c, nuvashalauncher_nbt_new_byte ("hidden", s->hidden));

      g_ptr_array_add (list->v_list.items, c);
    }

  nuvashalauncher_nbt_compound_set (root, list);
  return root;
}

typedef struct {
  char *path;
  NuvashaLauncherNbtTag *root;
} ServersSaveOp;

static void
servers_save_op_free (ServersSaveOp *op)
{
  if (op == NULL)
    return;
  g_free (op->path);
  g_clear_pointer (&op->root, nuvashalauncher_nbt_tag_free);
  g_free (op);
}

static void
servers_save_thread (GTask        *task,
                     gpointer      source_object G_GNUC_UNUSED,
                     gpointer      task_data,
                     GCancellable *cancellable G_GNUC_UNUSED)
{
  ServersSaveOp *op = task_data;
  g_autoptr (GError) error = NULL;
  g_autofree char *dir = g_path_get_dirname (op->path);

  g_mkdir_with_parents (dir, 0755);
  if (!nuvashalauncher_nbt_write_file (op->root, op->path, FALSE, &error))
    {
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  g_task_return_boolean (task, TRUE);
}

static void
on_servers_save_done (GObject      *source,
                      GAsyncResult *result,
                      gpointer      user_data G_GNUC_UNUSED)
{
  NuvashaLauncherServersPage *self = NUVASHALAUNCHER_SERVERS_PAGE (source);
  g_autoptr (GError) error = NULL;
  gboolean ok = g_task_propagate_boolean (G_TASK (result), &error);

  self->save_in_flight = FALSE;

  if (!ok && error != NULL && self->toasts != NULL)
    nuvashalauncher_ui_error_toast (GTK_WIDGET (self),
                                    GTK_WIDGET (self->toasts), error);

  if (self->dispose_save_root != NULL && self->servers_dat_path != NULL)
    {
      ServersSaveOp *op = g_new0 (ServersSaveOp, 1);
      op->path = g_strdup (self->servers_dat_path);
      op->root = g_steal_pointer (&self->dispose_save_root);
      g_autoptr (GTask) task = g_task_new (NULL, NULL, NULL, NULL);
      g_task_set_task_data (task, op, (GDestroyNotify) servers_save_op_free);
      g_task_run_in_thread (task, servers_save_thread);
    }
  else if (self->save_pending && self->servers != NULL)
    {
      servers_page_save_dat_async (self);
    }
}

void
servers_page_save_dat_async (NuvashaLauncherServersPage *self)
{
  if (self == NULL || self->servers_dat_path == NULL || self->servers == NULL)
    return;

  g_clear_handle_id (&self->save_timer, g_source_remove);

  if (self->save_in_flight)
    {
      self->save_pending = TRUE;
      return;
    }

  self->save_in_flight = TRUE;
  self->save_pending = FALSE;

  ServersSaveOp *op = g_new0 (ServersSaveOp, 1);
  op->path = g_strdup (self->servers_dat_path);
  op->root = build_servers_nbt (self);

  g_autoptr (GTask) task =
    g_task_new (self, NULL, on_servers_save_done, NULL);
  g_task_set_task_data (task, op, (GDestroyNotify) servers_save_op_free);
  g_task_run_in_thread (task, servers_save_thread);
}

static gboolean
on_servers_save_debounce (gpointer user_data)
{
  NuvashaLauncherServersPage *self = NUVASHALAUNCHER_SERVERS_PAGE (user_data);
  self->save_timer = 0;
  servers_page_save_dat_async (self);
  return G_SOURCE_REMOVE;
}

void
servers_page_schedule_save (NuvashaLauncherServersPage *self)
{
  if (self == NULL || self->servers_dat_path == NULL)
    return;

  g_clear_handle_id (&self->save_timer, g_source_remove);
  self->save_timer =
    g_timeout_add (SERVER_SAVE_DEBOUNCE_MS, on_servers_save_debounce, self);
}

static void pump_server_pings (NuvashaLauncherServersPage *self);

void
servers_page_persist_and_reload (NuvashaLauncherServersPage *self)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_SERVERS_PAGE (self));

  g_clear_handle_id (&self->save_timer, g_source_remove);
  servers_page_save_dat_async (self);
  servers_page_rebuild_rows (self);

  if (self->ping_cancellable == NULL)
    self->ping_cancellable = g_cancellable_new ();
  pump_server_pings (self);
}

static void
on_server_search_changed (GtkEditable *editable G_GNUC_UNUSED, gpointer user_data)
{
  servers_page_filter_rows (NUVASHALAUNCHER_SERVERS_PAGE (user_data));
}

static gboolean
on_server_search_key (GtkEventControllerKey *controller G_GNUC_UNUSED,
                      guint keyval,
                      guint keycode G_GNUC_UNUSED,
                      GdkModifierType state,
                      gpointer user_data)
{
  NuvashaLauncherServersPage *self = NUVASHALAUNCHER_SERVERS_PAGE (user_data);

  if (keyval == GDK_KEY_f && (state & GDK_CONTROL_MASK))
    {
      nuvashalauncher_servers_page_set_search_visible (self, TRUE);
      return GDK_EVENT_STOP;
    }
  if (keyval == GDK_KEY_Escape && nuvashalauncher_servers_page_is_search_visible (self))
    {
      nuvashalauncher_servers_page_set_search_visible (self, FALSE);
      return GDK_EVENT_STOP;
    }
  return GDK_EVENT_PROPAGATE;
}

typedef struct {
  NuvashaLauncherServersPage *page;
  ServerEntry *entry; /* valid while ping_cancellable is current and not cancelled */
  GCancellable *cancellable;
} ServerPingReq;

static void
on_server_ping_ready (GObject *source G_GNUC_UNUSED,
                      GAsyncResult *result,
                      gpointer user_data)
{
  ServerPingReq *req = user_data;
  NuvashaLauncherServersPage *self = req->page;
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherServerStatus) status =
    nuvashalauncher_server_ping_finish (result, &error);
  guint idx = 0;

  if (self != NULL && req->cancellable == self->ping_cancellable &&
      !g_cancellable_is_cancelled (req->cancellable))
    {
      if (self->pings_in_flight > 0)
        self->pings_in_flight--;

      if (self->servers != NULL &&
          g_ptr_array_find (self->servers, req->entry, &idx))
        {
          req->entry->ping_in_flight = FALSE;
          req->entry->ping_done = TRUE;

          if (status != NULL)
            {
              req->entry->online = status->online;
              req->entry->players_online = status->players_online;
              req->entry->players_max = status->players_max;
              req->entry->ping_ms = status->ping_ms;

              if (status->icon_b64 != NULL && *status->icon_b64 != '\0' &&
                  g_strcmp0 (req->entry->icon_b64, status->icon_b64) != 0)
                {
                  g_free (req->entry->icon_b64);
                  req->entry->icon_b64 = g_strdup (status->icon_b64);
                  servers_page_schedule_save (self);
                }
            }
          else
            {
              req->entry->online = FALSE;
              req->entry->players_online = -1;
              req->entry->players_max = -1;
              req->entry->ping_ms = -1;
            }

          servers_page_notify_item_changed (self, idx);
        }

      pump_server_pings (self);
    }

  g_clear_object (&req->cancellable);
  g_clear_object (&req->page);
  g_free (req);
}

static void
pump_server_pings (NuvashaLauncherServersPage *self)
{
  if (self == NULL || self->servers == NULL || self->ping_cancellable == NULL ||
      g_cancellable_is_cancelled (self->ping_cancellable))
    return;

  for (guint i = 0; i < self->servers->len &&
                    self->pings_in_flight < SERVER_PING_CONCURRENCY; i++)
    {
      ServerEntry *s = g_ptr_array_index (self->servers, i);
      ServerPingReq *req = NULL;
      NuvashaLauncherTaskScope *scope = NULL;

      if (s->ping_done || s->ping_in_flight)
        continue;

      if (s->ip == NULL || *s->ip == '\0')
        {
          s->ping_done = TRUE;
          s->online = FALSE;
          servers_page_notify_item_changed (self, i);
          continue;
        }

      s->ping_in_flight = TRUE;
      self->pings_in_flight++;

      req = g_new0 (ServerPingReq, 1);
      req->page = g_object_ref (self);
      req->entry = s;
      req->cancellable = g_object_ref (self->ping_cancellable);

      scope = nuvashalauncher_server_ping_async (s->ip, on_server_ping_ready, req);
      nuvashalauncher_task_scope_release_when_done (scope, self->ping_cancellable);
    }
}

static void
ping_all_servers (NuvashaLauncherServersPage *self)
{
  if (self->ping_cancellable != NULL)
    {
      g_cancellable_cancel (self->ping_cancellable);
      g_clear_object (&self->ping_cancellable);
    }
  self->pings_in_flight = 0;

  if (self->servers == NULL || self->servers->len == 0)
    return;

  self->ping_cancellable = g_cancellable_new ();
  pump_server_pings (self);
}

static void
servers_load_thread (GTask        *task,
                     gpointer      source_object G_GNUC_UNUSED,
                     gpointer      task_data,
                     GCancellable *cancellable)
{
  const char *path = task_data;
  g_autoptr (GPtrArray) servers =
    g_ptr_array_new_with_free_func ((GDestroyNotify) servers_page_entry_free);

  if (path != NULL && g_file_test (path, G_FILE_TEST_IS_REGULAR))
    {
      g_autoptr (NuvashaLauncherNbtTag) root =
        nuvashalauncher_nbt_parse_file (path, NULL);
      NuvashaLauncherNbtTag *list =
        root != NULL ? nuvashalauncher_nbt_compound_get (root, "servers") : NULL;

      if (list != NULL && list->type == NUVASHALAUNCHER_NBT_LIST &&
          list->v_list.items != NULL)
        {
          for (guint i = 0; i < list->v_list.items->len; i++)
            {
              NuvashaLauncherNbtTag *c = g_ptr_array_index (list->v_list.items, i);
              if (g_cancellable_is_cancelled (cancellable))
                break;
              if (c->type != NUVASHALAUNCHER_NBT_COMPOUND)
                continue;

              ServerEntry *s = g_new0 (ServerEntry, 1);
              s->name = g_strdup (nuvashalauncher_nbt_compound_get_string (c, "name"));
              s->ip = g_strdup (nuvashalauncher_nbt_compound_get_string (c, "ip"));
              s->icon_b64 = g_strdup (nuvashalauncher_nbt_compound_get_string (c, "icon"));
              s->has_accept_textures =
                nuvashalauncher_nbt_compound_get (c, "acceptTextures") != NULL;
              s->accept_textures =
                nuvashalauncher_nbt_compound_get_byte (c, "acceptTextures", 0);
              s->has_hidden = nuvashalauncher_nbt_compound_get (c, "hidden") != NULL;
              s->hidden = nuvashalauncher_nbt_compound_get_byte (c, "hidden", 0);
              s->players_online = -1;
              s->players_max = -1;
              s->ping_ms = -1;
              servers_page_entry_refresh_search_key (s);
              g_ptr_array_add (servers, s);
            }
        }
    }

  if (g_cancellable_is_cancelled (cancellable))
    {
      g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_CANCELLED,
                               "cancelled");
      return;
    }

  g_task_return_pointer (task, g_steal_pointer (&servers),
                         (GDestroyNotify) g_ptr_array_unref);
}

static void
on_servers_load_done (GObject      *source,
                      GAsyncResult *result,
                      gpointer      user_data G_GNUC_UNUSED)
{
  NuvashaLauncherServersPage *self = NUVASHALAUNCHER_SERVERS_PAGE (source);
  g_autoptr (GPtrArray) servers =
    g_task_propagate_pointer (G_TASK (result), NULL);

  if (self->load_cancellable != g_task_get_cancellable (G_TASK (result)) ||
      g_cancellable_is_cancelled (self->load_cancellable) ||
      servers == NULL)
    return;

  servers_page_clear_items (self);
  g_clear_pointer (&self->servers, g_ptr_array_unref);
  self->servers = g_steal_pointer (&servers);
  servers_page_rebuild_rows (self);
  ping_all_servers (self);
}

void
nuvashalauncher_servers_page_reload (NuvashaLauncherServersPage *self)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_SERVERS_PAGE (self));

  if (self->load_cancellable != NULL)
    {
      g_cancellable_cancel (self->load_cancellable);
      g_clear_object (&self->load_cancellable);
    }

  if (self->ping_cancellable != NULL)
    {
      g_cancellable_cancel (self->ping_cancellable);
      g_clear_object (&self->ping_cancellable);
    }
  self->pings_in_flight = 0;

  if (self->servers_dat_path == NULL)
    {
      servers_page_clear_items (self);
      if (self->servers != NULL)
        g_ptr_array_set_size (self->servers, 0);
      servers_page_rebuild_rows (self);
      return;
    }

  self->load_cancellable = g_cancellable_new ();
  g_autoptr (GTask) task =
    g_task_new (self, self->load_cancellable, on_servers_load_done, NULL);
  g_task_set_task_data (task, g_strdup (self->servers_dat_path), g_free);
  g_task_run_in_thread (task, servers_load_thread);
}

static void
on_add_server_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  servers_page_present_dialog (NUVASHALAUNCHER_SERVERS_PAGE (user_data), FALSE, 0);
}

static void
on_refresh_servers_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  nuvashalauncher_servers_page_reload (NUVASHALAUNCHER_SERVERS_PAGE (user_data));
}

static void
nuvashalauncher_servers_page_dispose (GObject *object)
{
  NuvashaLauncherServersPage *self = NUVASHALAUNCHER_SERVERS_PAGE (object);

  if (self->load_cancellable != NULL)
    {
      g_cancellable_cancel (self->load_cancellable);
      g_clear_object (&self->load_cancellable);
    }

  if (self->ping_cancellable != NULL)
    {
      g_cancellable_cancel (self->ping_cancellable);
      g_clear_object (&self->ping_cancellable);
    }
  self->pings_in_flight = 0;

  {
    gboolean had_unsaved = self->save_timer != 0 || self->save_pending;
    g_clear_handle_id (&self->save_timer, g_source_remove);
    if (had_unsaved && self->servers_dat_path != NULL && self->servers != NULL)
      {
        if (!self->save_in_flight)
          {
            ServersSaveOp *op = g_new0 (ServersSaveOp, 1);
            op->path = g_strdup (self->servers_dat_path);
            op->root = build_servers_nbt (self);
            self->save_pending = FALSE;
            g_autoptr (GTask) task = g_task_new (NULL, NULL, NULL, NULL);
            g_task_set_task_data (task, op, (GDestroyNotify) servers_save_op_free);
            g_task_run_in_thread (task, servers_save_thread);
          }
        else
          {
            g_clear_pointer (&self->dispose_save_root,
                             nuvashalauncher_nbt_tag_free);
            self->dispose_save_root = build_servers_nbt (self);
          }
      }
    else
      {
        self->save_pending = FALSE;
      }
  }

  self->toasts = NULL;

  if (self->header_bar != NULL)
    nuvashalauncher_servers_page_detach_header (self, self->header_bar);
  g_clear_object (&self->header_search_clamp);
  g_clear_object (&self->search_bar);
  g_clear_object (&self->add_button);
  g_clear_object (&self->refresh_button);

  g_clear_object (&self->instance);
  g_clear_object (&self->launcher);
  if (self->filter != NULL)
    gtk_custom_filter_set_filter_func (self->filter, NULL, NULL, NULL);
  servers_page_clear_items (self);
  self->list_view = NULL;
  g_clear_object (&self->filter_model);
  g_clear_object (&self->filter);
  g_clear_object (&self->store);
  g_clear_object (&self->fallback_texture);
  g_clear_pointer (&self->search_needle, g_free);
  g_clear_pointer (&self->servers, g_ptr_array_unref);
  g_clear_pointer (&self->icon_cache, g_hash_table_unref);

  G_OBJECT_CLASS (nuvashalauncher_servers_page_parent_class)->dispose (object);
}

static void
nuvashalauncher_servers_page_finalize (GObject *object)
{
  NuvashaLauncherServersPage *self = NUVASHALAUNCHER_SERVERS_PAGE (object);

  g_clear_pointer (&self->servers_dat_path, g_free);
  g_clear_pointer (&self->dispose_save_root, nuvashalauncher_nbt_tag_free);

  G_OBJECT_CLASS (nuvashalauncher_servers_page_parent_class)->finalize (object);
}

static void
nuvashalauncher_servers_page_class_init (NuvashaLauncherServersPageClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);

  object_class->dispose = nuvashalauncher_servers_page_dispose;
  object_class->finalize = nuvashalauncher_servers_page_finalize;
}

static void
nuvashalauncher_servers_page_init (NuvashaLauncherServersPage *self)
{
  self->servers = g_ptr_array_new_with_free_func ((GDestroyNotify) servers_page_entry_free);
  self->icon_cache = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_object_unref);
  gtk_orientable_set_orientation (GTK_ORIENTABLE (self), GTK_ORIENTATION_VERTICAL);
  gtk_widget_set_vexpand (GTK_WIDGET (self), TRUE);
}

static void
on_servers_first_map (GtkWidget *widget, gpointer user_data G_GNUC_UNUSED)
{
  if (g_object_get_data (G_OBJECT (widget), "first-map-done") != NULL)
    return;
  g_object_set_data (G_OBJECT (widget), "first-map-done", GINT_TO_POINTER (1));
  nuvashalauncher_servers_page_reload (NUVASHALAUNCHER_SERVERS_PAGE (widget));
}

NuvashaLauncherServersPage *
nuvashalauncher_servers_page_new (NuvashaLauncherInstance *instance,
                                  NuvashaLauncher *launcher)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE (instance), NULL);

  NuvashaLauncherServersPage *self = g_object_new (NUVASHALAUNCHER_TYPE_SERVERS_PAGE, NULL);
  g_autofree char *dir = NULL;

  self->instance = g_object_ref (instance);
  self->launcher = launcher != NULL ? g_object_ref (launcher) : NULL;
  g_object_get (instance, "directory", &dir, NULL);
  if (dir != NULL)
    self->servers_dat_path = g_build_filename (dir, "servers.dat", NULL);

  GtkBox *inner = GTK_BOX (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  gtk_widget_set_vexpand (GTK_WIDGET (inner), TRUE);

  GtkBox *bar = GTK_BOX (gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6));
  gtk_widget_set_margin_top (GTK_WIDGET (bar), 8);
  gtk_widget_set_margin_bottom (GTK_WIDGET (bar), 8);
  gtk_widget_set_margin_start (GTK_WIDGET (bar), 12);
  gtk_widget_set_margin_end (GTK_WIDGET (bar), 12);

  GtkWidget *add_btn = gtk_button_new_from_icon_name ("list-add-symbolic");
  gtk_widget_set_valign (add_btn, GTK_ALIGN_CENTER);
  nuvashalauncher_ui_prepare_icon_button (add_btn, _("Add server"));
  g_signal_connect_object (add_btn, "clicked", G_CALLBACK (on_add_server_clicked), self, 0);

  GtkWidget *spacer = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_hexpand (spacer, TRUE);

  GtkWidget *refresh_btn = gtk_button_new_from_icon_name ("view-refresh-symbolic");
  gtk_widget_set_valign (refresh_btn, GTK_ALIGN_CENTER);
  nuvashalauncher_ui_prepare_icon_button (refresh_btn, _("Refresh"));
  g_signal_connect_object (refresh_btn, "clicked",
                           G_CALLBACK (on_refresh_servers_clicked), self, 0);

  gtk_box_append (bar, add_btn);
  gtk_box_append (bar, spacer);
  gtk_box_append (bar, refresh_btn);
  gtk_box_append (inner, GTK_WIDGET (bar));
  self->bar = bar;
  self->add_button = g_object_ref_sink (add_btn);
  self->refresh_button = g_object_ref_sink (refresh_btn);

  self->stack = ADW_VIEW_STACK (adw_view_stack_new ());
  gtk_widget_set_vexpand (GTK_WIDGET (self->stack), TRUE);

  self->list_view = servers_page_create_list_view (self);

  GtkScrolledWindow *scroller = GTK_SCROLLED_WINDOW (gtk_scrolled_window_new ());
  gtk_scrolled_window_set_policy (scroller, GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_child (scroller, GTK_WIDGET (self->list_view));

  AdwStatusPage *empty = ADW_STATUS_PAGE (adw_status_page_new ());
  gtk_widget_set_hexpand (GTK_WIDGET (empty), TRUE);
  gtk_widget_set_vexpand (GTK_WIDGET (empty), TRUE);
  adw_status_page_set_icon_name (empty, "network-server-symbolic");
  adw_status_page_set_title (empty, _("No servers"));

  GtkWidget *empty_add = gtk_button_new_with_label (_("Add server"));
  gtk_widget_add_css_class (empty_add, "suggested-action");
  gtk_widget_add_css_class (empty_add, "pill");
  gtk_widget_set_halign (empty_add, GTK_ALIGN_CENTER);
  g_signal_connect_object (empty_add, "clicked", G_CALLBACK (on_add_server_clicked), self, 0);
  adw_status_page_set_child (empty, empty_add);

  adw_view_stack_add_named (self->stack, GTK_WIDGET (scroller), "list");
  adw_view_stack_add_named (self->stack, GTK_WIDGET (empty), "empty");
  gtk_box_append (inner, GTK_WIDGET (self->stack));

  self->toasts = ADW_TOAST_OVERLAY (adw_toast_overlay_new ());
  adw_toast_overlay_set_child (self->toasts, GTK_WIDGET (inner));
  gtk_box_append (GTK_BOX (self), GTK_WIDGET (self->toasts));

  self->search_bar = GTK_SEARCH_ENTRY (g_object_ref_sink (gtk_search_entry_new ()));
  gtk_search_entry_set_placeholder_text (self->search_bar, _("Search"));
  gtk_widget_set_hexpand (GTK_WIDGET (self->search_bar), TRUE);
  gtk_widget_set_visible (GTK_WIDGET (self->search_bar), FALSE);
  g_signal_connect_object (self->search_bar, "changed",
                           G_CALLBACK (on_server_search_changed), self, 0);

  GtkEventController *keys = gtk_event_controller_key_new ();
  gtk_event_controller_set_propagation_phase (keys, GTK_PHASE_CAPTURE);
  gtk_widget_add_controller (GTK_WIDGET (self), keys);
  g_signal_connect_object (keys, "key-pressed",
                           G_CALLBACK (on_server_search_key), self, 0);

  g_signal_connect (self, "map", G_CALLBACK (on_servers_first_map), NULL);
  return self;
}

void
nuvashalauncher_servers_page_set_search_visible (NuvashaLauncherServersPage *self,
                                                 gboolean visible)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_SERVERS_PAGE (self));
  if (self->search_bar == NULL)
    return;

  gtk_widget_set_visible (GTK_WIDGET (self->search_bar), visible);
  if (self->header_search_clamp != NULL)
    gtk_widget_set_visible (GTK_WIDGET (self->header_search_clamp), visible);
  if (visible)
    gtk_widget_grab_focus (GTK_WIDGET (self->search_bar));
  else
    {
      gtk_editable_set_text (GTK_EDITABLE (self->search_bar), "");
      gtk_widget_grab_focus (GTK_WIDGET (self));
    }
}

gboolean
nuvashalauncher_servers_page_is_search_visible (NuvashaLauncherServersPage *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_SERVERS_PAGE (self), FALSE);
  return self->search_bar != NULL &&
         gtk_widget_get_visible (GTK_WIDGET (self->search_bar));
}

void
nuvashalauncher_servers_page_attach_header (NuvashaLauncherServersPage *self,
                                            AdwHeaderBar *header)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_SERVERS_PAGE (self));
  g_return_if_fail (ADW_IS_HEADER_BAR (header));

  if (self->header_bar == header)
    return;
  if (self->header_bar != NULL)
    nuvashalauncher_servers_page_detach_header (self, self->header_bar);

  self->header_bar = header;
  if (self->header_search_clamp == NULL)
    {
      self->header_search_clamp = ADW_CLAMP (g_object_ref_sink (adw_clamp_new ()));
      adw_clamp_set_maximum_size (self->header_search_clamp, 460);
      gtk_widget_set_hexpand (GTK_WIDGET (self->header_search_clamp), TRUE);
    }

  adw_clamp_set_child (self->header_search_clamp, GTK_WIDGET (self->search_bar));
  gtk_widget_set_visible (GTK_WIDGET (self->header_search_clamp),
                          gtk_widget_get_visible (GTK_WIDGET (self->search_bar)));
  adw_header_bar_set_title_widget (header, GTK_WIDGET (self->header_search_clamp));

  if (gtk_widget_get_parent (self->add_button) == GTK_WIDGET (self->bar))
    gtk_box_remove (self->bar, self->add_button);
  adw_header_bar_pack_start (header, self->add_button);

  if (gtk_widget_get_parent (self->refresh_button) == GTK_WIDGET (self->bar))
    gtk_box_remove (self->bar, self->refresh_button);
  adw_header_bar_pack_end (header, self->refresh_button);

  gtk_widget_set_visible (GTK_WIDGET (self->bar), FALSE);
}

void
nuvashalauncher_servers_page_detach_header (NuvashaLauncherServersPage *self,
                                            AdwHeaderBar *header)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_SERVERS_PAGE (self));
  if (self->header_bar != header || header == NULL)
    return;

  self->header_bar = NULL;
  adw_header_bar_set_title_widget (header, NULL);
  if (gtk_widget_is_ancestor (self->add_button, GTK_WIDGET (header)))
    adw_header_bar_remove (header, self->add_button);
  if (gtk_widget_is_ancestor (self->refresh_button, GTK_WIDGET (header)))
    adw_header_bar_remove (header, self->refresh_button);
  if (gtk_widget_get_parent (self->add_button) != GTK_WIDGET (self->bar))
    gtk_box_prepend (self->bar, self->add_button);
  if (gtk_widget_get_parent (self->refresh_button) != GTK_WIDGET (self->bar))
    gtk_box_append (self->bar, self->refresh_button);
  gtk_widget_set_visible (GTK_WIDGET (self->bar), TRUE);
  if (self->header_search_clamp != NULL)
    adw_clamp_set_child (self->header_search_clamp, NULL);
}
