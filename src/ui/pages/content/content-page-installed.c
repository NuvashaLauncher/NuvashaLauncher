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
  GtkSwitch *mod_switch;
  GtkButton *trash;
  ContentFileRowItem *item;
  gulong changed_handler;
  gulong switch_handler;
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

  if (rw->mod_switch != NULL)
    {
      g_signal_handler_block (rw->mod_switch, rw->switch_handler);
      gtk_switch_set_active (rw->mod_switch, file->enabled);
      g_signal_handler_unblock (rw->mod_switch, rw->switch_handler);
      gtk_widget_set_tooltip_text (GTK_WIDGET (rw->mod_switch),
                                   file->enabled ? _("Disable") : _("Enable"));
    }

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

static char *
canonical_mod_key (const char *filename)
{
  if (filename == NULL)
    return NULL;

  gsize len = strlen (filename);
  gsize suffix_len = strlen (NUVASHALAUNCHER_CONTENT_DISABLED_SUFFIX);

  if (len > suffix_len &&
      g_str_has_suffix (filename, NUVASHALAUNCHER_CONTENT_DISABLED_SUFFIX))
    return g_strndup (filename, len - suffix_len);

  return g_strdup (filename);
}

static GHashTable *
auto_disabled_map (NuvashaLauncherContentPage *self)
{
  if (self->installed.auto_disabled == NULL)
    self->installed.auto_disabled = g_hash_table_new_full (
      g_str_hash, g_str_equal, g_free, (GDestroyNotify) g_ptr_array_unref);

  return self->installed.auto_disabled;
}

static gboolean
on_mod_toggled (GtkSwitch *sw G_GNUC_UNUSED, gboolean state G_GNUC_UNUSED,
                gpointer user_data)
{
  InstalledRowWidgets *rw = user_data;
  NuvashaLauncherContentPage *self = rw->page;
  NuvashaLauncherContentFile *file = rw->item != NULL ? rw->item->file : NULL;

  if (self == NULL || file == NULL ||
      !nuvashalauncher_content_page_toggle_file (self, file))
    {
      if (rw->mod_switch != NULL && file != NULL)
        {
          g_signal_handler_block (rw->mod_switch, rw->switch_handler);
          gtk_switch_set_active (rw->mod_switch, file->enabled);
          g_signal_handler_unblock (rw->mod_switch, rw->switch_handler);
        }
      return TRUE;
    }

  if (!file->enabled)
    {
      g_autoptr (NuvashaLauncherSettings) settings = nuvashalauncher_settings_new ();

      if (nuvashalauncher_settings_get_disable_dependents (settings))
        {
          g_autoptr (GPtrArray) deps =
            nuvashalauncher_content_page_find_dependents (self, file);
          g_autoptr (GPtrArray) disabled_names =
            g_ptr_array_new_with_free_func (g_free);

          for (guint i = 0; i < deps->len; i++)
            {
              NuvashaLauncherContentFile *dep = g_ptr_array_index (deps, i);

              if (!dep->enabled)
                continue;

              if (!nuvashalauncher_content_page_toggle_file (self, dep))
                continue;

              if (dep->filename != NULL)
                g_ptr_array_add (disabled_names, canonical_mod_key (dep->filename));
            }

          if (disabled_names->len > 0 && file->filename != NULL)
            g_hash_table_replace (auto_disabled_map (self),
                                  canonical_mod_key (file->filename),
                                  g_steal_pointer (&disabled_names));
        }
    }
  else if (file->filename != NULL)
    {
      GHashTable *map = self->installed.auto_disabled;
      g_autofree char *provider_key = canonical_mod_key (file->filename);
      GPtrArray *disabled_names = map != NULL && provider_key != NULL
                                    ? g_hash_table_lookup (map, provider_key)
                                    : NULL;

      if (disabled_names != NULL && self->installed.files != NULL)
        {
          for (guint i = 0; i < disabled_names->len; i++)
            {
              const char *dep_key = g_ptr_array_index (disabled_names, i);

              for (guint j = 0; j < self->installed.files->len; j++)
                {
                  NuvashaLauncherContentFile *dep =
                    g_ptr_array_index (self->installed.files, j);
                  g_autofree char *cand_key = canonical_mod_key (dep->filename);

                  if (g_strcmp0 (cand_key, dep_key) == 0 && !dep->enabled)
                    {
                      nuvashalauncher_content_page_toggle_file (self, dep);
                      break;
                    }
                }
            }
          g_hash_table_remove (map, provider_key);
        }
    }

  show_toast (self, file->enabled ? _("Enabled") : _("Disabled"));

  return FALSE;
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

static void
on_installed_row_trash_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  InstalledRowWidgets *rw = user_data;
  if (rw->page != NULL && rw->item != NULL && rw->item->file != NULL)
    nuvashalauncher_content_page_delete_file (rw->page, rw->item->file);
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
      rw->mod_switch = GTK_SWITCH (gtk_switch_new ());
      gtk_widget_set_valign (GTK_WIDGET (rw->mod_switch), GTK_ALIGN_CENTER);
      gtk_accessible_update_property (GTK_ACCESSIBLE (rw->mod_switch),
                                      GTK_ACCESSIBLE_PROPERTY_LABEL,
                                      _("Enabled"), -1);
      rw->switch_handler = g_signal_connect (rw->mod_switch, "state-set",
                                             G_CALLBACK (on_mod_toggled), rw);
      gtk_box_append (card, GTK_WIDGET (rw->mod_switch));
    }

  rw->trash = GTK_BUTTON (gtk_button_new_from_icon_name ("edit-delete-symbolic"));
  nuvashalauncher_ui_prepare_icon_button (GTK_WIDGET (rw->trash), _("Delete"));
  gtk_widget_set_focus_on_click (GTK_WIDGET (rw->trash), FALSE);
  gtk_widget_set_valign (GTK_WIDGET (rw->trash), GTK_ALIGN_CENTER);
  g_signal_connect (rw->trash, "clicked",
                    G_CALLBACK (on_installed_row_trash_clicked), rw);
  gtk_box_append (card, GTK_WIDGET (rw->trash));

  adw_clamp_set_child (clamp, GTK_WIDGET (card));
  gtk_list_item_set_child (list_item, GTK_WIDGET (clamp));
  gtk_list_item_set_activatable (list_item, FALSE);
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
  gtk_list_view_set_single_click_activate (GTK_LIST_VIEW (list), FALSE);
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
