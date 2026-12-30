/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* NuvashaLauncherInstancePage: settings, content, and logs for one instance.
 *
 * The settings page is where the instance itself is edited: every edit
 * Settings are persisted through NuvashaLauncherInstanceManager. Content pages share
 * one implementation with different content types. Logs shows this instance's
 * game output. File operations use asynchronous GIO calls. */

#include "config.h"
#include "instance-page-private.h"
#include "util/i18n.h"

#include "pages/content/content-page.h"
#include "download/downloads.h"
#include "widgets/version-row.h"
#include "java/java.h"
#include "widgets/java-row.h"
#include "launcher/launcher.h"
#include "widgets/loader-row.h"
#include "pages/logs-page.h"
#include "minecraft/minecraft-versions.h"
#include "modpack/modpack.h"
#include "pages/servers-page.h"
#include "widgets/ui-feedback.h"
#include "pages/worlds-page.h"
#include "util/task.h"

G_DEFINE_FINAL_TYPE (NuvashaLauncherInstancePage, nuvashalauncher_instance_page,
                     GTK_TYPE_BOX)

/* ---------------------------------------------------------- *
 * Helpers
 * ---------------------------------------------------------- */

char *
instance_string (NuvashaLauncherInstance *instance, const char *property)
{
  char *value = NULL;

  g_object_get (instance, property, &value, NULL);
  return value;
}

GtkWidget *
instance_page_dialog_parent (NuvashaLauncherInstancePage *self)
{
  GtkWidget *host;
  GApplication *app;

  if (gtk_widget_get_root (GTK_WIDGET (self)) != NULL)
    return GTK_WIDGET (self);
  host = g_object_get_data (G_OBJECT (self), "nuvashalauncher-host-widget");
  if (GTK_IS_WIDGET (host))
    return host;
  app = g_application_get_default ();
  if (GTK_IS_APPLICATION (app))
    {
      GtkWindow *win = gtk_application_get_active_window (GTK_APPLICATION (app));
      if (win != NULL)
        return GTK_WIDGET (win);
    }
  return GTK_WIDGET (self);
}

void
instance_page_show_error (NuvashaLauncherInstancePage *self, const GError *error)
{
  if (self == NULL || self->toast_overlay == NULL)
    return;

  nuvashalauncher_ui_error_toast (instance_page_dialog_parent (self),
                                  GTK_WIDGET (self->toast_overlay), error);
}

void
instance_page_show_toast (NuvashaLauncherInstancePage *self, const char *message)
{
  if (self == NULL || self->toast_overlay == NULL)
    return;

  nuvashalauncher_ui_show_toast (instance_page_dialog_parent (self),
                                 GTK_WIDGET (self->toast_overlay), message);
}

static GtkWidget *
settings_page_widget (GtkWidget *page)
{
  if (page == NULL)
    return NULL;

  if (ADW_IS_NAVIGATION_VIEW (page))
    {
      AdwNavigationPage *nav_page =
        adw_navigation_view_get_visible_page (ADW_NAVIGATION_VIEW (page));
      GtkWidget *child = nav_page != NULL ? adw_navigation_page_get_child (nav_page) : NULL;

      return nuvashalauncher_settings_page_has_search (child) ? child : NULL;
    }

  return nuvashalauncher_settings_page_has_search (page) ? page : NULL;
}

typedef struct
{
  gboolean (*is_search_visible) (GtkWidget *target);
  void     (*set_search_visible) (GtkWidget *target, gboolean visible);
  void     (*attach_header) (GtkWidget *target, AdwHeaderBar *header);
  void     (*detach_header) (GtkWidget *target, AdwHeaderBar *header);
} InstanceTabOps;

static gboolean
content_tab_is_search_visible (GtkWidget *w)
{
  return nuvashalauncher_content_page_is_installed_search_visible (NUVASHALAUNCHER_CONTENT_PAGE (w));
}

static void
content_tab_set_search_visible (GtkWidget *w, gboolean visible)
{
  nuvashalauncher_content_page_set_installed_search_visible (NUVASHALAUNCHER_CONTENT_PAGE (w), visible);
}

static void
content_tab_attach_header (GtkWidget *w, AdwHeaderBar *header)
{
  nuvashalauncher_content_page_attach_header (NUVASHALAUNCHER_CONTENT_PAGE (w), header);
}

static void
content_tab_detach_header (GtkWidget *w, AdwHeaderBar *header)
{
  nuvashalauncher_content_page_detach_header (NUVASHALAUNCHER_CONTENT_PAGE (w), header);
}

static gboolean
logs_tab_is_search_visible (GtkWidget *w)
{
  return nuvashalauncher_logs_page_is_search_visible (NUVASHALAUNCHER_LOGS_PAGE (w));
}

static void
logs_tab_set_search_visible (GtkWidget *w, gboolean visible)
{
  nuvashalauncher_logs_page_set_search_visible (NUVASHALAUNCHER_LOGS_PAGE (w), visible);
}

static void
logs_tab_attach_header (GtkWidget *w, AdwHeaderBar *header)
{
  nuvashalauncher_logs_page_attach_header (NUVASHALAUNCHER_LOGS_PAGE (w), header);
}

static void
logs_tab_detach_header (GtkWidget *w, AdwHeaderBar *header)
{
  nuvashalauncher_logs_page_detach_header (NUVASHALAUNCHER_LOGS_PAGE (w), header);
}

static gboolean
worlds_tab_is_search_visible (GtkWidget *w)
{
  return nuvashalauncher_worlds_page_is_search_visible (NUVASHALAUNCHER_WORLDS_PAGE (w));
}

static void
worlds_tab_set_search_visible (GtkWidget *w, gboolean visible)
{
  nuvashalauncher_worlds_page_set_search_visible (NUVASHALAUNCHER_WORLDS_PAGE (w), visible);
}

static void
worlds_tab_attach_header (GtkWidget *w, AdwHeaderBar *header)
{
  nuvashalauncher_worlds_page_attach_header (NUVASHALAUNCHER_WORLDS_PAGE (w), header);
}

static void
worlds_tab_detach_header (GtkWidget *w, AdwHeaderBar *header)
{
  nuvashalauncher_worlds_page_detach_header (NUVASHALAUNCHER_WORLDS_PAGE (w), header);
}

static gboolean
servers_tab_is_search_visible (GtkWidget *w)
{
  return nuvashalauncher_servers_page_is_search_visible (NUVASHALAUNCHER_SERVERS_PAGE (w));
}

static void
servers_tab_set_search_visible (GtkWidget *w, gboolean visible)
{
  nuvashalauncher_servers_page_set_search_visible (NUVASHALAUNCHER_SERVERS_PAGE (w), visible);
}

static void
servers_tab_attach_header (GtkWidget *w, AdwHeaderBar *header)
{
  nuvashalauncher_servers_page_attach_header (NUVASHALAUNCHER_SERVERS_PAGE (w), header);
}

static void
servers_tab_detach_header (GtkWidget *w, AdwHeaderBar *header)
{
  nuvashalauncher_servers_page_detach_header (NUVASHALAUNCHER_SERVERS_PAGE (w), header);
}

static const InstanceTabOps settings_tab_ops = {
  nuvashalauncher_settings_page_is_search_visible,
  nuvashalauncher_settings_page_set_search_visible,
  nuvashalauncher_settings_page_attach_header,
  nuvashalauncher_settings_page_detach_header,
};

static const InstanceTabOps content_tab_ops = {
  content_tab_is_search_visible,
  content_tab_set_search_visible,
  content_tab_attach_header,
  content_tab_detach_header,
};

static const InstanceTabOps logs_tab_ops = {
  logs_tab_is_search_visible,
  logs_tab_set_search_visible,
  logs_tab_attach_header,
  logs_tab_detach_header,
};

static const InstanceTabOps worlds_tab_ops = {
  worlds_tab_is_search_visible,
  worlds_tab_set_search_visible,
  worlds_tab_attach_header,
  worlds_tab_detach_header,
};

static const InstanceTabOps servers_tab_ops = {
  servers_tab_is_search_visible,
  servers_tab_set_search_visible,
  servers_tab_attach_header,
  servers_tab_detach_header,
};

static const InstanceTabOps *
instance_tab_resolve (GtkWidget *page, GtkWidget **out_target)
{
  GtkWidget *settings_widget = settings_page_widget (page);

  if (settings_widget != NULL)
    {
      if (out_target != NULL)
        *out_target = settings_widget;
      return &settings_tab_ops;
    }

  if (out_target != NULL)
    *out_target = page;

  if (page == NULL)
    return NULL;
  if (NUVASHALAUNCHER_IS_CONTENT_PAGE (page))
    return &content_tab_ops;
  if (NUVASHALAUNCHER_IS_LOGS_PAGE (page))
    return &logs_tab_ops;
  if (NUVASHALAUNCHER_IS_WORLDS_PAGE (page))
    return &worlds_tab_ops;
  if (NUVASHALAUNCHER_IS_SERVERS_PAGE (page))
    return &servers_tab_ops;
  return NULL;
}

static void
sync_sidebar_search_button (NuvashaLauncherInstancePage *self)
{
  GtkWidget *target = NULL;
  const InstanceTabOps *ops = instance_tab_resolve (self->attached_header_page, &target);

  if (self->sidebar_search_button == NULL)
    return;

  self->syncing_search_button = TRUE;
  if (ops != NULL)
    {
      gtk_widget_set_visible (GTK_WIDGET (self->sidebar_search_button), TRUE);
      gtk_toggle_button_set_active (self->sidebar_search_button,
                                    ops->is_search_visible (target));
    }
  else
    {
      gtk_widget_set_visible (GTK_WIDGET (self->sidebar_search_button), FALSE);
      gtk_toggle_button_set_active (self->sidebar_search_button, FALSE);
    }
  self->syncing_search_button = FALSE;
}

static void
set_page_search_visible (GtkWidget *page, gboolean visible)
{
  GtkWidget *target = NULL;
  const InstanceTabOps *ops = instance_tab_resolve (page, &target);

  if (ops != NULL)
    ops->set_search_visible (target, visible);
}

/* Search controls can move into the shared header. Handle shortcuts
 * above both the header and the content stack. */
static gboolean
on_page_search_key (GtkEventControllerKey *controller G_GNUC_UNUSED,
                    guint keyval,
                    guint keycode G_GNUC_UNUSED,
                    GdkModifierType state,
                    gpointer user_data)
{
  NuvashaLauncherInstancePage *self = user_data;
  GtkWidget *page = self->attached_header_page;
  GtkToggleButton *button = self->sidebar_search_button;

  if (page == NULL || !gtk_widget_get_mapped (page) || button == NULL ||
      !gtk_widget_get_visible (GTK_WIDGET (button)))
    return GDK_EVENT_PROPAGATE;

  if (keyval == GDK_KEY_f &&
      (state & gtk_accelerator_get_default_mod_mask ()) == GDK_CONTROL_MASK)
    set_page_search_visible (page, TRUE);
  else if (keyval == GDK_KEY_Escape && gtk_toggle_button_get_active (button))
    set_page_search_visible (page, FALSE);
  else
    return GDK_EVENT_PROPAGATE;

  return GDK_EVENT_STOP;
}

static void
on_sidebar_search_toggled (GtkToggleButton *button, gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);
  GtkWidget *page = self->attached_header_page;

  if (self->syncing_search_button || page == NULL)
    return;

  if (gtk_toggle_button_get_active (button) &&
      adw_overlay_split_view_get_collapsed (self->split_view))
    adw_overlay_split_view_set_show_sidebar (self->split_view, FALSE);
  set_page_search_visible (page, gtk_toggle_button_get_active (button));
}

static void
on_content_page_subview_changed (GObject *obj G_GNUC_UNUSED,
                                 GParamSpec *pspec G_GNUC_UNUSED,
                                 gpointer user_data)
{
  sync_sidebar_search_button (NUVASHALAUNCHER_INSTANCE_PAGE (user_data));
}

static void
on_content_header_title_widget_changed (GObject *obj,
                                        GParamSpec *pspec G_GNUC_UNUSED,
                                        gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);
  GtkWidget *title_widget = adw_header_bar_get_title_widget (ADW_HEADER_BAR (obj));

  if (title_widget != NULL)
    {
      g_signal_handlers_disconnect_by_data (title_widget, self);
      g_signal_connect_object (title_widget, "notify::visible",
                               G_CALLBACK (on_content_page_subview_changed), self, 0);
      if (ADW_IS_CLAMP (title_widget))
        g_signal_connect_object (title_widget, "notify::child",
                                 G_CALLBACK (on_content_page_subview_changed), self, 0);
    }

  sync_sidebar_search_button (self);
}

static void
detach_header_page (NuvashaLauncherInstancePage *self)
{
  GtkWidget *page = self->attached_header_page;

  if (page == NULL || self->content_header == NULL)
    {
      self->attached_header_page = NULL;
      return;
    }

  self->attached_header_page = NULL;
  set_page_search_visible (page, FALSE);
  GtkWidget *title_widget = adw_header_bar_get_title_widget (self->content_header);
  adw_header_bar_set_show_title (self->content_header, title_widget != NULL);
  if (title_widget != NULL)
    g_signal_handlers_disconnect_by_data (title_widget, self);

  GtkWidget *target = NULL;
  const InstanceTabOps *ops = instance_tab_resolve (page, &target);
  if (ops != NULL)
    ops->detach_header (target, self->content_header);
  adw_header_bar_set_title_widget (self->content_header, NULL);
}

static void
sync_compact_content_header (NuvashaLauncherInstancePage *self)
{
  if (self->split_view == NULL || self->attached_header_page == NULL)
    return;

  if (NUVASHALAUNCHER_IS_CONTENT_PAGE (self->attached_header_page))
    nuvashalauncher_content_page_set_compact_header (
      NUVASHALAUNCHER_CONTENT_PAGE (self->attached_header_page),
      adw_overlay_split_view_get_collapsed (self->split_view));
}

static void
on_split_view_collapsed_changed (GObject    *object G_GNUC_UNUSED,
                                 GParamSpec *pspec G_GNUC_UNUSED,
                                 gpointer    user_data)
{
  sync_compact_content_header (NUVASHALAUNCHER_INSTANCE_PAGE (user_data));
}

static void
sync_header_to_visible_page (NuvashaLauncherInstancePage *self)
{
  GtkWidget *child;

  if (self->stack == NULL || self->content_header == NULL)
    return;

  child = adw_view_stack_get_visible_child (self->stack);
  if (child == self->attached_header_page)
    {
      sync_sidebar_search_button (self);
      return;
    }

  detach_header_page (self);
  if (child == NULL)
    {
      sync_sidebar_search_button (self);
      return;
    }

  GtkWidget *target = NULL;
  const InstanceTabOps *ops = instance_tab_resolve (child, &target);
  if (ops != NULL)
    {
      ops->attach_header (target, self->content_header);
      self->attached_header_page = child;
      sync_compact_content_header (self);
    }

  GtkWidget *title_widget = adw_header_bar_get_title_widget (self->content_header);
  adw_header_bar_set_show_title (self->content_header, title_widget != NULL);
  if (title_widget != NULL)
    {
      g_signal_connect_object (title_widget, "notify::visible",
                               G_CALLBACK (on_content_page_subview_changed), self, 0);
      if (ADW_IS_CLAMP (title_widget))
        g_signal_connect_object (title_widget, "notify::child",
                                 G_CALLBACK (on_content_page_subview_changed), self, 0);
    }

  sync_sidebar_search_button (self);
}

static GtkWidget *
ensure_tab_created (NuvashaLauncherInstancePage *self, const char *name)
{
  GtkWidget *existing;
  GtkWidget *widget = NULL;
  const char *title = NULL;
  const char *icon = NULL;

  if (self->stack == NULL || name == NULL)
    return NULL;

  existing = adw_view_stack_get_child_by_name (ADW_VIEW_STACK (self->stack), name);
  if (existing != NULL)
    return existing;

  if (g_str_equal (name, "resource-packs"))
    {
      widget = GTK_WIDGET (nuvashalauncher_content_page_new (
        self->instance, NUVASHALAUNCHER_CONTENT_RESOURCE_PACK));
      title = _("Resource Packs");
      icon = "image-x-generic-symbolic";
    }
  else if (g_str_equal (name, "shader-packs"))
    {
      widget = GTK_WIDGET (nuvashalauncher_content_page_new (
        self->instance, NUVASHALAUNCHER_CONTENT_SHADER_PACK));
      title = _("Shader Packs");
      icon = "applications-graphics-symbolic";
    }
  else if (g_str_equal (name, "mods"))
    {
      widget = GTK_WIDGET (nuvashalauncher_content_page_new (
        self->instance, NUVASHALAUNCHER_CONTENT_MOD));
      title = _("Mods");
      icon = "package-x-generic-symbolic";
    }
  else if (g_str_equal (name, "worlds"))
    {
      widget = GTK_WIDGET (nuvashalauncher_worlds_page_new (self->instance, self->launcher));
      title = _("Worlds");
      icon = "web-browser-symbolic";
    }
  else if (g_str_equal (name, "servers"))
    {
      widget = GTK_WIDGET (nuvashalauncher_servers_page_new (self->instance, self->launcher));
      title = _("Servers");
      icon = "network-server-symbolic";
    }
  else if (g_str_equal (name, "logs"))
    {
      widget = GTK_WIDGET (nuvashalauncher_logs_page_new (self->launcher));
      title = _("Logs");
      icon = "utilities-terminal-symbolic";
    }
  else if (g_str_equal (name, "stats"))
    {
      widget = create_stats_page (self);
      title = _("Stats");
      icon = "power-profile-performance-symbolic";
    }

  if (widget != NULL)
    adw_view_stack_add_titled_with_icon (ADW_VIEW_STACK (self->stack),
                                         widget, name, title, icon);

  return widget;
}

static void
reset_tabs (NuvashaLauncherInstancePage *self,
            const char * const          *names,
            gsize                        n_names)
{
  g_autofree char *visible = NULL;

  if (self->stack == NULL)
    return;

  detach_header_page (self);

  visible = g_strdup (adw_view_stack_get_visible_child_name (
                        ADW_VIEW_STACK (self->stack)));

  for (gsize i = 0; i < n_names; i++)
    {
      GtkWidget *old = adw_view_stack_get_child_by_name (
        ADW_VIEW_STACK (self->stack), names[i]);

      if (old != NULL)
        adw_view_stack_remove (ADW_VIEW_STACK (self->stack), old);
    }

  if (visible != NULL)
    {
      ensure_tab_created (self, visible);
      adw_view_stack_set_visible_child_name (ADW_VIEW_STACK (self->stack),
                                             visible);
    }
  sync_header_to_visible_page (self);
}

/* The content pages read the loader and the Minecraft version of the
 * instance when they are built, so changing either of them drops any
 * created tabs so they rebuild lazily on next selection. */
void
rebuild_content_pages (NuvashaLauncherInstancePage *self)
{
  static const char * const names[] = { "resource-packs", "shader-packs", "mods" };

  reset_tabs (self, names, G_N_ELEMENTS (names));
}

void
invalidate_directory_dependent_tabs (NuvashaLauncherInstancePage *self)
{
  static const char * const names[] = {
    "resource-packs", "shader-packs", "mods", "worlds", "servers"
  };

  reset_tabs (self, names, G_N_ELEMENTS (names));
}

typedef struct {
  const char *name;
  const char *title;
  const char *icon;
  gboolean group_start; /* a line is drawn above, like Nautilus does */
} InstanceSidebarSection;

/* Settings, then the content, then the saves, then the logs; Stats is
 * pinned under the list. */
static const InstanceSidebarSection instance_sections[] = {
  { "settings", N_("Settings"), "emblem-system-symbolic", FALSE },
  { "resource-packs", N_("Resource Packs"), "image-x-generic-symbolic", TRUE },
  { "shader-packs", N_("Shader Packs"), "applications-graphics-symbolic", FALSE },
  { "mods", N_("Mods"), "package-x-generic-symbolic", FALSE },
  { "worlds", N_("Worlds"), "web-browser-symbolic", TRUE },
  { "servers", N_("Servers"), "network-server-symbolic", FALSE },
  { "logs", N_("Logs"), "utilities-terminal-symbolic", TRUE },
};

static const InstanceSidebarSection stats_section =
  { "stats", N_("Stats"), "power-profile-performance-symbolic", FALSE };

/* The line between two groups of rows. */
static void
sidebar_header_func (GtkListBoxRow *row, GtkListBoxRow *before G_GNUC_UNUSED,
                     gpointer user_data G_GNUC_UNUSED)
{
  if (GPOINTER_TO_INT (g_object_get_data (G_OBJECT (row),
                                          "nuvashalauncher-group-start")))
    {
      GtkWidget *separator = gtk_separator_new (GTK_ORIENTATION_HORIZONTAL);

      gtk_widget_set_margin_top (separator, 6);
      gtk_widget_set_margin_bottom (separator, 6);
      gtk_list_box_row_set_header (row, separator);
    }
  else
    gtk_list_box_row_set_header (row, NULL);
}

static void
sync_sidebar_to_page (NuvashaLauncherInstancePage *self, const char *name)
{
  if (self->sidebar_list == NULL || name == NULL)
    return;

  self->syncing_sidebar = TRUE;
  if (g_strcmp0 (name, stats_section.name) == 0 && self->stats_list != NULL)
    {
      gtk_list_box_unselect_all (self->sidebar_list);
      gtk_list_box_select_row (self->stats_list,
                               gtk_list_box_get_row_at_index (self->stats_list, 0));
    }
  else
    {
      if (self->stats_list != NULL)
        gtk_list_box_unselect_all (self->stats_list);
      for (int i = 0; ; i++)
        {
          GtkListBoxRow *row = gtk_list_box_get_row_at_index (self->sidebar_list, i);
          if (row == NULL)
            break;
          const char *row_name = g_object_get_data (G_OBJECT (row), "nuvashalauncher-page-name");
          if (g_strcmp0 (row_name, name) == 0)
            {
              gtk_list_box_select_row (self->sidebar_list, row);
              break;
            }
        }
    }
  self->syncing_sidebar = FALSE;
}

static void
on_sidebar_row_selected (GtkListBox    *box G_GNUC_UNUSED,
                         GtkListBoxRow *row,
                         gpointer       user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);

  if (row == NULL || self->syncing_sidebar || self->stack == NULL)
    return;

  const char *name = g_object_get_data (G_OBJECT (row), "nuvashalauncher-page-name");
  if (name == NULL)
    return;

  ensure_tab_created (self, name);
  adw_view_stack_set_visible_child_name (ADW_VIEW_STACK (self->stack), name);
  if (adw_overlay_split_view_get_collapsed (self->split_view))
    adw_overlay_split_view_set_show_sidebar (self->split_view, FALSE);
}

static void
on_sidebar_row_activated (GtkListBox *box G_GNUC_UNUSED,
                          GtkListBoxRow *row G_GNUC_UNUSED,
                          gpointer user_data)
{
  NuvashaLauncherInstancePage *self = user_data;
  if (adw_overlay_split_view_get_collapsed (self->split_view))
    adw_overlay_split_view_set_show_sidebar (self->split_view, FALSE);
}

static GtkWidget *
create_sidebar_row (const InstanceSidebarSection *section)
{
  GtkWidget *row = gtk_list_box_row_new ();
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  GtkWidget *icon = gtk_image_new_from_icon_name (section->icon);
  GtkWidget *label = gtk_label_new (_(section->title));

  gtk_widget_set_margin_top (box, 8);
  gtk_widget_set_margin_bottom (box, 8);
  gtk_widget_set_margin_start (box, 6);
  gtk_widget_set_margin_end (box, 6);
  gtk_label_set_xalign (GTK_LABEL (label), 0.0f);
  gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
  gtk_label_set_single_line_mode (GTK_LABEL (label), TRUE);
  gtk_label_set_max_width_chars (GTK_LABEL (label), 18);
  gtk_widget_set_hexpand (label, TRUE);
  gtk_widget_set_tooltip_text (row, _(section->title));
  gtk_box_append (GTK_BOX (box), icon);
  gtk_box_append (GTK_BOX (box), label);
  gtk_list_box_row_set_child (GTK_LIST_BOX_ROW (row), box);
  g_object_set_data (G_OBJECT (row), "nuvashalauncher-page-name",
                     (gpointer) section->name);
  g_object_set_data (G_OBJECT (row), "nuvashalauncher-group-start",
                     GINT_TO_POINTER (section->group_start));
  return row;
}

static void
on_content_tab_switched (GObject *stack, GParamSpec *pspec G_GNUC_UNUSED,
                         gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);
  const char *name = adw_view_stack_get_visible_child_name (
    ADW_VIEW_STACK (stack));
  GtkWidget *child = adw_view_stack_get_child_by_name (
    ADW_VIEW_STACK (stack), name);

  sync_sidebar_to_page (self, name);
  sync_header_to_visible_page (self);
  if (child != NULL && NUVASHALAUNCHER_IS_CONTENT_PAGE (child))
    nuvashalauncher_content_page_reset_for_tab_switch (NUVASHALAUNCHER_CONTENT_PAGE (child));
}

static void
toggle_sidebar (GtkWidget *widget, const char *action_name G_GNUC_UNUSED,
                GVariant *parameter G_GNUC_UNUSED)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (widget);
  if (adw_overlay_split_view_get_collapsed (self->split_view))
    adw_overlay_split_view_set_show_sidebar (
      self->split_view, !adw_overlay_split_view_get_show_sidebar (self->split_view));
}

void
nuvashalauncher_instance_page_add_breakpoint (NuvashaLauncherInstancePage *self,
                                             AdwDialog *dialog)
{
  AdwBreakpoint *compact = adw_breakpoint_new (
    adw_breakpoint_condition_new_length (ADW_BREAKPOINT_CONDITION_MAX_WIDTH,
                                         599, ADW_LENGTH_UNIT_PX));

  adw_breakpoint_add_setters (compact,
                              G_OBJECT (self->split_view), "collapsed", TRUE,
                              self->show_sidebar_button, "visible", TRUE,
                              self->hide_sidebar_button, "visible", TRUE,
                              NULL);
  gtk_widget_set_size_request (GTK_WIDGET (dialog), 320, 120);
  adw_dialog_add_breakpoint (dialog, compact);
}

/* Settings-page implementation lives in nuvashalauncher-instance-page-settings.c. */

/* The Directory row follows the launch: a running game makes both of its
   buttons insensitive, and stopping it makes them answer again. The
   loader cannot be changed under a running game either, so both of its
   rows follow the same state. */
static void
on_page_launcher_state (NuvashaLauncher *launcher G_GNUC_UNUSED,
                        NuvashaLauncherLaunchState state, const char *detail G_GNUC_UNUSED,
                        gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);

  update_directory_row (self);

  if (self->loader_row != NULL)
    nuvashalauncher_loader_row_set_blocked (
      self->loader_row,
      nuvashalauncher_launch_state_is_busy (state));
}

NuvashaLauncherInstancePage *
nuvashalauncher_instance_page_new (NuvashaLauncherInstanceManager *manager, NuvashaLauncherInstance *instance,
                       NuvashaLauncherSettings *settings, NuvashaLauncher *launcher)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (manager), NULL);
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE (instance), NULL);
  g_return_val_if_fail (NUVASHALAUNCHER_IS_SETTINGS (settings), NULL);
  g_return_val_if_fail (NUVASHALAUNCHER_IS_LAUNCHER (launcher), NULL);

  NuvashaLauncherInstancePage *self = g_object_new (NUVASHALAUNCHER_TYPE_INSTANCE_PAGE, NULL);
  AdwNavigationView *settings_navigation;
  AdwNavigationPage *settings_page;
  g_autofree char *name = instance_string (instance, "name");

  self->manager = g_object_ref (manager);
  self->instance = g_object_ref (instance);
  self->settings = g_object_ref (settings);
  self->launcher = g_object_ref (launcher);
  g_object_bind_property (instance, "name",
                          adw_navigation_view_get_visible_page (self->navigation), "title",
                          G_BINDING_SYNC_CREATE);
  settings_navigation = ADW_NAVIGATION_VIEW (adw_navigation_view_new ());
  {
    g_autoptr (GtkWidget) settings_content = create_settings_page (self);
    settings_page = adw_navigation_page_new (settings_content, _("Settings"));
  }
  adw_navigation_view_add (settings_navigation, settings_page);

  /* The Directory row cannot move files out from under a running game, so
     it follows the state of the launch the page shares with the row. */
  g_signal_connect_object (launcher, "state",
                           G_CALLBACK (on_page_launcher_state), self, 0);

  adw_view_stack_add_titled_with_icon (ADW_VIEW_STACK (self->stack),
                                       GTK_WIDGET (settings_navigation),
                                       "settings", _("Settings"),
                                       "emblem-system-symbolic");

  /* Keep the stack up-to-date when content/tabs are built lazily on selection. */
  g_signal_connect_object (self->stack, "notify::visible-child",
                           G_CALLBACK (on_content_tab_switched), self, 0);

  for (guint i = 0; i < G_N_ELEMENTS (instance_sections); i++)
    gtk_list_box_append (self->sidebar_list, create_sidebar_row (&instance_sections[i]));
  g_signal_connect_object (self->sidebar_list, "row-selected",
                           G_CALLBACK (on_sidebar_row_selected), self, 0);
  g_signal_connect_object (self->sidebar_list, "row-activated",
                           G_CALLBACK (on_sidebar_row_activated), self, 0);
  gtk_list_box_set_header_func (self->sidebar_list, sidebar_header_func, NULL, NULL);

  gtk_list_box_append (self->stats_list, create_sidebar_row (&stats_section));
  g_signal_connect_object (self->stats_list, "row-selected",
                           G_CALLBACK (on_sidebar_row_selected), self, 0);
  g_signal_connect_object (self->stats_list, "row-activated",
                           G_CALLBACK (on_sidebar_row_activated), self, 0);

  nuvashalauncher_ui_prepare_icon_button (GTK_WIDGET (self->sidebar_search_button), _("Search"));
  g_signal_connect_object (self->sidebar_search_button, "toggled",
                           G_CALLBACK (on_sidebar_search_toggled), self, 0);

  g_signal_connect_object (self->content_header, "notify::title-widget",
                           G_CALLBACK (on_content_header_title_widget_changed), self, 0);

  GtkEventController *keys = gtk_event_controller_key_new ();
  gtk_event_controller_set_propagation_phase (keys, GTK_PHASE_CAPTURE);
  g_signal_connect_object (keys, "key-pressed", G_CALLBACK (on_page_search_key), self, 0);
  gtk_widget_add_controller (GTK_WIDGET (self), keys);

  sync_sidebar_to_page (self, "settings");
  sync_header_to_visible_page (self);

  gtk_accessible_update_property (GTK_ACCESSIBLE (self),
                                  GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);

  return self;
}

void
nuvashalauncher_instance_page_show_page (NuvashaLauncherInstancePage *self,
                                         const char                  *page_name)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_INSTANCE_PAGE (self));
  g_return_if_fail (page_name != NULL && *page_name != '\0');

  if (self->stack != NULL)
    {
      adw_navigation_view_pop_to_tag (self->navigation, "instance");
      ensure_tab_created (self, page_name);
      adw_view_stack_set_visible_child_name (ADW_VIEW_STACK (self->stack), page_name);
    }
}

static void
nuvashalauncher_instance_page_dispose (GObject *object)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (object);

  /* The widget tree may be freed while the page object is kept alive
   * by a running operation: never touch it afterwards. The manager and
   * the instance stay, so those operations can still finish. */
  detach_header_page (self);
  self->toast_overlay = NULL;
  self->icon_row = NULL;
  self->icon_path_label = NULL;
  self->stack = NULL;
  self->split_view = NULL;
  self->show_sidebar_button = NULL;
  self->hide_sidebar_button = NULL;
  self->content_header = NULL;
  self->sidebar_search_button = NULL;
  self->sidebar_list = NULL;
  self->stats_list = NULL;
  self->java_row = NULL;
  self->min_memory_adjustment = NULL;
  self->permgen_row = NULL;
  self->account_row = NULL;
  self->minecraft_version_row = NULL;
  self->directory_row = NULL;
  self->directory_change = NULL;
  self->directory_path_label = NULL;
  self->directory_spinner = NULL;

  if (self->scope != NULL)
    {
      nuvashalauncher_task_scope_cancel (self->scope);
      nuvashalauncher_task_scope_unref (self->scope);
      self->scope = NULL;
    }

  /* The Java warning's manifest read is this page's: it stops with it. */
  self->versions_generation++;
  if (self->versions_operation != NULL)
    {
      nuvashalauncher_task_scope_cancel (self->versions_operation);
      nuvashalauncher_task_scope_unref (self->versions_operation);
      self->versions_operation = NULL;
    }

  if (self->export_download != NULL)
    {
      g_object_remove_weak_pointer (G_OBJECT (self->export_download),
                                    (gpointer *) &self->export_download);
      nuvashalauncher_download_finish (self->export_download);
      self->export_download = NULL;
    }

  if (self->export_operation != NULL)
    {
      nuvashalauncher_task_scope_cancel (self->export_operation);
      nuvashalauncher_task_scope_unref (self->export_operation);
      self->export_operation = NULL;
    }

  gtk_widget_dispose_template (GTK_WIDGET (self), NUVASHALAUNCHER_TYPE_INSTANCE_PAGE);

  /* The loader rows are the page's. Their handlers go with them, so the
   * rows the widget tree may still hold cannot call back into a page
   * that is on its way out. */
  g_clear_object (&self->loader_row);

  g_clear_object (&self->manager);
  g_clear_object (&self->instance);
  g_clear_object (&self->settings);
  g_clear_object (&self->launcher);

  G_OBJECT_CLASS (nuvashalauncher_instance_page_parent_class)->dispose (object);
}

static void
nuvashalauncher_instance_page_finalize (GObject *object)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (object);

  g_clear_pointer (&self->patch_child_rows, g_ptr_array_unref);
  g_free (self->loader_version);
  g_free (self->export_name);
  g_free (self->export_summary);
  g_free (self->export_version);

  G_OBJECT_CLASS (nuvashalauncher_instance_page_parent_class)->finalize (object);
}

static void
choose_loader (GtkWidget *widget,
               const char *action_name G_GNUC_UNUSED,
               GVariant *parameter G_GNUC_UNUSED)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (widget);
  GtkWidget *settings = adw_view_stack_get_child_by_name (self->stack, "settings");

  nuvashalauncher_settings_page_set_search_visible (settings_page_widget (settings), FALSE);
  adw_view_stack_set_visible_child (self->stack, settings);
  if (adw_overlay_split_view_get_collapsed (self->split_view))
    adw_overlay_split_view_set_show_sidebar (self->split_view, FALSE);
  gtk_widget_grab_focus (GTK_WIDGET (nuvashalauncher_loader_row_get_loader_row (self->loader_row)));
}

static void
nuvashalauncher_instance_page_class_init (NuvashaLauncherInstancePageClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  object_class->dispose = nuvashalauncher_instance_page_dispose;
  object_class->finalize = nuvashalauncher_instance_page_finalize;

  gtk_widget_class_set_template_from_resource (
    widget_class, NUVASHALAUNCHER_RESOURCE_PATH "/ui/instance-page.ui");
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherInstancePage, navigation);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherInstancePage, split_view);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherInstancePage, show_sidebar_button);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherInstancePage, hide_sidebar_button);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherInstancePage, sidebar_search_button);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherInstancePage, sidebar_list);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherInstancePage, stats_list);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherInstancePage, content_header);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherInstancePage, toast_overlay);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherInstancePage, stack);

  gtk_widget_class_install_action (widget_class, "instance.toggle-sidebar",
                                   NULL, toggle_sidebar);
  gtk_widget_class_install_action (widget_class, "instance.choose-loader",
                                   NULL, choose_loader);
}

static void
nuvashalauncher_instance_page_init (NuvashaLauncherInstancePage *self)
{
  self->scope = nuvashalauncher_task_scope_new (NULL, NULL, NULL, NULL);
  gtk_widget_init_template (GTK_WIDGET (self));
  g_signal_connect_object (self->split_view, "notify::collapsed",
                           G_CALLBACK (on_split_view_collapsed_changed), self, 0);
}

GtkListBoxRow *
nuvashalauncher_instance_page_get_selected_sidebar_row (NuvashaLauncherInstancePage *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE_PAGE (self), NULL);

  if (self->sidebar_list == NULL)
    return NULL;

  return gtk_list_box_get_selected_row (self->sidebar_list);
}
