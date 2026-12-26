/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "config.h"
#include "download-row.h"
#include "ui-feedback.h"
#include "util/i18n.h"

struct _NuvashaLauncherDownloadRow
{
  GtkBox parent_instance;

  GtkLabel *title;
  GtkLabel *phase;
  GtkLabel *count;
  GtkProgressBar *bar;
  GtkButton *cancel;
};

G_DEFINE_FINAL_TYPE (NuvashaLauncherDownloadRow, nuvashalauncher_download_row, GTK_TYPE_BOX)

static void
nuvashalauncher_download_row_dispose (GObject *object)
{
  gtk_widget_dispose_template (GTK_WIDGET (object), NUVASHALAUNCHER_TYPE_DOWNLOAD_ROW);
  G_OBJECT_CLASS (nuvashalauncher_download_row_parent_class)->dispose (object);
}

static void
nuvashalauncher_download_row_class_init (NuvashaLauncherDownloadRowClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  object_class->dispose = nuvashalauncher_download_row_dispose;

  gtk_widget_class_set_template_from_resource (
    widget_class, NUVASHALAUNCHER_RESOURCE_PATH "/ui/download-row.ui");
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherDownloadRow, title);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherDownloadRow, phase);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherDownloadRow, count);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherDownloadRow, bar);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherDownloadRow, cancel);
}

static void
nuvashalauncher_download_row_init (NuvashaLauncherDownloadRow *self)
{
  gtk_widget_init_template (GTK_WIDGET (self));
  nuvashalauncher_ui_prepare_icon_button (GTK_WIDGET (self->cancel), _("Cancel"));
}

NuvashaLauncherDownloadRow *
nuvashalauncher_download_row_new (void)
{
  return g_object_new (NUVASHALAUNCHER_TYPE_DOWNLOAD_ROW, NULL);
}

GtkLabel *
nuvashalauncher_download_row_get_title (NuvashaLauncherDownloadRow *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_DOWNLOAD_ROW (self), NULL);
  return self->title;
}

GtkLabel *
nuvashalauncher_download_row_get_phase (NuvashaLauncherDownloadRow *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_DOWNLOAD_ROW (self), NULL);
  return self->phase;
}

GtkLabel *
nuvashalauncher_download_row_get_count (NuvashaLauncherDownloadRow *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_DOWNLOAD_ROW (self), NULL);
  return self->count;
}

GtkProgressBar *
nuvashalauncher_download_row_get_bar (NuvashaLauncherDownloadRow *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_DOWNLOAD_ROW (self), NULL);
  return self->bar;
}

GtkButton *
nuvashalauncher_download_row_get_cancel (NuvashaLauncherDownloadRow *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_DOWNLOAD_ROW (self), NULL);
  return self->cancel;
}
