/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "worlds-page-private.h"
#include "i18n.h"
#include "ui-feedback.h"

void
worlds_page_world_entry_free (WorldEntry *w)
{
  if (w == NULL)
    return;
  g_free (w->folder_name);
  g_free (w->path);
  g_free (w->level_dat_path);
  g_free (w->icon_path);
  g_free (w->name);
  g_free (w->search_key);
  g_free (w);
}

G_DEFINE_FINAL_TYPE (NuvashaLauncherWorldsPage, nuvashalauncher_worlds_page, GTK_TYPE_BOX)

void
worlds_page_show_toast (NuvashaLauncherWorldsPage *self, const char *msg)
{
  nuvashalauncher_ui_show_toast (GTK_WIDGET (self), GTK_WIDGET (self->toasts), msg);
}

static void
on_world_search_changed (GtkEditable *editable G_GNUC_UNUSED, gpointer user_data)
{
  worlds_page_filter_rows (NUVASHALAUNCHER_WORLDS_PAGE (user_data));
}

static gboolean
on_world_search_key (GtkEventControllerKey *controller G_GNUC_UNUSED,
                     guint keyval,
                     guint keycode G_GNUC_UNUSED,
                     GdkModifierType state,
                     gpointer user_data)
{
  NuvashaLauncherWorldsPage *self = NUVASHALAUNCHER_WORLDS_PAGE (user_data);

  if (self->datapacks_page != NULL)
    return GDK_EVENT_PROPAGATE;

  if (keyval == GDK_KEY_f && (state & GDK_CONTROL_MASK))
    {
      nuvashalauncher_worlds_page_set_search_visible (self, TRUE);
      return GDK_EVENT_STOP;
    }
  if (keyval == GDK_KEY_Escape && nuvashalauncher_worlds_page_is_search_visible (self))
    {
      nuvashalauncher_worlds_page_set_search_visible (self, FALSE);
      return GDK_EVENT_STOP;
    }
  return GDK_EVENT_PROPAGATE;
}

static void
worlds_reload_thread (GTask *task,
                      gpointer source_object G_GNUC_UNUSED,
                      gpointer task_data,
                      GCancellable *cancellable)
{
  const char *saves_dir = task_data;
  g_autoptr (GPtrArray) worlds =
    g_ptr_array_new_with_free_func ((GDestroyNotify) worlds_page_world_entry_free);

  if (saves_dir != NULL && g_file_test (saves_dir, G_FILE_TEST_IS_DIR))
    {
      g_autoptr (GDir) dir = g_dir_open (saves_dir, 0, NULL);
      if (dir != NULL)
        {
          const char *name = NULL;
          while (!g_cancellable_is_cancelled (cancellable) &&
                 (name = g_dir_read_name (dir)) != NULL)
            {
              WorldEntry *w = worlds_page_read_world_entry (saves_dir, name);
              if (w != NULL)
                g_ptr_array_add (worlds, w);
            }
        }
    }

  if (g_cancellable_is_cancelled (cancellable))
    {
      g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_CANCELLED,
                               "cancelled");
      return;
    }

  g_ptr_array_sort (worlds, worlds_page_compare_worlds);
  g_task_return_pointer (task, g_steal_pointer (&worlds),
                         (GDestroyNotify) g_ptr_array_unref);
}

static void
on_worlds_reload_done (GObject *source,
                       GAsyncResult *result,
                       gpointer user_data G_GNUC_UNUSED)
{
  NuvashaLauncherWorldsPage *self = NUVASHALAUNCHER_WORLDS_PAGE (source);
  g_autoptr (GPtrArray) worlds = g_task_propagate_pointer (G_TASK (result), NULL);

  if (self->reload_cancellable != g_task_get_cancellable (G_TASK (result)) ||
      g_cancellable_is_cancelled (self->reload_cancellable) ||
      worlds == NULL)
    return;

  worlds_page_clear_items (self);
  g_clear_pointer (&self->worlds, g_ptr_array_unref);
  self->worlds = g_steal_pointer (&worlds);
  worlds_page_rebuild_rows (self);
}

void
nuvashalauncher_worlds_page_reload (NuvashaLauncherWorldsPage *self)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_WORLDS_PAGE (self));

  if (self->reload_cancellable != NULL)
    {
      g_cancellable_cancel (self->reload_cancellable);
      g_clear_object (&self->reload_cancellable);
    }

  if (self->worlds == NULL)
    return;

  if (self->saves_dir == NULL || !g_file_test (self->saves_dir, G_FILE_TEST_IS_DIR))
    {
      worlds_page_clear_items (self);
      g_ptr_array_set_size (self->worlds, 0);
      worlds_page_rebuild_rows (self);
      return;
    }

  self->reload_cancellable = g_cancellable_new ();
  g_autoptr (GTask) task =
    g_task_new (self, self->reload_cancellable, on_worlds_reload_done, NULL);
  g_task_set_task_data (task, g_strdup (self->saves_dir), g_free);
  g_task_run_in_thread (task, worlds_reload_thread);
}

static void
on_refresh_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  nuvashalauncher_worlds_page_reload (NUVASHALAUNCHER_WORLDS_PAGE (user_data));
}

static void
nuvashalauncher_worlds_page_dispose (GObject *object)
{
  NuvashaLauncherWorldsPage *self = NUVASHALAUNCHER_WORLDS_PAGE (object);

  if (self->reload_cancellable != NULL)
    {
      g_cancellable_cancel (self->reload_cancellable);
      g_clear_object (&self->reload_cancellable);
    }

  if (self->header_bar != NULL)
    nuvashalauncher_worlds_page_detach_header (self, self->header_bar);
  self->datapacks_page = NULL;
  self->nav_view = NULL;
  g_clear_object (&self->back_button);
  g_clear_object (&self->header_search_clamp);
  g_clear_object (&self->search_bar);
  g_clear_object (&self->add_button);
  g_clear_object (&self->right_actions);

  g_clear_object (&self->instance);
  g_clear_object (&self->launcher);
  g_clear_pointer (&self->saves_dir, g_free);
  if (self->filter != NULL)
    gtk_custom_filter_set_filter_func (self->filter, NULL, NULL, NULL);
  worlds_page_clear_items (self);
  self->list_view = NULL;
  g_clear_object (&self->filter_model);
  g_clear_object (&self->filter);
  g_clear_object (&self->store);
  g_clear_pointer (&self->search_needle, g_free);
  g_clear_pointer (&self->worlds, g_ptr_array_unref);

  G_OBJECT_CLASS (nuvashalauncher_worlds_page_parent_class)->dispose (object);
}

static void
nuvashalauncher_worlds_page_class_init (NuvashaLauncherWorldsPageClass *klass)
{
  G_OBJECT_CLASS (klass)->dispose = nuvashalauncher_worlds_page_dispose;
}

static void
nuvashalauncher_worlds_page_init (NuvashaLauncherWorldsPage *self)
{
  self->worlds = g_ptr_array_new_with_free_func ((GDestroyNotify) worlds_page_world_entry_free);
  gtk_orientable_set_orientation (GTK_ORIENTABLE (self), GTK_ORIENTATION_VERTICAL);
  gtk_widget_set_vexpand (GTK_WIDGET (self), TRUE);
}

static void worlds_attach_own_header (NuvashaLauncherWorldsPage *self, AdwHeaderBar *header);
static void worlds_detach_own_header (NuvashaLauncherWorldsPage *self, AdwHeaderBar *header);
static void worlds_attach_datapacks_header (NuvashaLauncherWorldsPage *self, AdwHeaderBar *header);
static void worlds_detach_datapacks_header (NuvashaLauncherWorldsPage *self, AdwHeaderBar *header);

static void
on_back_to_worlds_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherWorldsPage *self = NUVASHALAUNCHER_WORLDS_PAGE (user_data);

  if (self->nav_view != NULL)
    adw_navigation_view_pop (self->nav_view);
}

static void
on_nav_view_popped (AdwNavigationView *nav_view G_GNUC_UNUSED,
                    AdwNavigationPage *page G_GNUC_UNUSED,
                    gpointer user_data)
{
  NuvashaLauncherWorldsPage *self = NUVASHALAUNCHER_WORLDS_PAGE (user_data);

  if (self->datapacks_page == NULL)
    return;

  if (self->header_bar != NULL)
    worlds_detach_datapacks_header (self, self->header_bar);

  self->datapacks_page = NULL;

  if (self->header_bar != NULL)
    worlds_attach_own_header (self, self->header_bar);
}

void
worlds_page_on_datapacks_clicked (GtkButton *button, gpointer user_data)
{
  NuvashaLauncherWorldsPage *self = NUVASHALAUNCHER_WORLDS_PAGE (user_data);
  WorldEntry *w = g_object_get_data (G_OBJECT (button), "nuvashalauncher-world");

  if (w == NULL || w->path == NULL || self->nav_view == NULL || self->datapacks_page != NULL)
    return;

  NuvashaLauncherContentPage *dp =
    nuvashalauncher_content_page_new_with_base (self->instance,
                                                NUVASHALAUNCHER_CONTENT_DATAPACK,
                                                w->path);
  if (dp == NULL)
    return;

  self->datapacks_page = dp;
  nuvashalauncher_content_page_reset_for_tab_switch (dp);

  AdwNavigationPage *dp_nav = adw_navigation_page_new (
    GTK_WIDGET (dp),
    w->name != NULL && *w->name != '\0' ? w->name : _("Datapacks"));
  adw_navigation_page_set_tag (dp_nav, "datapacks");

  if (self->header_bar != NULL)
    {
      worlds_detach_own_header (self, self->header_bar);
      worlds_attach_datapacks_header (self, self->header_bar);
    }

  adw_navigation_view_push (self->nav_view, dp_nav);
}

static void
on_worlds_first_map (GtkWidget *widget, gpointer user_data G_GNUC_UNUSED)
{
  if (g_object_get_data (G_OBJECT (widget), "first-map-done") != NULL)
    return;
  g_object_set_data (G_OBJECT (widget), "first-map-done", GINT_TO_POINTER (1));
  nuvashalauncher_worlds_page_reload (NUVASHALAUNCHER_WORLDS_PAGE (widget));
}

NuvashaLauncherWorldsPage *
nuvashalauncher_worlds_page_new (NuvashaLauncherInstance *instance,
                                 NuvashaLauncher *launcher)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE (instance), NULL);

  NuvashaLauncherWorldsPage *self = g_object_new (NUVASHALAUNCHER_TYPE_WORLDS_PAGE, NULL);
  g_autofree char *dir = NULL;

  self->instance = g_object_ref (instance);
  self->launcher = launcher != NULL ? g_object_ref (launcher) : NULL;
  g_object_get (instance, "directory", &dir, NULL);
  if (dir != NULL)
    self->saves_dir = g_build_filename (dir, "saves", NULL);

  GtkBox *inner = GTK_BOX (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  gtk_widget_set_vexpand (GTK_WIDGET (inner), TRUE);

  GtkBox *bar = GTK_BOX (gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6));
  gtk_widget_set_margin_top (GTK_WIDGET (bar), 8);
  gtk_widget_set_margin_bottom (GTK_WIDGET (bar), 8);
  gtk_widget_set_margin_start (GTK_WIDGET (bar), 12);
  gtk_widget_set_margin_end (GTK_WIDGET (bar), 12);

  GtkWidget *add_btn = gtk_button_new_from_icon_name ("list-add-symbolic");
  gtk_widget_set_valign (add_btn, GTK_ALIGN_CENTER);
  nuvashalauncher_ui_prepare_icon_button (add_btn, _("Add world…"));
  g_signal_connect_object (add_btn, "clicked", G_CALLBACK (worlds_page_on_add_world_clicked), self, 0);

  GtkWidget *spacer = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_hexpand (spacer, TRUE);

  GtkBox *right_actions = GTK_BOX (gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6));
  gtk_widget_set_valign (GTK_WIDGET (right_actions), GTK_ALIGN_CENTER);

  GtkWidget *folder_btn = gtk_button_new_from_icon_name ("folder-symbolic");
  nuvashalauncher_ui_prepare_icon_button (folder_btn, _("Open folder"));
  g_signal_connect_object (folder_btn, "clicked", G_CALLBACK (worlds_page_on_open_folder_clicked), self, 0);

  GtkWidget *refresh_btn = gtk_button_new_from_icon_name ("view-refresh-symbolic");
  nuvashalauncher_ui_prepare_icon_button (refresh_btn, _("Refresh"));
  g_signal_connect_object (refresh_btn, "clicked", G_CALLBACK (on_refresh_clicked), self, 0);

  gtk_box_append (right_actions, folder_btn);
  gtk_box_append (right_actions, refresh_btn);

  gtk_box_append (bar, add_btn);
  gtk_box_append (bar, spacer);
  gtk_box_append (bar, GTK_WIDGET (right_actions));
  gtk_box_append (inner, GTK_WIDGET (bar));
  self->bar = bar;
  self->add_button = g_object_ref_sink (add_btn);
  self->right_actions = g_object_ref_sink (GTK_WIDGET (right_actions));

  self->stack = ADW_VIEW_STACK (adw_view_stack_new ());
  gtk_widget_set_vexpand (GTK_WIDGET (self->stack), TRUE);

  self->list_view = worlds_page_create_list_view (self);

  GtkScrolledWindow *scroller = GTK_SCROLLED_WINDOW (gtk_scrolled_window_new ());
  gtk_scrolled_window_set_policy (scroller, GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_child (scroller, GTK_WIDGET (self->list_view));

  AdwStatusPage *empty = ADW_STATUS_PAGE (adw_status_page_new ());
  gtk_widget_set_hexpand (GTK_WIDGET (empty), TRUE);
  gtk_widget_set_vexpand (GTK_WIDGET (empty), TRUE);
  adw_status_page_set_icon_name (empty, "applications-games-symbolic");
  adw_status_page_set_title (empty, _("No worlds"));

  GtkWidget *empty_add_btn = gtk_button_new_with_label (_("Add world…"));
  gtk_widget_add_css_class (empty_add_btn, "suggested-action");
  gtk_widget_add_css_class (empty_add_btn, "pill");
  gtk_widget_set_halign (empty_add_btn, GTK_ALIGN_CENTER);
  g_signal_connect_object (empty_add_btn, "clicked", G_CALLBACK (worlds_page_on_add_world_clicked), self, 0);
  adw_status_page_set_child (empty, empty_add_btn);

  adw_view_stack_add_named (self->stack, GTK_WIDGET (scroller), "list");
  adw_view_stack_add_named (self->stack, GTK_WIDGET (empty), "empty");
  gtk_box_append (inner, GTK_WIDGET (self->stack));

  self->toasts = ADW_TOAST_OVERLAY (adw_toast_overlay_new ());
  adw_toast_overlay_set_child (self->toasts, GTK_WIDGET (inner));

  self->nav_view = ADW_NAVIGATION_VIEW (adw_navigation_view_new ());
  gtk_widget_set_vexpand (GTK_WIDGET (self->nav_view), TRUE);
  gtk_widget_set_hexpand (GTK_WIDGET (self->nav_view), TRUE);
  {
    AdwNavigationPage *worlds_nav_page =
      adw_navigation_page_new (GTK_WIDGET (self->toasts), _("Worlds"));
    adw_navigation_page_set_tag (worlds_nav_page, "worlds");
    adw_navigation_view_add (self->nav_view, worlds_nav_page);
  }
  g_signal_connect_object (self->nav_view, "popped",
                           G_CALLBACK (on_nav_view_popped), self, 0);
  gtk_box_append (GTK_BOX (self), GTK_WIDGET (self->nav_view));

  GtkWidget *back_btn = gtk_button_new_from_icon_name ("go-previous-symbolic");
  gtk_widget_set_valign (back_btn, GTK_ALIGN_CENTER);
  nuvashalauncher_ui_prepare_icon_button (back_btn, _("Back"));
  g_signal_connect_object (back_btn, "clicked",
                           G_CALLBACK (on_back_to_worlds_clicked), self, 0);
  self->back_button = g_object_ref_sink (back_btn);

  self->search_bar = GTK_SEARCH_ENTRY (g_object_ref_sink (gtk_search_entry_new ()));
  gtk_search_entry_set_placeholder_text (self->search_bar, _("Search"));
  gtk_widget_set_hexpand (GTK_WIDGET (self->search_bar), TRUE);
  gtk_widget_set_visible (GTK_WIDGET (self->search_bar), FALSE);
  g_signal_connect_object (self->search_bar, "changed",
                           G_CALLBACK (on_world_search_changed), self, 0);

  GtkEventController *keys = gtk_event_controller_key_new ();
  gtk_event_controller_set_propagation_phase (keys, GTK_PHASE_CAPTURE);
  gtk_widget_add_controller (GTK_WIDGET (self), keys);
  g_signal_connect_object (keys, "key-pressed",
                           G_CALLBACK (on_world_search_key), self, 0);

  g_signal_connect (self, "map", G_CALLBACK (on_worlds_first_map), NULL);
  return self;
}

void
nuvashalauncher_worlds_page_set_search_visible (NuvashaLauncherWorldsPage *self,
                                                gboolean visible)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_WORLDS_PAGE (self));
  if (self->datapacks_page != NULL)
    {
      nuvashalauncher_content_page_set_installed_search_visible (
        self->datapacks_page, visible);
      return;
    }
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
nuvashalauncher_worlds_page_is_search_visible (NuvashaLauncherWorldsPage *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_WORLDS_PAGE (self), FALSE);
  if (self->datapacks_page != NULL)
    return nuvashalauncher_content_page_is_installed_search_visible (
      self->datapacks_page);
  return self->search_bar != NULL &&
         gtk_widget_get_visible (GTK_WIDGET (self->search_bar));
}

static void
worlds_attach_own_header (NuvashaLauncherWorldsPage *self, AdwHeaderBar *header)
{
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

  if (gtk_widget_get_parent (self->right_actions) == GTK_WIDGET (self->bar))
    gtk_box_remove (self->bar, self->right_actions);
  adw_header_bar_pack_end (header, self->right_actions);

  gtk_widget_set_visible (GTK_WIDGET (self->bar), FALSE);
}

static void
worlds_detach_own_header (NuvashaLauncherWorldsPage *self, AdwHeaderBar *header)
{
  adw_header_bar_set_title_widget (header, NULL);
  if (gtk_widget_is_ancestor (self->add_button, GTK_WIDGET (header)))
    adw_header_bar_remove (header, self->add_button);
  if (gtk_widget_is_ancestor (self->right_actions, GTK_WIDGET (header)))
    adw_header_bar_remove (header, self->right_actions);
  if (gtk_widget_get_parent (self->add_button) != GTK_WIDGET (self->bar))
    gtk_box_prepend (self->bar, self->add_button);
  if (gtk_widget_get_parent (self->right_actions) != GTK_WIDGET (self->bar))
    gtk_box_append (self->bar, self->right_actions);
  gtk_widget_set_visible (GTK_WIDGET (self->bar), TRUE);
  if (self->header_search_clamp != NULL)
    adw_clamp_set_child (self->header_search_clamp, NULL);
}

static void
worlds_attach_datapacks_header (NuvashaLauncherWorldsPage *self, AdwHeaderBar *header)
{
  if (self->back_button != NULL &&
      !gtk_widget_is_ancestor (self->back_button, GTK_WIDGET (header)))
    adw_header_bar_pack_start (header, self->back_button);
  if (self->datapacks_page != NULL)
    nuvashalauncher_content_page_attach_header (self->datapacks_page, header);
}

static void
worlds_detach_datapacks_header (NuvashaLauncherWorldsPage *self, AdwHeaderBar *header)
{
  if (self->datapacks_page != NULL)
    nuvashalauncher_content_page_detach_header (self->datapacks_page, header);
  if (self->back_button != NULL &&
      gtk_widget_is_ancestor (self->back_button, GTK_WIDGET (header)))
    adw_header_bar_remove (header, self->back_button);
}

void
nuvashalauncher_worlds_page_attach_header (NuvashaLauncherWorldsPage *self,
                                           AdwHeaderBar *header)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_WORLDS_PAGE (self));
  g_return_if_fail (ADW_IS_HEADER_BAR (header));

  if (self->header_bar == header)
    return;
  if (self->header_bar != NULL)
    nuvashalauncher_worlds_page_detach_header (self, self->header_bar);

  self->header_bar = header;
  if (self->datapacks_page != NULL)
    worlds_attach_datapacks_header (self, header);
  else
    worlds_attach_own_header (self, header);
}

void
nuvashalauncher_worlds_page_detach_header (NuvashaLauncherWorldsPage *self,
                                           AdwHeaderBar *header)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_WORLDS_PAGE (self));
  if (self->header_bar != header || header == NULL)
    return;

  self->header_bar = NULL;
  if (self->datapacks_page != NULL)
    worlds_detach_datapacks_header (self, header);
  else
    worlds_detach_own_header (self, header);
}
