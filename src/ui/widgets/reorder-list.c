/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "reorder-list.h"
#include "ui-feedback.h"
#include "util/i18n.h"

GtkListView *
nuvashalauncher_reorder_list_new (GtkFilterListModel *model,
                                  GtkWidget *page,
                                  GCallback setup,
                                  GCallback bind,
                                  GCallback unbind)
{
  GtkNoSelection *selection = gtk_no_selection_new (G_LIST_MODEL (g_object_ref (model)));
  GtkListItemFactory *factory = gtk_signal_list_item_factory_new ();
  g_signal_connect_object (factory, "setup", setup, page, 0);
  g_signal_connect_object (factory, "bind", bind, page, 0);
  g_signal_connect_object (factory, "unbind", unbind, page, 0);

  GtkWidget *list = gtk_list_view_new (GTK_SELECTION_MODEL (selection), factory);
  gtk_widget_add_css_class (list, "nuvashalauncher-virtual-list");
  gtk_widget_add_css_class (list, "nuvashalauncher-reorder-list");
  gtk_list_view_set_single_click_activate (GTK_LIST_VIEW (list), FALSE);
  return GTK_LIST_VIEW (list);
}

void
nuvashalauncher_reorder_row_attach_dnd (GtkWidget *card,
                                        GCallback prepare,
                                        GCallback drop,
                                        gpointer row)
{
  /* The page supplies the original index, even when a filter hides rows. */
  GtkDragSource *source = gtk_drag_source_new ();
  gtk_drag_source_set_actions (source, GDK_ACTION_MOVE);
  g_signal_connect (source, "prepare", prepare, row);
  g_signal_connect (source, "drag-begin", G_CALLBACK (nuvashalauncher_ui_set_drag_preview), NULL);
  gtk_widget_add_controller (card, GTK_EVENT_CONTROLLER (source));

  GtkDropTarget *target = gtk_drop_target_new (G_TYPE_UINT, GDK_ACTION_MOVE);
  g_signal_connect (target, "drop", drop, row);
  gtk_widget_add_controller (card, GTK_EVENT_CONTROLLER (target));
}

char *
nuvashalauncher_reorder_list_search_key (const char *name, const char *location)
{
  g_autofree char *text = g_strconcat (name != NULL ? name : "", " ",
                                       location != NULL ? location : "", NULL);
  return g_utf8_casefold (text, -1);
}

GtkSearchEntry *
nuvashalauncher_reorder_list_search_new (GtkWidget *page,
                                         GCallback changed,
                                         GCallback key_pressed)
{
  GtkSearchEntry *entry = GTK_SEARCH_ENTRY (g_object_ref_sink (gtk_search_entry_new ()));
  gtk_search_entry_set_placeholder_text (entry, _("Search"));
  gtk_widget_set_hexpand (GTK_WIDGET (entry), TRUE);
  gtk_widget_set_visible (GTK_WIDGET (entry), FALSE);
  g_signal_connect_object (entry, "changed", changed, page, 0);

  GtkEventController *keys = gtk_event_controller_key_new ();
  gtk_event_controller_set_propagation_phase (keys, GTK_PHASE_CAPTURE);
  g_signal_connect_object (keys, "key-pressed", key_pressed, page, 0);
  gtk_widget_add_controller (page, keys);
  return entry;
}

gboolean
nuvashalauncher_reorder_list_handle_key (GtkWidget *page,
                                         GtkSearchEntry *entry,
                                         AdwClamp *clamp,
                                         guint keyval,
                                         GdkModifierType state)
{
  if (keyval == GDK_KEY_f && (state & GDK_CONTROL_MASK))
    nuvashalauncher_ui_set_search_visible (page, entry, clamp, TRUE);
  else if (keyval == GDK_KEY_Escape && entry != NULL && gtk_widget_get_visible (GTK_WIDGET (entry)))
    nuvashalauncher_ui_set_search_visible (page, entry, clamp, FALSE);
  else
    return GDK_EVENT_PROPAGATE;
  return GDK_EVENT_STOP;
}
