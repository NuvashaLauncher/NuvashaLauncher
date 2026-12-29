/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */
#include "config.h"
#include "filter-entry.h"
#include <glib/gi18n.h>

struct _NuvashaLauncherFilterEntry
{
  GtkBox parent_instance;
  GtkEntry *entry;
  GtkMenuButton *menu;
};

G_DEFINE_FINAL_TYPE (NuvashaLauncherFilterEntry, nuvashalauncher_filter_entry, GTK_TYPE_BOX)

static void
update_clear_icon (GtkEditable *editable, gpointer user_data G_GNUC_UNUSED)
{
  GtkEntry *entry = GTK_ENTRY (editable);
  gboolean has_text = *gtk_editable_get_text (editable) != '\0';

  gtk_entry_set_icon_from_icon_name (entry, GTK_ENTRY_ICON_SECONDARY,
                                     has_text ? "edit-clear-symbolic" : NULL);
  if (has_text)
    gtk_entry_set_icon_tooltip_text (entry, GTK_ENTRY_ICON_SECONDARY, _("Clear"));
}

static void
on_icon_pressed (GtkEntry *entry, GtkEntryIconPosition position,
                 gpointer user_data G_GNUC_UNUSED)
{
  if (position == GTK_ENTRY_ICON_SECONDARY)
    {
      gtk_editable_set_text (GTK_EDITABLE (entry), "");
      gtk_widget_grab_focus (GTK_WIDGET (entry));
    }
}

static gboolean
on_key_pressed (GtkEventControllerKey *controller G_GNUC_UNUSED,
                guint keyval, guint keycode G_GNUC_UNUSED,
                GdkModifierType state, gpointer user_data)
{
  NuvashaLauncherFilterEntry *self = user_data;

  if (keyval == GDK_KEY_F4 ||
      (keyval == GDK_KEY_Down && (state & GDK_ALT_MASK) != 0))
    gtk_menu_button_popup (self->menu);
  else if (keyval == GDK_KEY_Escape)
    {
      const char *text = gtk_editable_get_text (GTK_EDITABLE (self->entry));
      if (text == NULL || *text == '\0')
        return GDK_EVENT_PROPAGATE;
      gtk_editable_set_text (GTK_EDITABLE (self->entry), "");
    }
  else
    return GDK_EVENT_PROPAGATE;

  return GDK_EVENT_STOP;
}

static void
nuvashalauncher_filter_entry_dispose (GObject *object)
{
  gtk_widget_dispose_template (GTK_WIDGET (object), NUVASHALAUNCHER_TYPE_FILTER_ENTRY);
  G_OBJECT_CLASS (nuvashalauncher_filter_entry_parent_class)->dispose (object);
}

static void
nuvashalauncher_filter_entry_class_init (NuvashaLauncherFilterEntryClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  object_class->dispose = nuvashalauncher_filter_entry_dispose;
  gtk_widget_class_set_template_from_resource (
    widget_class, NUVASHALAUNCHER_RESOURCE_PATH "/ui/filter-entry.ui");
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherFilterEntry, entry);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherFilterEntry, menu);
}

static void
nuvashalauncher_filter_entry_init (NuvashaLauncherFilterEntry *self)
{
  GtkEventController *keys = gtk_event_controller_key_new ();

  gtk_widget_init_template (GTK_WIDGET (self));
  g_signal_connect_object (self->entry, "changed", G_CALLBACK (update_clear_icon), self, 0);
  g_signal_connect_object (self->entry, "icon-press", G_CALLBACK (on_icon_pressed), self, 0);
  g_signal_connect_object (keys, "key-pressed", G_CALLBACK (on_key_pressed), self, 0);
  gtk_widget_add_controller (GTK_WIDGET (self->entry), keys);
}

GtkEntry *
nuvashalauncher_filter_entry_get_entry (NuvashaLauncherFilterEntry *self)
{
  return self->entry;
}

void
nuvashalauncher_filter_entry_set_popover (NuvashaLauncherFilterEntry *self,
                                         GtkPopover *popover,
                                         const char *label)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_FILTER_ENTRY (self));
  g_return_if_fail (GTK_IS_POPOVER (popover));

  gtk_menu_button_set_popover (self->menu, GTK_WIDGET (popover));
  gtk_widget_set_tooltip_text (GTK_WIDGET (self->menu), NULL);
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->menu),
                                  GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
}

void
nuvashalauncher_filter_entry_set_icon_name (NuvashaLauncherFilterEntry *self,
                                            const char *icon_name)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_FILTER_ENTRY (self));
  g_return_if_fail (icon_name != NULL && *icon_name != '\0');

  gtk_menu_button_set_child (self->menu, gtk_image_new_from_icon_name (icon_name));
}
