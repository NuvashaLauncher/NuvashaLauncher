/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Dialog for browsing and downloading Java runtimes for the host OS. */
#include "java-downloader-dialog.h"
#include "download/downloads.h"
#include "util/errors.h"
#include "util/i18n.h"
#include "java/java-download.h"
#include "widgets/ui-feedback.h"
#include "window/main-window.h"
#include "java/java-private.h"
#include "util/fs.h"

#define JAVA_DOWNLOADER_DIALOG_RESOURCE \
  "/io/github/nuvashalauncher/nuvashalauncher/ui/java-downloader-dialog.ui"

struct _NuvashaLauncherJavaDownloaderDialog
{
  AdwDialog parent_instance;

  AdwToastOverlay *toast_overlay;
  GtkStack *stack;
  AdwStatusPage *error_page;
  GtkButton *retry_button;
  GtkWidget *install_footer;
  GtkLabel *provider_label;
  GtkListBox *releases_list;
  GtkButton *install_button;
  gboolean working;

  GWeakRef java_row_ref;
  int required_java;
  NuvashaLauncherTaskScope *list_scope;
};

G_DEFINE_FINAL_TYPE (NuvashaLauncherJavaDownloaderDialog,
                     nuvashalauncher_java_downloader_dialog,
                     ADW_TYPE_DIALOG)

static void
refresh_release_selection (NuvashaLauncherJavaDownloaderDialog *self)
{
  if (self->releases_list == NULL)
    return;

  GtkListBoxRow *selected = gtk_list_box_get_selected_row (self->releases_list);
  gboolean selected_installed = selected != NULL && gtk_widget_get_visible (
    g_object_get_data (G_OBJECT (selected), "installed-label"));

  GtkListBoxRow *provider_row = selected != NULL
    ? selected : gtk_list_box_get_row_at_index (self->releases_list, 0);
  NuvashaLauncherJavaRelease *release = provider_row != NULL
    ? g_object_get_data (G_OBJECT (provider_row), "java-release") : NULL;
  g_autofree char *provider = release != NULL
    ? g_strdup_printf (_("Provider: %s"), nuvashalauncher_java_release_provider (release)) : NULL;
  gtk_label_set_text (self->provider_label, provider != NULL ? provider : "");

  gtk_widget_set_sensitive (GTK_WIDGET (self->releases_list), !self->working);
  gtk_widget_set_sensitive (GTK_WIDGET (self->install_button), selected != NULL && !self->working);
  const char *label = selected_installed
    ? (self->working ? _("Removing…") : _("Remove"))
    : (self->working ? _("Installing…") : _("Install"));
  gtk_button_set_label (self->install_button, label);
}

static void
refresh_release_status (NuvashaLauncherJavaDownloaderDialog *self)
{
  if (self->releases_list == NULL)
    return;

  for (GtkWidget *row = gtk_widget_get_first_child (GTK_WIDGET (self->releases_list));
       row != NULL; row = gtk_widget_get_next_sibling (row))
    {
      NuvashaLauncherJavaRelease *release = g_object_get_data (G_OBJECT (row), "java-release");
      gtk_widget_set_visible (g_object_get_data (G_OBJECT (row), "installed-label"),
                              nuvashalauncher_java_download_is_installed (release, NULL));
    }
  refresh_release_selection (self);
}

static void
on_release_selected (GtkListBox *list, GtkListBoxRow *row G_GNUC_UNUSED,
                     NuvashaLauncherJavaDownloaderDialog *self)
{
  if (!gtk_widget_in_destruction (GTK_WIDGET (list)))
    refresh_release_selection (self);
}

static void
show_toast (NuvashaLauncherJavaDownloaderDialog *self, const char *message)
{
  if (self == NULL || self->toast_overlay == NULL || message == NULL)
    return;

  AdwToast *toast = adw_toast_new (message);
  adw_toast_set_use_markup (toast, FALSE);
  adw_toast_overlay_add_toast (self->toast_overlay, toast);
}

typedef struct {
  gatomicrefcount refs;
  NuvashaLauncherJavaRelease *release;
  char *dir_name;
  NuvashaLauncherDownload *download;
  GWeakRef dialog_ref;
  GWeakRef java_row_ref;
} InstallJob;

static InstallJob *
install_job_ref (InstallJob *job)
{
  if (job == NULL)
    return NULL;

  g_atomic_ref_count_inc (&job->refs);
  return job;
}

static void
install_job_unref (InstallJob *job)
{
  if (job == NULL || !g_atomic_ref_count_dec (&job->refs))
    return;

  nuvashalauncher_downloads_unmark_active_key ("java", job->dir_name);

  g_clear_pointer (&job->release, nuvashalauncher_java_release_free);
  g_free (job->dir_name);
  g_clear_object (&job->download);
  g_weak_ref_clear (&job->dialog_ref);
  g_weak_ref_clear (&job->java_row_ref);
  g_free (job);
}

static void
on_install_progress (NuvashaLauncherJavaDownloadStage stage,
                     goffset bytes_done,
                     goffset bytes_total,
                     gpointer user_data)
{
  InstallJob *job = user_data;

  if (job->download == NULL)
    return;

  if (stage == NUVASHALAUNCHER_JAVA_DOWNLOAD_STAGE_DOWNLOADING)
    {
      nuvashalauncher_download_set_detail (job->download, _("Downloading…"));
      nuvashalauncher_download_set_bytes (
        job->download,
        bytes_done > 0 ? (guint64) bytes_done : 0,
        bytes_total > 0 ? (guint64) bytes_total : 0);
    }
  else
    {
      nuvashalauncher_download_set_detail (job->download, _("Installing Java…"));
      nuvashalauncher_download_set_progress (job->download, 0, 0);
    }
}

static void
on_install_done (GObject *source G_GNUC_UNUSED,
                 GAsyncResult *result,
                 gpointer user_data)
{
  InstallJob *job = user_data;
  g_autoptr (GError) error = NULL;
  g_autofree char *java_exe = nuvashalauncher_java_download_install_finish (result, &error);
  g_autoptr (NuvashaLauncherJavaDownloaderDialog) dialog = g_weak_ref_get (&job->dialog_ref);
  g_autoptr (NuvashaLauncherJavaRow) java_row = g_weak_ref_get (&job->java_row_ref);

  if (job->download != NULL)
    nuvashalauncher_download_finish (job->download);


  if (java_exe != NULL)
    {
      if (java_row != NULL)
        {
          const char *selected = nuvashalauncher_java_row_get_selected_path (java_row);
          g_autofree char *wanted = (selected != NULL && *selected != '\0')
                                      ? g_strdup (selected)
                                      : NULL;
          nuvashalauncher_java_row_load (java_row, wanted);
        }

      if (dialog != NULL)
        {
          g_autofree char *msg = g_strdup_printf (
            _("Installed %s %d."), nuvashalauncher_java_release_provider (job->release), job->release->major_version);
          show_toast (dialog, msg);
        }
    }
  else
    {
      if (dialog != NULL && error != NULL && !nuvashalauncher_error_is_cancelled (error))
        {
          const char *msg = nuvashalauncher_error_message (error);
          show_toast (dialog, msg);
        }
    }

  if (dialog != NULL)
    {
      dialog->working = FALSE;
      refresh_release_status (dialog);
    }
  install_job_unref (job);
}

typedef struct
{
  NuvashaLauncherJavaDownloaderDialog *dialog;
  char *folder;
} RemoveJava;

static void
remove_java_free (RemoveJava *remove)
{
  g_object_unref (remove->dialog);
  g_free (remove->folder);
  g_free (remove);
}

static void
on_remove_java_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                       gpointer user_data)
{
  RemoveJava *remove = user_data;
  g_autoptr (GError) error = NULL;

  if (!nuvashalauncher_fs_remove_tree_finish (result, &error))
    show_toast (remove->dialog, nuvashalauncher_error_message (error));
  else
    {
      g_autoptr (NuvashaLauncherJavaRow) row = g_weak_ref_get (&remove->dialog->java_row_ref);
      if (row != NULL)
        {
          const char *selected = nuvashalauncher_java_row_get_selected_path (row);
          gboolean removed_selection = selected != NULL &&
            g_str_has_prefix (selected, remove->folder) &&
            selected[strlen (remove->folder)] == G_DIR_SEPARATOR;
          g_autofree char *wanted = removed_selection ? NULL : g_strdup (selected);
          nuvashalauncher_java_row_load (row, wanted);
        }
    }

  remove->dialog->working = FALSE;
  refresh_release_status (remove->dialog);
  remove_java_free (remove);
}

static void
on_remove_java_response (GObject *source, GAsyncResult *result, gpointer user_data)
{
  RemoveJava *remove = user_data;
  const char *response = adw_alert_dialog_choose_finish (ADW_ALERT_DIALOG (source), result);
  GApplication *app = g_application_get_default ();
  GList *windows = GTK_IS_APPLICATION (app) ? gtk_application_get_windows (GTK_APPLICATION (app)) : NULL;

  if (g_strcmp0 (response, "remove") != 0)
    {
      remove_java_free (remove);
      return;
    }

  if (remove->dialog->working)
    {
      remove_java_free (remove);
      return;
    }

  for (GList *window = windows; window != NULL; window = window->next)
    if (NUVASHALAUNCHER_IS_MAIN_WINDOW (window->data) &&
        nuvashalauncher_main_window_has_active_launch (window->data))
      {
        show_toast (remove->dialog, _("Stop Minecraft before removing Java."));
        remove_java_free (remove);
        return;
      }

  g_autofree char *parent = g_path_get_dirname (remove->folder);
  g_autoptr (GError) error = NULL;
  g_autofree char *stage = nuvashalauncher_fs_make_temporary_directory (
    parent, ".remove-java-XXXXXX", &error);

  if (stage != NULL)
    {
      g_autofree char *destination = g_build_filename (stage, "jdk", NULL);
      if (nuvashalauncher_fs_rename (remove->folder, destination, &error))
        {
          remove->dialog->working = TRUE;
          refresh_release_selection (remove->dialog);
          nuvashalauncher_task_scope_release_when_done (
            nuvashalauncher_fs_remove_tree_async (stage, on_remove_java_ready, remove), NULL);
          return;
        }
      nuvashalauncher_fs_remove_tree (stage);
    }

  show_toast (remove->dialog, nuvashalauncher_error_message (error));
  remove_java_free (remove);
}

static void
on_download_clicked (GtkButton *button, gpointer user_data)
{
  NuvashaLauncherJavaDownloaderDialog *self = user_data;
  GtkListBoxRow *selected = gtk_list_box_get_selected_row (self->releases_list);
  if (selected == NULL || self->working)
    return;

  NuvashaLauncherJavaRelease *release = g_object_get_data (G_OBJECT (selected), "java-release");
  g_autofree char *dir_name = nuvashalauncher_java_download_install_dir_name (release);
  g_autofree char *title = NULL;
  g_autoptr (NuvashaLauncherJavaRow) java_row = g_weak_ref_get (&self->java_row_ref);
  InstallJob *job;
  NuvashaLauncherTaskScope *scope;

  if (nuvashalauncher_downloads_has_active_key ("java", dir_name))
    {
      nuvashalauncher_ui_confirm_cancel_download (GTK_WIDGET (button), "java", dir_name);
      return;
    }


  title = g_strdup_printf ("%s %d", nuvashalauncher_java_release_provider (release), release->major_version);

  if (nuvashalauncher_java_download_is_installed (release, NULL))
    {
      g_autofree char *base = nuvashalauncher_java_default_dir_path ();
      g_autofree char *heading = g_strdup_printf (_("Remove %s?"), title);
      AdwAlertDialog *alert = ADW_ALERT_DIALOG (adw_alert_dialog_new (heading, NULL));
      RemoveJava *remove = g_new0 (RemoveJava, 1);
      remove->dialog = g_object_ref (self);
      remove->folder = g_build_filename (base, dir_name, NULL);

      adw_alert_dialog_set_heading_use_markup (alert, FALSE);
      adw_alert_dialog_add_responses (alert, "cancel", _("Cancel"), "remove", _("Remove"), NULL);
      adw_alert_dialog_set_response_appearance (alert, "remove", ADW_RESPONSE_DESTRUCTIVE);
      adw_alert_dialog_set_close_response (alert, "cancel");
      adw_alert_dialog_set_default_response (alert, "cancel");
      adw_alert_dialog_choose (alert, GTK_WIDGET (self), NULL, on_remove_java_response, remove);
      return;
    }

  self->working = TRUE;
  refresh_release_selection (self);
  job = g_new0 (InstallJob, 1);
  g_atomic_ref_count_init (&job->refs);
  job->release = nuvashalauncher_java_release_copy (release);
  job->dir_name = g_steal_pointer (&dir_name);
  job->download = g_object_ref (
    nuvashalauncher_downloads_add (NUVASHALAUNCHER_DOWNLOAD_JAVA, title));
  nuvashalauncher_downloads_mark_active_key (
    "java", job->dir_name, nuvashalauncher_download_get_cancellable (job->download));
  nuvashalauncher_download_set_detail (job->download, _("Downloading…"));
  g_weak_ref_init (&job->dialog_ref, self);
  g_weak_ref_init (&job->java_row_ref, java_row);

  scope = nuvashalauncher_java_download_install_async (
    nuvashalauncher_downloads_get_service (),
    release,
    NULL,
    on_install_progress,
    install_job_ref (job),
    (GDestroyNotify) install_job_unref,
    on_install_done,
    job);
  nuvashalauncher_task_scope_release_when_done (
    scope, nuvashalauncher_download_get_cancellable (job->download));
}

static GtkWidget *
build_release_row (const NuvashaLauncherJavaRelease *release,
                   gboolean recommended)
{
  AdwActionRow *row = ADW_ACTION_ROW (adw_action_row_new ());
  g_autofree char *title = NULL;
  g_autofree char *subtitle = NULL;
  adw_preferences_row_set_use_markup (ADW_PREFERENCES_ROW (row), FALSE);

  if (release->lts && recommended)
    title = g_strdup_printf (_("Java %d (LTS) (recommended)"), release->major_version);
  else if (release->lts)
    title = g_strdup_printf (_("Java %d (LTS)"), release->major_version);
  else if (recommended)
    title = g_strdup_printf (_("Java %d (recommended)"), release->major_version);
  else
    title = g_strdup_printf (_("Java %d"), release->major_version);
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row), title);

  if (release->size > 0)
    {
      g_autofree char *size_str = g_format_size (release->size);
      subtitle = g_strdup_printf ("%s · %s", release->version_display, size_str);
    }
  else
    {
      subtitle = g_strdup (release->version_display);
    }
  adw_action_row_set_subtitle (row, subtitle);
  nuvashalauncher_ui_compact_version_row (row);


  GtkWidget *installed = gtk_label_new (_("Installed"));
  gtk_widget_add_css_class (installed, "dim-label");
  gtk_widget_set_visible (installed, nuvashalauncher_java_download_is_installed (release, NULL));
  adw_action_row_add_suffix (row, installed);
  g_object_set_data (G_OBJECT (row), "installed-label", installed);
  g_object_set_data_full (G_OBJECT (row), "java-release",
                          nuvashalauncher_java_release_copy (release),
                          (GDestroyNotify) nuvashalauncher_java_release_free);
  return GTK_WIDGET (row);
}

static void
on_releases_loaded (GObject *source G_GNUC_UNUSED,
                    GAsyncResult *result,
                    gpointer user_data)
{
  NuvashaLauncherJavaDownloaderDialog *self =
    NUVASHALAUNCHER_JAVA_DOWNLOADER_DIALOG (user_data);
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) releases =
    nuvashalauncher_java_download_list_finish (result, &error);

  g_clear_pointer (&self->list_scope, nuvashalauncher_task_scope_unref);

  if (self->stack == NULL)
    {
      g_object_unref (self);
      return;
    }

  if (releases == NULL)
    {
      if (error != NULL && !nuvashalauncher_error_is_cancelled (error))
        {
          const char *msg = nuvashalauncher_error_message (error);
          g_autofree char *escaped = g_markup_escape_text (msg, -1);
          adw_status_page_set_description (self->error_page, escaped);
          gtk_stack_set_visible_child_name (self->stack, "error");
        }
      g_object_unref (self);
      return;
    }

  gtk_list_box_remove_all (self->releases_list);

  if (releases->len == 0)
    {
      gtk_stack_set_visible_child_name (self->stack, "empty");
      g_object_unref (self);
      return;
    }

  /* Pick the closest compatible release (smallest major >= required_java). */
  int recommended_major = 0;
  if (self->required_java > 0)
    {
      for (guint i = 0; i < releases->len; i++)
        {
          const NuvashaLauncherJavaRelease *release = g_ptr_array_index (releases, i);
          if (release->major_version >= self->required_java &&
              (recommended_major == 0 || release->major_version < recommended_major))
            recommended_major = release->major_version;
        }
    }

  for (guint i = 0; i < releases->len; i++)
    {
      const NuvashaLauncherJavaRelease *release = g_ptr_array_index (releases, i);
      gboolean is_recommended = (recommended_major > 0 &&
                                 release->major_version == recommended_major);
      GtkWidget *row = build_release_row (release, is_recommended);
      gtk_list_box_append (self->releases_list, row);
    }

  gtk_stack_set_visible_child_name (self->stack, "list");
  gtk_widget_set_visible (self->install_footer, TRUE);
  refresh_release_selection (self);
  g_object_unref (self);
}

static void
load_releases (NuvashaLauncherJavaDownloaderDialog *self)
{
  if (self->list_scope != NULL)
    {
      nuvashalauncher_task_scope_cancel (self->list_scope);
      g_clear_pointer (&self->list_scope, nuvashalauncher_task_scope_unref);
    }

  gtk_stack_set_visible_child_name (self->stack, "loading");
  gtk_widget_set_visible (self->install_footer, FALSE);

  self->list_scope = nuvashalauncher_java_download_list_async (
    nuvashalauncher_downloads_get_service (),
    NULL,
    on_releases_loaded,
    g_object_ref (self));
}

static void
on_retry_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  load_releases (NUVASHALAUNCHER_JAVA_DOWNLOADER_DIALOG (user_data));
}

static void
nuvashalauncher_java_downloader_dialog_dispose (GObject *object)
{
  NuvashaLauncherJavaDownloaderDialog *self =
    NUVASHALAUNCHER_JAVA_DOWNLOADER_DIALOG (object);

  if (self->list_scope != NULL)
    {
      nuvashalauncher_task_scope_cancel (self->list_scope);
      g_clear_pointer (&self->list_scope, nuvashalauncher_task_scope_unref);
    }

  self->releases_list = NULL;
  self->install_button = NULL;
  self->provider_label = NULL;
  self->install_footer = NULL;
  self->stack = NULL;
  self->toast_overlay = NULL;
  g_weak_ref_clear (&self->java_row_ref);

  gtk_widget_dispose_template (GTK_WIDGET (self),
                               NUVASHALAUNCHER_TYPE_JAVA_DOWNLOADER_DIALOG);

  G_OBJECT_CLASS (nuvashalauncher_java_downloader_dialog_parent_class)->dispose (object);
}

static void
nuvashalauncher_java_downloader_dialog_class_init (
  NuvashaLauncherJavaDownloaderDialogClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  object_class->dispose = nuvashalauncher_java_downloader_dialog_dispose;

  gtk_widget_class_set_template_from_resource (widget_class,
                                               JAVA_DOWNLOADER_DIALOG_RESOURCE);
  gtk_widget_class_bind_template_child (widget_class,
                                        NuvashaLauncherJavaDownloaderDialog,
                                        toast_overlay);
  gtk_widget_class_bind_template_child (widget_class,
                                        NuvashaLauncherJavaDownloaderDialog,
                                        stack);
  gtk_widget_class_bind_template_child (widget_class,
                                        NuvashaLauncherJavaDownloaderDialog,
                                        error_page);
  gtk_widget_class_bind_template_child (widget_class,
                                        NuvashaLauncherJavaDownloaderDialog,
                                        retry_button);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherJavaDownloaderDialog, install_footer);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherJavaDownloaderDialog, provider_label);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherJavaDownloaderDialog, releases_list);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherJavaDownloaderDialog, install_button);
}

static void
nuvashalauncher_java_downloader_dialog_init (
  NuvashaLauncherJavaDownloaderDialog *self)
{
  gtk_widget_init_template (GTK_WIDGET (self));

  g_weak_ref_init (&self->java_row_ref, NULL);

  g_signal_connect_object (self->retry_button, "clicked",
                           G_CALLBACK (on_retry_clicked), self, 0);
  g_signal_connect_object (self->releases_list, "row-selected",
                           G_CALLBACK (on_release_selected), self, 0);
  g_signal_connect_object (self->install_button, "clicked",
                           G_CALLBACK (on_download_clicked), self, 0);
}

NuvashaLauncherJavaDownloaderDialog *
nuvashalauncher_java_downloader_dialog_new (NuvashaLauncherJavaRow *java_row,
                                            int required_java)
{
  NuvashaLauncherJavaDownloaderDialog *self =
    g_object_new (NUVASHALAUNCHER_TYPE_JAVA_DOWNLOADER_DIALOG, NULL);

  g_weak_ref_set (&self->java_row_ref, java_row);
  self->required_java = required_java;
  load_releases (self);
  return self;
}
