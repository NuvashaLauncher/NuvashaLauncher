/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "config.h"
#include "download-modpack-dialog-private.h"

#include "util/i18n.h"

G_DEFINE_FINAL_TYPE (NuvashaLauncherDownloadModpackDialog, nuvashalauncher_download_modpack_dialog,
                     ADW_TYPE_DIALOG)

static void
stop_browsing (NuvashaLauncherDownloadModpackDialog *self)
{
  self->closed = TRUE;
  g_clear_handle_id (&self->debounce, g_source_remove);
  g_cancellable_cancel (self->search);
  if (self->version_catalog != NULL)
    nuvashalauncher_task_scope_cancel (self->version_catalog);
  if (self->categories_op != NULL)
    nuvashalauncher_task_scope_cancel (self->categories_op);
}

static void
dialog_dispose (GObject *object)
{
  NuvashaLauncherDownloadModpackDialog *self = NUVASHALAUNCHER_DOWNLOAD_MODPACK_DIALOG (object);

  stop_browsing (self);
  g_clear_object (&self->manager);
  g_clear_object (&self->search);
  g_clear_object (&self->results_status);
  g_clear_object (&self->error_status);
  g_clear_pointer (&self->version_catalog, nuvashalauncher_task_scope_unref);
  g_clear_pointer (&self->categories_op, nuvashalauncher_task_scope_unref);
  g_clear_pointer (&self->selected_projects, g_hash_table_unref);
  g_clear_object (&self->results_store);
  g_clear_pointer (&self->seen_ids, g_hash_table_unref);
  g_clear_pointer (&self->filter_versions, g_ptr_array_unref);
  g_clear_pointer (&self->filter_loaders, g_ptr_array_unref);
  g_clear_pointer (&self->filter_categories, g_ptr_array_unref);
  g_clear_pointer (&self->sort, g_free);

  gtk_widget_dispose_template (GTK_WIDGET (self), NUVASHALAUNCHER_TYPE_DOWNLOAD_MODPACK_DIALOG);

  G_OBJECT_CLASS (nuvashalauncher_download_modpack_dialog_parent_class)->dispose (object);
}

static void
nuvashalauncher_download_modpack_dialog_class_init (NuvashaLauncherDownloadModpackDialogClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  gtk_widget_class_set_template_from_resource (widget_class,
      NUVASHALAUNCHER_RESOURCE_PATH "/ui/modpack-dialog.ui");
  gtk_widget_class_bind_template_child (widget_class,
                                        NuvashaLauncherDownloadModpackDialog, nav);

  object_class->dispose = dialog_dispose;
}

static void
nuvashalauncher_download_modpack_dialog_init (NuvashaLauncherDownloadModpackDialog *self)
{
  gtk_widget_init_template (GTK_WIDGET (self));
  self->seen_ids = g_hash_table_new_full (g_str_hash, g_str_equal, g_free,
                                          NULL);

  g_signal_connect_object (self, "closed", G_CALLBACK (stop_browsing), self, G_CONNECT_SWAPPED);
}

NuvashaLauncherDownloadModpackDialog *
nuvashalauncher_download_modpack_dialog_new (NuvashaLauncherInstanceManager *manager)
{
  NuvashaLauncherDownloadModpackDialog *self =
    g_object_new (NUVASHALAUNCHER_TYPE_DOWNLOAD_MODPACK_DIALOG, NULL);

  self->manager = g_object_ref (manager);
  build_browse_page (self);

  return self;
}

void
push_failure (NuvashaLauncherDownloadModpackDialog *self, const GError *error)
{
  if (nuvashalauncher_error_is_cancelled (error))
    return;

  g_autoptr (GtkBuilder) builder = gtk_builder_new_from_resource (
    NUVASHALAUNCHER_RESOURCE_PATH "/ui/modpack-error.ui");
  GtkWidget *page = GTK_WIDGET (gtk_builder_get_object (builder, "page"));
  AdwStatusPage *status = ADW_STATUS_PAGE (
    gtk_builder_get_object (builder, "status"));
  GtkButton *back_btn = GTK_BUTTON (gtk_builder_get_object (builder, "back-button"));

  nuvashalauncher_ui_prepare_dialog_content (page);
  g_autofree char *escaped = g_markup_escape_text (nuvashalauncher_error_message (error), -1);
  adw_status_page_set_title (status, _("Could not load versions. Try again."));
  adw_status_page_set_description (status, escaped);
  g_signal_connect_object (back_btn, "clicked", G_CALLBACK (adw_navigation_view_pop),
                           self->nav, G_CONNECT_SWAPPED);
  adw_navigation_view_push (self->nav, ADW_NAVIGATION_PAGE (page));
}
