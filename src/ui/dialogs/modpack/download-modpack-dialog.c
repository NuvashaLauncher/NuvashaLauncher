/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* NuvashaLauncherDownloadModpackDialog: browse Modrinth and install a modpack.
 *
 * The browser is a split view: the list of packs on the left, the pack
 * that is opened on the right, and the list alone until one is. The
 * pages for installation, errors, and optional files cover the dialog.
 * Minecraft and loader versions come from the pack metadata. */

#include "download-modpack-dialog-private.h"
#include "content/content-format.h"

#include "dialogs/dialogs.h"
#include "download/downloads.h"
#include "download/download.h"
#include "widgets/ui-feedback.h"
#include "util/i18n.h"
#include "widgets/icons.h"
#include "modpack/modpack.h"
#include "modrinth/modrinth.h"
#include "util/task.h"

#include <glib/gstdio.h>
#include <errno.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>

G_DEFINE_FINAL_TYPE (NuvashaLauncherDownloadModpackDialog, nuvashalauncher_download_modpack_dialog,
                     ADW_TYPE_DIALOG)

static void build_import_page (NuvashaLauncherDownloadModpackDialog *self);

/* Store a weak pointer to @widget in @field. */
void
details_watch (gpointer field, GtkWidget *widget)
{
  GtkWidget **target = field;

  if (*target != NULL)
    g_object_remove_weak_pointer (G_OBJECT (*target), field);

  *target = widget;

  if (widget != NULL)
    g_object_add_weak_pointer (G_OBJECT (widget), field);
}

/* Clear weak widget pointers before rebuilding the dialog. */
static void
dialog_forget_widgets (NuvashaLauncherDownloadModpackDialog *self)
{
  self->filter_version_dropdown = NULL;
  self->filter_version_model = NULL;

  details_watch (&self->name_entry, NULL);
}

static void
dialog_dispose (GObject *object)
{
  NuvashaLauncherDownloadModpackDialog *self = NUVASHALAUNCHER_DOWNLOAD_MODPACK_DIALOG (object);

  if (self->search != NULL)
    g_cancellable_cancel (self->search);

  if (self->fetch != NULL)
    g_cancellable_cancel (self->fetch);

  if (self->version_catalog != NULL)
    nuvashalauncher_task_scope_cancel (self->version_catalog);

  if (self->import_idle != 0)
    {
      g_source_remove (self->import_idle);
      self->import_idle = 0;
    }

  if (self->scope != NULL)
    {
      nuvashalauncher_task_scope_cancel (self->scope);
      /* The scope is also a GTask. Complete it after cancellation so a
       * local import does not leave an unreturned task behind when the
       * dialog is disposed. */
      nuvashalauncher_task_scope_return_error_if_cancelled (self->scope);
    }

  dialog_forget_widgets (self);

  /* The pack download is the manager's; only the weak pointer home is
     ours to give back before the field goes away. */
  if (self->pack_download != NULL)
    g_object_remove_weak_pointer (G_OBJECT (self->pack_download),
                                  (gpointer *) &self->pack_download);

  g_clear_object (&self->manager);
  g_clear_object (&self->search);
  g_clear_object (&self->fetch);
  g_clear_object (&self->results_status);
  g_clear_object (&self->error_status);
  nuvashalauncher_task_scope_unref (self->version_catalog);
  self->version_catalog = NULL;
  nuvashalauncher_task_scope_unref (self->scope);
  self->scope = NULL;
  g_clear_pointer (&self->project, nuvashalauncher_modrinth_project_free);
  g_clear_pointer (&self->version, nuvashalauncher_modrinth_version_free);
  g_clear_pointer (&self->modpack, nuvashalauncher_modpack_free);
  g_clear_object (&self->results_store);
  g_clear_pointer (&self->hits, g_ptr_array_unref);
  g_clear_pointer (&self->opt_switch_rows, g_ptr_array_unref);
  g_clear_pointer (&self->opt_files, g_ptr_array_unref);
  g_clear_pointer (&self->seen_ids, g_hash_table_unref);
  g_clear_pointer (&self->filter_versions, g_ptr_array_unref);
  g_clear_pointer (&self->filter_loaders, g_ptr_array_unref);
  g_clear_pointer (&self->filter_categories, g_ptr_array_unref);
  if (self->categories_op != NULL)
    {
      nuvashalauncher_task_scope_cancel (self->categories_op);
      g_clear_pointer (&self->categories_op, nuvashalauncher_task_scope_unref);
    }
  g_clear_pointer (&self->sort, g_free);

  gtk_widget_dispose_template (GTK_WIDGET (self), NUVASHALAUNCHER_TYPE_DOWNLOAD_MODPACK_DIALOG);

  G_OBJECT_CLASS (nuvashalauncher_download_modpack_dialog_parent_class)->dispose (object);
}

static void
dialog_finalize (GObject *object)
{
  NuvashaLauncherDownloadModpackDialog *self =
    NUVASHALAUNCHER_DOWNLOAD_MODPACK_DIALOG (object);

  remove_pack_file (self);
  g_clear_pointer (&self->pack_path, g_free);
  g_clear_pointer (&self->directory, g_free);
  g_clear_pointer (&self->instance_name, g_free);
  g_clear_pointer (&self->icon_path, g_free);
  g_clear_pointer (&self->icon_url, g_free);
  g_clear_pointer (&self->selected_projects, g_hash_table_unref);

  G_OBJECT_CLASS (nuvashalauncher_download_modpack_dialog_parent_class)->finalize (object);
}

static void
nuvashalauncher_download_modpack_dialog_class_init (NuvashaLauncherDownloadModpackDialogClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  gtk_widget_class_set_template_from_resource (widget_class,
      "/io/github/nuvashalauncher/nuvashalauncher/ui/modpack-dialog.ui");
  gtk_widget_class_bind_template_child (widget_class,
                                        NuvashaLauncherDownloadModpackDialog, nav);

  object_class->dispose = dialog_dispose;
  object_class->finalize = dialog_finalize;
}

static void
on_dialog_closed (AdwDialog *dialog G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherDownloadModpackDialog *self = NUVASHALAUNCHER_DOWNLOAD_MODPACK_DIALOG (user_data);
  if (self->import_idle != 0)
    nuvashalauncher_task_scope_remove_source (self->scope, self->import_idle);
  self->import_idle = 0;
  self->closed = TRUE;

  if (self->search != NULL)
    g_cancellable_cancel (self->search);
  if (!self->imported && self->fetch != NULL)
    g_cancellable_cancel (self->fetch);
  if (self->version_catalog != NULL)
    nuvashalauncher_task_scope_cancel (self->version_catalog);

  /* Closing does not stop the pack download: it is the manager's, it
     shows in the header, and the install that follows it runs without
     the dialog. Only the optional-files choice, which needs the dialog,
     is skipped for a pack that arrives after it is gone. */
}

static void
nuvashalauncher_download_modpack_dialog_init (NuvashaLauncherDownloadModpackDialog *self)
{
  gtk_widget_init_template (GTK_WIDGET (self));
  self->search = g_cancellable_new ();
  self->fetch = g_cancellable_new ();
  self->scope = nuvashalauncher_task_scope_new (NULL, self->search, NULL, NULL);
  self->results_list_view = NULL;
  self->hits = NULL;
  self->seen_ids = g_hash_table_new_full (g_str_hash, g_str_equal, g_free,
                                          NULL);

  g_signal_connect_object (self, "closed", G_CALLBACK (on_dialog_closed), self, 0);

  nuvashalauncher_dialog_set_standard_size (ADW_DIALOG (self));
}

NuvashaLauncherDownloadModpackDialog *
nuvashalauncher_download_modpack_dialog_new (NuvashaLauncherInstanceManager *manager)
{
  NuvashaLauncherDownloadModpackDialog *self =
    g_object_new (NUVASHALAUNCHER_TYPE_DOWNLOAD_MODPACK_DIALOG, NULL);

  self->manager = g_object_ref (manager);
  build_browse_page (self, TRUE);

  return self;
}

static void
build_import_page (NuvashaLauncherDownloadModpackDialog *self)
{
  g_autoptr (GtkBuilder) builder = gtk_builder_new_from_resource (
    "/io/github/nuvashalauncher/nuvashalauncher/ui/modpack-import.ui");
  AdwNavigationPage *page = ADW_NAVIGATION_PAGE (
    g_object_ref (gtk_builder_get_object (builder, "page")));

  adw_navigation_view_add (ADW_NAVIGATION_VIEW (self->nav), page);
  g_object_unref (page);
}

static gboolean
start_import_idle (gpointer user_data)
{
  NuvashaLauncherDownloadModpackDialog *self = NUVASHALAUNCHER_DOWNLOAD_MODPACK_DIALOG (user_data);
  nuvashalauncher_task_scope_forget_source (self->scope, self->import_idle);
  self->import_idle = 0;

  /* Reuse the same validation, optional-file selection and install flow as
   * a downloaded pack. The selected file is never deleted on failure. */
  nuvashalauncher_task_scope_release_when_done (
    nuvashalauncher_modpack_new_from_zip_async (self->pack_path, on_pack_parsed,
                                    g_object_ref (self)),
    self->imported ? self->fetch
                   : nuvashalauncher_download_get_cancellable (self->pack_download));
  g_object_unref (self);
  return G_SOURCE_REMOVE;
}

NuvashaLauncherDownloadModpackDialog *
nuvashalauncher_download_modpack_dialog_new_for_file (NuvashaLauncherInstanceManager *manager,
                                          const char *path)
{
  NuvashaLauncherDownloadModpackDialog *self =
    g_object_new (NUVASHALAUNCHER_TYPE_DOWNLOAD_MODPACK_DIALOG, NULL);

  self->manager = g_object_ref (manager);

  self->pack_path = g_strdup (path);
  self->imported = TRUE;
  self->closed = TRUE;
  {
    g_autofree char *name = g_path_get_basename (path);

    self->pack_download = nuvashalauncher_downloads_add (NUVASHALAUNCHER_DOWNLOAD_MODPACK, name);
  }
  nuvashalauncher_download_set_detail (self->pack_download, _("Reading modpack"));
  g_object_add_weak_pointer (G_OBJECT (self->pack_download),
                             (gpointer *) &self->pack_download);
  build_import_page (self);
  self->import_idle = g_idle_add (start_import_idle, g_object_ref (self));
  g_source_set_name_by_id (self->import_idle, "nuvashalauncher-modpack-import-idle");
  nuvashalauncher_task_scope_track_source (self->scope, self->import_idle);
  return self;
}

void
nuvashalauncher_download_modpack_dialog_import_file (NuvashaLauncherInstanceManager *manager,
                                                     const char *path)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (manager));
  g_return_if_fail (path != NULL && *path != '\0');

  /* start_import_idle() holds a strong reference until import completion, so
   * sinking and dropping the initial floating widget reference here transfers
   * ownership cleanly without leaking an unparented dialog. */
  NuvashaLauncherDownloadModpackDialog *dialog =
    nuvashalauncher_download_modpack_dialog_new_for_file (manager, path);
  g_object_ref_sink (dialog);
  g_object_unref (dialog);
}





/* ---------------------------------------------------------- *
 * The other pages
 * ---------------------------------------------------------- */

GtkWidget *
build_error_page (NuvashaLauncherDownloadModpackDialog *self,
                  const char *what,
                  const char *message,
                  GCallback retry,
                  GCallback cancel)
{
  g_autoptr (GtkBuilder) builder = gtk_builder_new_from_resource (
    "/io/github/nuvashalauncher/nuvashalauncher/ui/modpack-error.ui");
  GtkWidget *page = GTK_WIDGET (g_object_ref (
    gtk_builder_get_object (builder, "page")));
  AdwStatusPage *status = ADW_STATUS_PAGE (
    gtk_builder_get_object (builder, "status"));
  GtkButton *retry_btn = GTK_BUTTON (gtk_builder_get_object (builder, "retry-button"));
  GtkButton *back_btn = GTK_BUTTON (gtk_builder_get_object (builder, "back-button"));

  nuvashalauncher_ui_prepare_dialog_content (page);

  adw_status_page_set_title (ADW_STATUS_PAGE (status), what);
  {
    g_autofree char *escaped =
      g_markup_escape_text (message != NULL ? message : "", -1);

    adw_status_page_set_description (ADW_STATUS_PAGE (status), escaped);
  }

  gtk_widget_add_css_class (GTK_WIDGET (retry_btn), "suggested-action");
  if (retry != NULL)
    g_signal_connect_object (retry_btn, "clicked", retry, self, 0);
  else
    gtk_widget_set_visible (GTK_WIDGET (retry_btn), FALSE);
  if (cancel != NULL)
    g_signal_connect_object (back_btn, "clicked", cancel, self, 0);
  else
    gtk_widget_set_visible (GTK_WIDGET (back_btn), FALSE);
  return page;
}

void
push_failure (NuvashaLauncherDownloadModpackDialog *self,
              const char *what, const GError *error, GCallback retry)
{
  if (nuvashalauncher_error_is_cancelled (error))
    return;
  GtkWidget *page = build_error_page (self, what,
    nuvashalauncher_error_message (error), retry, G_CALLBACK (on_error_back));
  adw_navigation_view_push (self->nav, ADW_NAVIGATION_PAGE (page));
  g_object_unref (page);
}

void
push_error (NuvashaLauncherDownloadModpackDialog *self,
            const char *what,
            const char *message,
            GCallback retry)
{
  GtkWidget *page = build_error_page (self, what, message, retry,
                                      G_CALLBACK (on_error_back));

  adw_navigation_view_push (ADW_NAVIGATION_VIEW (self->nav),
                            ADW_NAVIGATION_PAGE (page));
  g_object_unref (page);
}

/* Handler buttons patched around the pages. */

/* The pack is shown in the half beside the browser rather than as a page,
   so going back to it means taking the page on top off. */
void
dialog_details_show_again (NuvashaLauncherDownloadModpackDialog *self)
{
  adw_navigation_view_pop_to_tag (ADW_NAVIGATION_VIEW (self->nav), "browse");
}

void
on_error_back (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherDownloadModpackDialog *self = NUVASHALAUNCHER_DOWNLOAD_MODPACK_DIALOG (user_data);

  dialog_details_show_again (self);
}

void
on_error_retry_fetch (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherDownloadModpackDialog *self = NUVASHALAUNCHER_DOWNLOAD_MODPACK_DIALOG (user_data);

  self->fail_is_install = FALSE;

  /* Back onto the installing page the failed download left below the
   * error, or onto the details page when there was never one. */
  adw_navigation_view_pop (ADW_NAVIGATION_VIEW (self->nav));
  dialog_start_features (self);
}

void
on_error_retry_install (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherDownloadModpackDialog *self = NUVASHALAUNCHER_DOWNLOAD_MODPACK_DIALOG (user_data);

  /* Back onto the installing page of the attempt that failed. */
  adw_navigation_view_pop (ADW_NAVIGATION_VIEW (self->nav));
  start_install (self);
}
