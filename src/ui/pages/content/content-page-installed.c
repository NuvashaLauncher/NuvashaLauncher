/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "content-page-private.h"
#include "content/content-index.h"
#include "content/content-format.h"
#include "content/content-files-private.h"
#include "util/task.h"
#include "widgets/icons.h"
#include "util/settings.h"
#include "widgets/ui-feedback.h"
#include "util/fs.h"
#include "util/i18n.h"

/* Virtualized installed-content rows, selection, deletion, and icon loading. */

void
show_error (NuvashaLauncherContentPage *self, const char *what, GError *error)
{
  if (self->toasts == NULL)
    return;

  if (error != NULL)
    nuvashalauncher_ui_error_toast (GTK_WIDGET (self),
                                    GTK_WIDGET (self->toasts), error);
  else
    nuvashalauncher_ui_show_toast (GTK_WIDGET (self),
                                   GTK_WIDGET (self->toasts), what);
}

/* The first @max_sentences sentences of @text (0 for all of it), with
 * runs of whitespace folded into single spaces. A row caps its subtitle
 * at two lines by wrapping, and an explicit blank line in the text would
 * slip a third one past that. A terminator only ends a sentence at the
 * end of the text or before a space, so "3.5" and "e.g." do not count. */
char *
description_line (const char *text, guint max_sentences)
{
  g_autoptr (GString) out = g_string_new (NULL);
  guint sentences = 0;
  gboolean space = FALSE;
  gsize length = 0;

  if (text == NULL)
    return g_strdup ("");

  length = strlen (text);

  for (gsize i = 0; i < length; i++)
    {
      char c = text[i];

      if (g_ascii_isspace (c))
        {
          space = TRUE;
          continue;
        }

      if (space && out->len > 0)
        g_string_append_c (out, ' ');

      space = FALSE;
      g_string_append_c (out, c);

      if (max_sentences != 0 &&
          (c == '.' || c == '!' || c == '?') &&
          (i + 1 == length || g_ascii_isspace (text[i + 1])))
        {
          sentences++;

          if (sentences >= max_sentences)
            break;
        }
    }

  return g_string_free (g_steal_pointer (&out), FALSE);
}

/* The label shown for an installed file everywhere in the page. Metadata
 * can be present without a usable project name, so the filename remains the
 * fallback in that case. */
const char *
nuvashalauncher_content_page_file_display_name (NuvashaLauncherContentFile *file)
{
  if (file != NULL && file->project_name != NULL &&
      *file->project_name != '\0')
    return file->project_name;

  return file != NULL ? file->filename : NULL;
}

static char *
content_row_display_title (NuvashaLauncherContentPage *self,
                           NuvashaLauncherContentFile *file)
{
  if (file == NULL)
    return g_strdup ("");

  if (self != NULL && self->type == NUVASHALAUNCHER_CONTENT_RESOURCE_PACK &&
      file->filename != NULL && *file->filename != '\0')
    {
      g_autofree char *name =
        nuvashalauncher_content_disabled_name (file->filename, TRUE);
      gsize len = strlen (name);
      if (len > 4 && g_ascii_strcasecmp (name + len - 4, ".zip") == 0)
        return g_strndup (name, len - 4);
      return g_steal_pointer (&name);
    }

  const char *display = nuvashalauncher_content_page_file_display_name (file);
  return g_strdup (display != NULL ? display : "");
}

/* ---------------------------------------------------------- *
 * Virtualized Installed Row Item & Factory
 * ---------------------------------------------------------- */

typedef struct _ContentFileRowItem ContentFileRowItem;
typedef struct _ContentFileRowItemClass ContentFileRowItemClass;

struct _ContentFileRowItem
{
  GObject parent_instance;
  NuvashaLauncherContentFile *file; /* borrowed from installed.files */
  gboolean local_icon_loading;
  gboolean local_icon_failed;
};

struct _ContentFileRowItemClass
{
  GObjectClass parent_class;
};

G_DEFINE_AUTOPTR_CLEANUP_FUNC (ContentFileRowItem, g_object_unref)

enum {
  FILE_ITEM_SIGNAL_CHANGED,
  FILE_ITEM_N_SIGNALS
};

static guint file_item_signals[FILE_ITEM_N_SIGNALS];

GType content_file_row_item_get_type (void);
G_DEFINE_TYPE (ContentFileRowItem, content_file_row_item, G_TYPE_OBJECT)

static void
content_file_row_item_class_init (ContentFileRowItemClass *klass)
{
  file_item_signals[FILE_ITEM_SIGNAL_CHANGED] =
    g_signal_new ("changed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0,
                  NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void
content_file_row_item_init (ContentFileRowItem *self G_GNUC_UNUSED)
{
}

static ContentFileRowItem *
content_file_row_item_new (NuvashaLauncherContentFile *file)
{
  ContentFileRowItem *item = g_object_new (content_file_row_item_get_type (), NULL);
  item->file = file;
  return item;
}

typedef struct {
  NuvashaLauncherContentPage *page; /* weak pointer */
  GtkWidget *icon;
  GtkLabel *title;
  GtkLabel *subtitle;
  GtkWidget *disabled_badge;
  ContentFileRowItem *item;
  gulong changed_handler;
  GCancellable *icon_cancellable;
  char *bound_icon_source;
  gboolean icon_bound;
} InstalledRowWidgets;

static void
installed_row_widgets_free (gpointer data)
{
  InstalledRowWidgets *rw = data;
  if (rw == NULL)
    return;

  if (rw->icon_cancellable != NULL)
    {
      g_cancellable_cancel (rw->icon_cancellable);
      g_clear_object (&rw->icon_cancellable);
    }
  g_clear_signal_handler (&rw->changed_handler, rw->item);
  g_clear_object (&rw->item);
  g_clear_pointer (&rw->bound_icon_source, g_free);
  if (rw->page != NULL)
    g_object_remove_weak_pointer (G_OBJECT (rw->page), (gpointer *) &rw->page);
  g_free (rw);
}

typedef struct {
  NuvashaLauncherContentPage *page;
  ContentFileRowItem *item;
} LocalIconLoad;

static void
local_icon_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                  gpointer user_data)
{
  LocalIconLoad *load = user_data;
  ContentFileRowItem *item = load->item;
  NuvashaLauncherContentPage *page = load->page;
  g_autoptr (GError) error = NULL;
  g_autofree char *path =
    nuvashalauncher_content_load_local_icon_finish (result, &error);
  NuvashaLauncherContentFile *file = item->file;
  gboolean file_valid = FALSE;

  item->local_icon_loading = FALSE;

  file_valid = file != NULL && file->path != NULL &&
               page->installed.items != NULL &&
               g_hash_table_lookup (page->installed.items, file->path) == item;

  if (file_valid)
    {
      if (path != NULL)
        {
          g_free (file->local_icon_path);
          file->local_icon_path = g_steal_pointer (&path);
          queue_persist_identified_file (page, file);
        }
      else
        {
          item->local_icon_failed = TRUE;
        }
      g_signal_emit (item, file_item_signals[FILE_ITEM_SIGNAL_CHANGED], 0);
    }

  g_object_unref (load->item);
  g_object_unref (load->page);
  g_free (load);
}

static void
bind_installed_icon (InstalledRowWidgets *rw)
{
  ContentFileRowItem *item = rw->item;
  NuvashaLauncherContentFile *file = item != NULL ? item->file : NULL;

  g_cancellable_cancel (rw->icon_cancellable);
  g_clear_object (&rw->icon_cancellable);
  rw->icon_cancellable = g_cancellable_new ();
  g_clear_pointer (&rw->bound_icon_source, g_free);
  rw->icon_bound = TRUE;

  if (file == NULL)
    {
      nuvashalauncher_icon_widget_clear (rw->icon);
      return;
    }

  if (file->local_icon_path != NULL && *file->local_icon_path != '\0')
    {
      if (g_file_test (file->local_icon_path, G_FILE_TEST_IS_REGULAR))
        {
          rw->bound_icon_source = g_strdup (file->local_icon_path);
          nuvashalauncher_icon_widget_bind_file (rw->icon, file->local_icon_path,
                                                 rw->icon_cancellable);
          return;
        }
      g_clear_pointer (&file->local_icon_path, g_free);
    }

  if (file->local_icon_member != NULL && !item->local_icon_failed)
    {
      nuvashalauncher_icon_widget_clear (rw->icon);
      if (!item->local_icon_loading && rw->page != NULL &&
          rw->page->installed.scan != NULL)
        {
          LocalIconLoad *load = g_new0 (LocalIconLoad, 1);
          item->local_icon_loading = TRUE;
          load->page = g_object_ref (rw->page);
          load->item = g_object_ref (item);
          nuvashalauncher_task_scope_release_when_done (
            nuvashalauncher_content_load_local_icon_async (file, local_icon_ready, load),
            rw->page->installed.scan);
        }
      return;
    }

  if (file->icon_url != NULL && *file->icon_url != '\0')
    {
      rw->bound_icon_source = g_strdup (file->icon_url);
      nuvashalauncher_icon_widget_bind_url (rw->icon, file->icon_url,
                                            rw->icon_cancellable);
      return;
    }

  nuvashalauncher_icon_widget_clear (rw->icon);
}

static void
sync_installed_row (InstalledRowWidgets *rw)
{
  ContentFileRowItem *item = rw->item;
  NuvashaLauncherContentFile *file = item != NULL ? item->file : NULL;

  if (file == NULL)
    return;

  g_autofree char *title = content_row_display_title (rw->page, file);
  gtk_label_set_text (rw->title, title);

  if (file->description != NULL && *file->description != '\0')
    {
      g_autofree char *short_text = description_line (file->description, 2);
      gtk_label_set_text (rw->subtitle, short_text);
      gtk_widget_set_visible (GTK_WIDGET (rw->subtitle), *short_text != '\0');
    }
  else
    {
      gtk_label_set_text (rw->subtitle, "");
      gtk_widget_set_visible (GTK_WIDGET (rw->subtitle), FALSE);
    }

  if (rw->page != NULL && rw->page->type == NUVASHALAUNCHER_CONTENT_MOD)
    {
      gtk_widget_set_opacity (rw->icon, file->enabled ? 1.0 : 0.45);
      gtk_widget_set_opacity (GTK_WIDGET (rw->title), file->enabled ? 1.0 : 0.55);
      if (rw->disabled_badge != NULL)
        gtk_widget_set_visible (rw->disabled_badge, !file->enabled);
    }

  if (file->local_icon_path != NULL && *file->local_icon_path != '\0' &&
      !g_file_test (file->local_icon_path, G_FILE_TEST_IS_REGULAR))
    g_clear_pointer (&file->local_icon_path, g_free);

  const char *desired_source = NULL;
  if (file->local_icon_path != NULL && *file->local_icon_path != '\0')
    desired_source = file->local_icon_path;
  else if (file->local_icon_member == NULL || item->local_icon_failed)
    desired_source = (file->icon_url != NULL && *file->icon_url != '\0')
                       ? file->icon_url
                       : NULL;

  gboolean needs_local_extract =
    file->local_icon_path == NULL &&
    file->local_icon_member != NULL &&
    !item->local_icon_failed &&
    !item->local_icon_loading;

  if (!rw->icon_bound || needs_local_extract ||
      g_strcmp0 (rw->bound_icon_source, desired_source) != 0)
    bind_installed_icon (rw);
}

static void
on_file_item_changed (ContentFileRowItem *item G_GNUC_UNUSED, gpointer user_data)
{
  sync_installed_row (user_data);
}

/* ---------------------------------------------------------- *
 * Installed: toggling mods & filtering
 * ---------------------------------------------------------- */

gboolean
nuvashalauncher_content_page_toggle_file (NuvashaLauncherContentPage *self,
                                          NuvashaLauncherContentFile *file)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *renamed = NULL;
  g_autofree char *old_path = g_strdup (file->path);

  if (!content_page_can_edit (self))
    return FALSE;

  renamed = nuvashalauncher_content_set_disabled (file->path, file->enabled, &error);

  if (renamed == NULL)
    {
      show_error (self, _("The file cannot be renamed"), error);
      return FALSE;
    }

  g_free (file->path);
  file->path = g_steal_pointer (&renamed);
  file->enabled = !file->enabled;

  {
    g_autofree char *old_base = g_path_get_basename (old_path);
    g_autofree char *new_base = g_path_get_basename (file->path);
    g_autofree char *directory = NULL;

    g_free (file->filename);
    file->filename = g_steal_pointer (&new_base);
    if (self->instance != NULL)
      {
        directory = content_page_base_directory (self);
        if (directory != NULL)
          {
            nuvashalauncher_task_scope_release_when_done (
              nuvashalauncher_content_index_remove_async (directory, self->type,
                                                          old_base, NULL, NULL),
              self->installed.scan);
            if (file->sha1 != NULL)
              persist_identified_file (self, file);
          }
      }
  }

  if (self->installed.items != NULL && old_path != NULL)
    {
      ContentFileRowItem *item = g_hash_table_lookup (self->installed.items, old_path);
      if (item != NULL)
        {
          g_hash_table_remove (self->installed.items, old_path);
          if (file->path != NULL)
            g_hash_table_insert (self->installed.items, g_strdup (file->path), item);
        }
    }

  nuvashalauncher_content_page_refresh_file (self, file);

  return TRUE;
}


static gboolean
installed_filter_match (gpointer item_ptr, gpointer user_data)
{
  ContentFileRowItem *item = item_ptr;
  NuvashaLauncherContentPage *self = user_data;

  if (self == NULL || self->installed.search_needle == NULL ||
      *self->installed.search_needle == '\0')
    return TRUE;

  return item != NULL && item->file != NULL &&
         item->file->search_key != NULL &&
         strstr (item->file->search_key, self->installed.search_needle) != NULL;
}

static void
update_installed_filter (NuvashaLauncherContentPage *self, gboolean query_only)
{
  const char *query = self != NULL && self->installed.search_entry != NULL
                        ? gtk_editable_get_text (
                            GTK_EDITABLE (self->installed.search_entry))
                        : "";

  g_autofree char *needle = *query != '\0' ? g_utf8_casefold (query, -1) : NULL;
  const char *old = self->installed.search_needle;
  GtkFilterChange change = GTK_FILTER_CHANGE_DIFFERENT;

  if (query_only)
    {
      if (g_strcmp0 (old, needle) == 0)
        return;
      if (old == NULL || (needle != NULL && strstr (needle, old) != NULL))
        change = GTK_FILTER_CHANGE_MORE_STRICT;
      else if (needle == NULL || strstr (old, needle) != NULL)
        change = GTK_FILTER_CHANGE_LESS_STRICT;
    }

  g_free (self->installed.search_needle);
  self->installed.search_needle = g_steal_pointer (&needle);
  if (self->installed.filter != NULL)
    gtk_filter_changed (GTK_FILTER (self->installed.filter), change);
}

void
installed_filter_rows (NuvashaLauncherContentPage *self)
{
  update_installed_filter (self, FALSE);
}

void
nuvashalauncher_content_page_on_installed_search_changed (GtkEditable *editable G_GNUC_UNUSED,
                             gpointer user_data)
{
  update_installed_filter (user_data, TRUE);
}

typedef struct {
  NuvashaLauncherContentPage *page; /* weak pointer */
  char *file_path;                  /* owned key into page->installed.items */
  AdwDialog *dialog;                /* weak pointer */
  gulong enabled_handler;
} DetailsDialogData;

static void
details_dialog_data_free (gpointer data)
{
  DetailsDialogData *d = data;
  if (d->page != NULL)
    g_object_remove_weak_pointer (G_OBJECT (d->page), (gpointer *) &d->page);
  if (d->dialog != NULL)
    g_object_remove_weak_pointer (G_OBJECT (d->dialog), (gpointer *) &d->dialog);
  g_free (d->file_path);
  g_free (d);
}

static NuvashaLauncherContentFile *
details_dialog_lookup_file (DetailsDialogData *d)
{
  if (d == NULL || d->page == NULL || d->file_path == NULL ||
      d->page->installed.items == NULL)
    return NULL;
  ContentFileRowItem *item =
    g_hash_table_lookup (d->page->installed.items, d->file_path);
  return item != NULL ? item->file : NULL;
}

static void
on_details_enabled_changed (GObject *object, GParamSpec *pspec G_GNUC_UNUSED,
                            gpointer user_data)
{
  DetailsDialogData *d = user_data;
  NuvashaLauncherContentFile *file = details_dialog_lookup_file (d);
  if (file == NULL)
    return;
  gboolean desired = adw_switch_row_get_active (ADW_SWITCH_ROW (object));
  if (desired == file->enabled)
    return;
  if (!nuvashalauncher_content_page_toggle_file (d->page, file))
    {
      g_signal_handler_block (object, d->enabled_handler);
      adw_switch_row_set_active (ADW_SWITCH_ROW (object), file->enabled);
      g_signal_handler_unblock (object, d->enabled_handler);
      return;
    }
  g_free (d->file_path);
  d->file_path = g_strdup (file->path);
  show_toast (d->page, file->enabled ? _("Enabled") : _("Disabled"));
}

static void
on_details_open_folder_activated (AdwActionRow *row, gpointer user_data)
{
  DetailsDialogData *d = user_data;
  NuvashaLauncherContentFile *file = details_dialog_lookup_file (d);
  if (file == NULL || file->path == NULL)
    return;
  g_autoptr (GFile) gfile = g_file_new_for_path (file->path);
  g_autoptr (GtkFileLauncher) launcher = gtk_file_launcher_new (gfile);
  GtkRoot *root = gtk_widget_get_root (GTK_WIDGET (row));
  gtk_file_launcher_open_containing_folder (
    launcher, GTK_IS_WINDOW (root) ? GTK_WINDOW (root) : NULL, NULL, NULL, NULL);
}

static void
on_details_delete_activated (AdwButtonRow *row G_GNUC_UNUSED, gpointer user_data)
{
  DetailsDialogData *d = user_data;
  NuvashaLauncherContentFile *file = details_dialog_lookup_file (d);
  if (file == NULL)
    return;
  NuvashaLauncherContentPage *page = d->page;
  if (d->dialog != NULL)
    adw_dialog_close (d->dialog);
  nuvashalauncher_content_page_delete_file (page, file);
}

static void
on_details_update_lock_changed (GObject *object, GParamSpec *pspec G_GNUC_UNUSED,
                                gpointer user_data)
{
  DetailsDialogData *d = user_data;
  NuvashaLauncherContentFile *file = details_dialog_lookup_file (d);
  if (file == NULL)
    return;
  file->update_locked = adw_switch_row_get_active (ADW_SWITCH_ROW (object));
  queue_persist_identified_file (d->page, file);
}

static void
on_details_open_url_activated (AdwActionRow *row, gpointer user_data G_GNUC_UNUSED)
{
  const char *url = g_object_get_data (G_OBJECT (row), "nuvasha-url");
  if (url == NULL || *url == '\0')
    return;
  g_autoptr (GtkUriLauncher) launcher = gtk_uri_launcher_new (url);
  GtkRoot *root = gtk_widget_get_root (GTK_WIDGET (row));
  gtk_uri_launcher_launch (launcher, GTK_IS_WINDOW (root) ? GTK_WINDOW (root) : NULL,
                           NULL, NULL, NULL);
}

static void
add_detail_info_row (AdwPreferencesGroup *group, const char *title, const char *value)
{
  if (value == NULL || *value == '\0')
    return;
  AdwActionRow *row = ADW_ACTION_ROW (adw_action_row_new ());
  adw_preferences_row_set_use_markup (ADW_PREFERENCES_ROW (row), FALSE);
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row), title);
  adw_action_row_set_subtitle (row, value);
  gtk_widget_add_css_class (GTK_WIDGET (row), "property");
  adw_preferences_group_add (group, GTK_WIDGET (row));
}

static void
open_installed_file_dialog (NuvashaLauncherContentPage *self,
                            NuvashaLauncherContentFile *file)
{
  if (self == NULL || file == NULL || file->path == NULL)
    return;

  AdwDialog *dialog = adw_preferences_dialog_new ();
  const char *title = (file->project_name != NULL && *file->project_name != '\0')
                        ? file->project_name
                        : file->filename;
  adw_dialog_set_title (dialog, title != NULL ? title : _("Details"));

  DetailsDialogData *d = g_new0 (DetailsDialogData, 1);
  d->page = self;
  d->file_path = g_strdup (file->path);
  d->dialog = dialog;
  g_object_add_weak_pointer (G_OBJECT (self), (gpointer *) &d->page);
  g_object_add_weak_pointer (G_OBJECT (dialog), (gpointer *) &d->dialog);
  g_object_set_data_full (G_OBJECT (dialog), "nuvasha-details-data", d, details_dialog_data_free);

  AdwPreferencesPage *pref_page = ADW_PREFERENCES_PAGE (adw_preferences_page_new ());
  adw_preferences_dialog_add (ADW_PREFERENCES_DIALOG (dialog), pref_page);

  /* Actions group at top for quick access. */
  AdwPreferencesGroup *actions_group = ADW_PREFERENCES_GROUP (adw_preferences_group_new ());
  adw_preferences_group_set_title (actions_group, _("Actions"));
  adw_preferences_page_add (pref_page, actions_group);

  if (self->type == NUVASHALAUNCHER_CONTENT_MOD)
    {
      AdwSwitchRow *enabled_row = ADW_SWITCH_ROW (adw_switch_row_new ());
      adw_preferences_row_set_title (ADW_PREFERENCES_ROW (enabled_row), _("Enable mod"));
      adw_action_row_set_subtitle (ADW_ACTION_ROW (enabled_row),
                                   _("Load this mod when launching the game"));
      adw_switch_row_set_active (enabled_row, file->enabled);
      d->enabled_handler = g_signal_connect (enabled_row, "notify::active",
                                             G_CALLBACK (on_details_enabled_changed), d);
      adw_preferences_group_add (actions_group, GTK_WIDGET (enabled_row));
    }

  AdwSwitchRow *lock_row = ADW_SWITCH_ROW (adw_switch_row_new ());
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (lock_row), _("Lock updates"));
  adw_action_row_set_subtitle (ADW_ACTION_ROW (lock_row),
                               _("Skip this item when checking for updates"));
  adw_switch_row_set_active (lock_row, file->update_locked);
  g_signal_connect (lock_row, "notify::active", G_CALLBACK (on_details_update_lock_changed), d);
  adw_preferences_group_add (actions_group, GTK_WIDGET (lock_row));

  gboolean is_cf = FALSE;
  if (file->provider != NULL && *file->provider != '\0')
    is_cf = (g_ascii_strcasecmp (file->provider, "CurseForge") == 0);
  else if (file->project_id != NULL && *file->project_id != '\0')
    {
      char *end = NULL;
      gint64 pid = g_ascii_strtoll (file->project_id, &end, 10);
      is_cf = (end != file->project_id && *end == '\0' && pid > 0);
    }

  g_autofree char *url = NULL;
  if (file->homepage != NULL &&
      (g_str_has_prefix (file->homepage, "https://") ||
       g_str_has_prefix (file->homepage, "http://")))
    url = g_strdup (file->homepage);
  else if (file->project_id != NULL && *file->project_id != '\0')
    {
      if (is_cf)
        url = g_strconcat ("https://www.curseforge.com/projects/", file->project_id, NULL);
      else
        url = g_strconcat ("https://modrinth.com/project/", file->project_id, NULL);
    }

  if (url != NULL)
    {
      AdwActionRow *link_row = ADW_ACTION_ROW (adw_action_row_new ());
      adw_preferences_row_set_use_markup (ADW_PREFERENCES_ROW (link_row), FALSE);
      adw_preferences_row_set_title (ADW_PREFERENCES_ROW (link_row), _("Project page"));
      adw_action_row_set_subtitle (link_row, url);
      gtk_list_box_row_set_activatable (GTK_LIST_BOX_ROW (link_row), TRUE);
      adw_action_row_add_suffix (link_row, gtk_image_new_from_icon_name ("external-link-symbolic"));
      g_object_set_data_full (G_OBJECT (link_row), "nuvasha-url", g_steal_pointer (&url), g_free);
      g_signal_connect (link_row, "activated", G_CALLBACK (on_details_open_url_activated), NULL);
      adw_preferences_group_add (actions_group, GTK_WIDGET (link_row));
    }

  {
    AdwActionRow *folder_row = ADW_ACTION_ROW (adw_action_row_new ());
    adw_preferences_row_set_title (ADW_PREFERENCES_ROW (folder_row), _("Open folder"));
    gtk_list_box_row_set_activatable (GTK_LIST_BOX_ROW (folder_row), TRUE);
    adw_action_row_add_suffix (folder_row, gtk_image_new_from_icon_name ("folder-symbolic"));
    g_signal_connect (folder_row, "activated", G_CALLBACK (on_details_open_folder_activated), d);
    adw_preferences_group_add (actions_group, GTK_WIDGET (folder_row));
  }

  /* Details group with full metadata. */
  AdwPreferencesGroup *info_group = ADW_PREFERENCES_GROUP (adw_preferences_group_new ());
  adw_preferences_group_set_title (info_group, _("Details"));
  adw_preferences_page_add (pref_page, info_group);

  const char *provider = (file->provider != NULL && *file->provider != '\0')
                           ? file->provider
                           : (file->project_id != NULL && *file->project_id != '\0'
                                ? (is_cf ? "CurseForge" : "Modrinth") : _("Local"));
  add_detail_info_row (info_group, _("Provider"), provider);
  add_detail_info_row (info_group, _("Version"),
                       (file->version_name != NULL && *file->version_name != '\0')
                         ? file->version_name : file->local_version);
  add_detail_info_row (info_group, _("Authors"), file->authors);
  add_detail_info_row (info_group, _("License"), file->license);
  add_detail_info_row (info_group, _("Description"), file->description);

  if (file->size > 0 && file->filename != NULL)
    {
      g_autofree char *size_str = g_format_size (file->size);
      g_autofree char *file_val = g_strdup_printf ("%s (%s)", file->filename, size_str);
      add_detail_info_row (info_group, _("File"), file_val);
    }
  else
    {
      add_detail_info_row (info_group, _("File"), file->filename);
    }

  if (file->required_dependencies != NULL && file->required_dependencies->len > 0)
    {
      g_autoptr (GString) deps = g_string_new (NULL);
      for (guint i = 0; i < file->required_dependencies->len; i++)
        {
          const char *dep = g_ptr_array_index (file->required_dependencies, i);
          if (dep == NULL || *dep == '\0')
            continue;
          const char *tab = strchr (dep, '\t');
          g_autofree char *dep_id = tab != NULL ? g_strndup (dep, (gsize) (tab - dep)) : g_strdup (dep);
          if (deps->len > 0)
            g_string_append (deps, ", ");
          g_string_append (deps, dep_id);
        }
      if (deps->len > 0)
        add_detail_info_row (info_group, _("Dependencies"), deps->str);
    }

  /* Destructive delete group at the bottom. */
  AdwPreferencesGroup *danger_group = ADW_PREFERENCES_GROUP (adw_preferences_group_new ());
  adw_preferences_page_add (pref_page, danger_group);

  AdwButtonRow *delete_row = ADW_BUTTON_ROW (adw_button_row_new ());
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (delete_row), _("Delete"));
  gtk_widget_add_css_class (GTK_WIDGET (delete_row), "destructive-action");
  g_signal_connect (delete_row, "activated", G_CALLBACK (on_details_delete_activated), d);
  adw_preferences_group_add (danger_group, GTK_WIDGET (delete_row));

  adw_dialog_present (dialog, GTK_WIDGET (self));
}

static void
on_installed_list_activate (GtkListView *list G_GNUC_UNUSED,
                            guint position,
                            gpointer user_data)
{
  NuvashaLauncherContentPage *self = NUVASHALAUNCHER_CONTENT_PAGE (user_data);
  if (self == NULL || self->installed.filter_model == NULL)
    return;
  g_autoptr (ContentFileRowItem) item =
    g_list_model_get_item (G_LIST_MODEL (self->installed.filter_model), position);
  if (item != NULL && item->file != NULL)
    open_installed_file_dialog (self, item->file);
}

static void
installed_factory_setup (GtkSignalListItemFactory *factory G_GNUC_UNUSED,
                         GtkListItem *list_item,
                         gpointer user_data)
{
  NuvashaLauncherContentPage *self = NUVASHALAUNCHER_CONTENT_PAGE (user_data);
  InstalledRowWidgets *rw = g_new0 (InstalledRowWidgets, 1);
  rw->page = self;
  g_object_add_weak_pointer (G_OBJECT (self), (gpointer *) &rw->page);

  AdwClamp *clamp = ADW_CLAMP (adw_clamp_new ());
  adw_clamp_set_maximum_size (clamp, 800);
  gtk_widget_set_hexpand (GTK_WIDGET (clamp), TRUE);

  GtkBox *card = GTK_BOX (gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12));
  gtk_widget_add_css_class (GTK_WIDGET (card), "card");
  gtk_widget_add_css_class (GTK_WIDGET (card), "nuvashalauncher-virtual-row");
  gtk_widget_add_css_class (GTK_WIDGET (card), "nuvashalauncher-content-file-row");
  gtk_widget_set_hexpand (GTK_WIDGET (card), TRUE);

  rw->icon = nuvashalauncher_icon_widget_new_pack_placeholder ();
  gtk_widget_set_valign (rw->icon, GTK_ALIGN_CENTER);
  gtk_box_append (card, rw->icon);

  GtkBox *labels = GTK_BOX (gtk_box_new (GTK_ORIENTATION_VERTICAL, 2));
  gtk_widget_set_hexpand (GTK_WIDGET (labels), TRUE);
  gtk_widget_set_valign (GTK_WIDGET (labels), GTK_ALIGN_CENTER);

  rw->title = GTK_LABEL (gtk_label_new (NULL));
  gtk_label_set_xalign (rw->title, 0.0f);
  gtk_label_set_ellipsize (rw->title, PANGO_ELLIPSIZE_END);
  gtk_widget_add_css_class (GTK_WIDGET (rw->title), "heading");

  rw->subtitle = GTK_LABEL (gtk_label_new (NULL));
  gtk_label_set_xalign (rw->subtitle, 0.0f);
  gtk_label_set_lines (rw->subtitle, 2);
  gtk_label_set_wrap (rw->subtitle, TRUE);
  gtk_label_set_wrap_mode (rw->subtitle, PANGO_WRAP_WORD_CHAR);
  gtk_label_set_ellipsize (rw->subtitle, PANGO_ELLIPSIZE_END);
  gtk_widget_add_css_class (GTK_WIDGET (rw->subtitle), "caption");
  gtk_widget_add_css_class (GTK_WIDGET (rw->subtitle), "dim-label");

  gtk_box_append (labels, GTK_WIDGET (rw->title));
  gtk_box_append (labels, GTK_WIDGET (rw->subtitle));
  gtk_box_append (card, GTK_WIDGET (labels));

  if (self->type == NUVASHALAUNCHER_CONTENT_MOD)
    {
      rw->disabled_badge = gtk_label_new (_("Disabled"));
      gtk_widget_add_css_class (rw->disabled_badge, "caption");
      gtk_widget_add_css_class (rw->disabled_badge, "dim-label");
      gtk_widget_set_valign (rw->disabled_badge, GTK_ALIGN_CENTER);
      gtk_widget_set_visible (rw->disabled_badge, FALSE);
      gtk_box_append (card, rw->disabled_badge);
    }

  GtkWidget *chevron = gtk_image_new_from_icon_name ("go-next-symbolic");
  gtk_widget_add_css_class (chevron, "dim-label");
  gtk_widget_set_valign (chevron, GTK_ALIGN_CENTER);
  gtk_box_append (card, chevron);

  adw_clamp_set_child (clamp, GTK_WIDGET (card));
  gtk_list_item_set_child (list_item, GTK_WIDGET (clamp));
  gtk_list_item_set_activatable (list_item, TRUE);
  g_object_set_data_full (G_OBJECT (list_item), "nuvashalauncher-installed-rw",
                          rw, installed_row_widgets_free);
}

static void
installed_factory_bind (GtkSignalListItemFactory *factory G_GNUC_UNUSED,
                        GtkListItem *list_item,
                        gpointer user_data G_GNUC_UNUSED)
{
  InstalledRowWidgets *rw =
    g_object_get_data (G_OBJECT (list_item), "nuvashalauncher-installed-rw");
  ContentFileRowItem *item = gtk_list_item_get_item (list_item);

  if (rw == NULL || item == NULL || item->file == NULL)
    return;

  rw->item = g_object_ref (item);
  rw->changed_handler = g_signal_connect (item, "changed",
                                          G_CALLBACK (on_file_item_changed), rw);
  rw->icon_bound = FALSE;
  g_clear_pointer (&rw->bound_icon_source, g_free);
  sync_installed_row (rw);
}

static void
installed_factory_unbind (GtkSignalListItemFactory *factory G_GNUC_UNUSED,
                          GtkListItem *list_item,
                          gpointer user_data G_GNUC_UNUSED)
{
  InstalledRowWidgets *rw =
    g_object_get_data (G_OBJECT (list_item), "nuvashalauncher-installed-rw");
  if (rw == NULL)
    return;

  g_cancellable_cancel (rw->icon_cancellable);
  g_clear_object (&rw->icon_cancellable);
  g_clear_pointer (&rw->bound_icon_source, g_free);
  rw->icon_bound = FALSE;
  nuvashalauncher_icon_widget_clear (rw->icon);
  g_clear_signal_handler (&rw->changed_handler, rw->item);
  g_clear_object (&rw->item);
}

GtkListView *
nuvashalauncher_content_page_create_installed_list_view (
  NuvashaLauncherContentPage *self)
{
  self->installed.store = g_list_store_new (content_file_row_item_get_type ());
  self->installed.filter =
    gtk_custom_filter_new (installed_filter_match, self, NULL);
  self->installed.filter_model = gtk_filter_list_model_new (
    G_LIST_MODEL (g_object_ref (self->installed.store)),
    GTK_FILTER (g_object_ref (self->installed.filter)));
  g_autoptr (GtkNoSelection) selection = gtk_no_selection_new (
    G_LIST_MODEL (g_object_ref (self->installed.filter_model)));
  g_autoptr (GtkListItemFactory) factory = gtk_signal_list_item_factory_new ();

  g_signal_connect_object (factory, "setup",
                           G_CALLBACK (installed_factory_setup), self, 0);
  g_signal_connect_object (factory, "bind",
                           G_CALLBACK (installed_factory_bind), self, 0);
  g_signal_connect_object (factory, "unbind",
                           G_CALLBACK (installed_factory_unbind), self, 0);

  GtkWidget *list = gtk_list_view_new (
    GTK_SELECTION_MODEL (g_steal_pointer (&selection)),
    g_steal_pointer (&factory));
  gtk_widget_add_css_class (list, "nuvashalauncher-virtual-list");
  gtk_list_view_set_single_click_activate (GTK_LIST_VIEW (list), TRUE);
  g_signal_connect_object (list, "activate",
                           G_CALLBACK (on_installed_list_activate), self, 0);
  return GTK_LIST_VIEW (list);
}

void
nuvashalauncher_content_page_clear_installed_items (NuvashaLauncherContentPage *self)
{
  if (self == NULL)
    return;

  if (self->installed.items != NULL)
    g_hash_table_remove_all (self->installed.items);

  if (self->installed.store != NULL)
    {
      guint n = g_list_model_get_n_items (G_LIST_MODEL (self->installed.store));
      for (guint i = 0; i < n; i++)
        {
          g_autoptr (ContentFileRowItem) item =
            g_list_model_get_item (G_LIST_MODEL (self->installed.store), i);
          if (item != NULL)
            item->file = NULL;
        }
      g_list_store_remove_all (self->installed.store);
    }
}

void
nuvashalauncher_content_page_populate_installed_items (NuvashaLauncherContentPage *self)
{
  if (self == NULL)
    return;

  nuvashalauncher_content_page_clear_installed_items (self);

  if (self->installed.items == NULL)
    self->installed.items =
      g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);

  if (self->installed.files == NULL || self->installed.files->len == 0)
    {
      installed_filter_rows (self);
      return;
    }

  g_autoptr (GPtrArray) batch = g_ptr_array_new_with_free_func (g_object_unref);
  for (guint i = 0; i < self->installed.files->len; i++)
    {
      NuvashaLauncherContentFile *file = g_ptr_array_index (self->installed.files, i);
      nuvashalauncher_content_file_refresh_search_key (file);
      ContentFileRowItem *item = content_file_row_item_new (file);
      g_ptr_array_add (batch, item);
      if (file->path != NULL)
        g_hash_table_insert (self->installed.items, g_strdup (file->path), item);
    }

  if (self->installed.store != NULL && batch->len > 0)
    g_list_store_splice (self->installed.store, 0, 0, batch->pdata, batch->len);

  installed_filter_rows (self);
}

void
nuvashalauncher_content_page_remove_installed_item (NuvashaLauncherContentPage *self,
                                                    const char *path)
{
  if (self == NULL || path == NULL || self->installed.items == NULL)
    return;

  ContentFileRowItem *item = g_hash_table_lookup (self->installed.items, path);
  if (item == NULL)
    return;

  g_object_ref (item);
  item->file = NULL;
  g_hash_table_remove (self->installed.items, path);

  if (self->installed.store != NULL)
    {
      guint pos = 0;
      if (g_list_store_find (self->installed.store, item, &pos))
        g_list_store_remove (self->installed.store, pos);
    }
  g_object_unref (item);
}

void
nuvashalauncher_content_page_refresh_file (NuvashaLauncherContentPage *self,
                                           NuvashaLauncherContentFile *file)
{
  if (self == NULL || file == NULL)
    return;

  nuvashalauncher_content_file_refresh_search_key (file);

  ContentFileRowItem *item =
    self->installed.items != NULL && file->path != NULL
      ? g_hash_table_lookup (self->installed.items, file->path)
      : NULL;

  if (item != NULL)
    g_signal_emit (item, file_item_signals[FILE_ITEM_SIGNAL_CHANGED], 0);

  if (self->installed.search_needle != NULL &&
      *self->installed.search_needle != '\0' &&
      self->installed.filter != NULL)
    gtk_filter_changed (GTK_FILTER (self->installed.filter),
                        GTK_FILTER_CHANGE_DIFFERENT);
}
