/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "content-page-private.h"
#include "curseforge/curseforge.h"
#include "content/content-files-private.h"
#include "util/json.h"
#include <json-glib/json-glib.h>
#include "widgets/filter-entry.h"
#include "util/fs.h"
#include "util/i18n.h"
#include <unistd.h>

typedef struct {
  NuvashaLauncherContentPage *page;
  char *temporary;
  char *destination;
} FileImport;

static void
copy_finished (GObject *source, GAsyncResult *result, gpointer user_data)
{
  FileImport *import = user_data;
  NuvashaLauncherContentPage *self = import->page;
  g_autoptr (GError) error = NULL;

  if (nuvashalauncher_fs_copy_finish (G_FILE (source), result, &error) &&
      content_page_can_edit (self) &&
      nuvashalauncher_fs_rename_new (import->temporary, import->destination, &error))
    rescan_installed (self);
  else
    {
      nuvashalauncher_fs_unlink (import->temporary, NULL);
      if (error != NULL)
        show_error (self, _("The file could not be installed"), error);
    }

  nuvashalauncher_instance_track_file_change (self->instance, FALSE);
  g_object_unref (self);
  g_free (import->temporary);
  g_free (import->destination);
  g_free (import);
}

static void
file_chosen (GObject *source, GAsyncResult *result, gpointer user_data)
{
  g_autoptr (NuvashaLauncherContentPage) self = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GFile) file = gtk_file_dialog_open_finish (GTK_FILE_DIALOG (source), result, &error);

  if (gtk_widget_get_root (GTK_WIDGET (self)) == NULL)
    return;
  if (file == NULL)
    {
      if (!g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
        show_error (self, _("Could not open file"), error);
      return;
    }
  if (!content_page_can_edit (self))
    return;

  g_autofree char *name = g_file_get_basename (file);
  const char *extension = nuvashalauncher_content_type_extension (self->type);
  if (name == NULL || !g_str_has_suffix (name, extension))
    {
      g_autofree char *message = g_strdup_printf (_("Choose a %s file."), extension);
      show_toast (self, message);
      return;
    }

  /* Only publish a complete file. A name collision must never replace an install. */
  char *temporary = NULL;
  int fd = -1;
  if (nuvashalauncher_content_ensure_folder (self->folder, &error))
    fd = nuvashalauncher_fs_open_temporary_file (self->folder, ".import-XXXXXX", &temporary, &error);
  if (fd < 0)
    {
      show_error (self, _("The file could not be installed"), error);
      return;
    }
  close (fd);

  FileImport *import = g_new0 (FileImport, 1);
  import->page = g_object_ref (self);
  import->temporary = temporary;
  import->destination = g_build_filename (self->folder, name, NULL);
  g_autoptr (GFile) target = g_file_new_for_path (temporary);
  nuvashalauncher_instance_track_file_change (self->instance, TRUE);
  nuvashalauncher_fs_copy_async (file, target, G_FILE_COPY_OVERWRITE, G_PRIORITY_DEFAULT,
                                 NULL, NULL, NULL, copy_finished, import);
}

static void
add_file (NuvashaLauncherContentPage *self)
{
  g_autoptr (GtkFileDialog) dialog = gtk_file_dialog_new ();
  g_autoptr (GtkFileFilter) filter = gtk_file_filter_new ();
  const char *extension = nuvashalauncher_content_type_extension (self->type);
  g_autofree char *pattern = g_strconcat ("*", extension, NULL);
  gtk_file_filter_add_pattern (filter, pattern);
  gtk_file_filter_set_name (filter, pattern);
  g_autoptr (GListStore) filters = g_list_store_new (GTK_TYPE_FILE_FILTER);
  g_list_store_append (filters, filter);
  gtk_file_dialog_set_filters (dialog, G_LIST_MODEL (filters));
  gtk_file_dialog_set_default_filter (dialog, filter);
  gtk_file_dialog_set_title (dialog, _("Add from File"));
  gtk_file_dialog_set_modal (dialog, FALSE);
  gtk_file_dialog_open (dialog, NULL, NULL, file_chosen, g_object_ref (self));
}

static void
bulk_chosen (GObject *source, GAsyncResult *result, gpointer user_data)
{
  g_autoptr (NuvashaLauncherContentPage) self = user_data;
  const char *response = adw_alert_dialog_choose_finish (ADW_ALERT_DIALOG (source), result);
  if ((g_strcmp0 (response, "enable") != 0 && g_strcmp0 (response, "disable") != 0) ||
      !content_page_can_edit (self))
    return;

  gboolean enable = g_strcmp0 (response, "enable") == 0;
  if (self->installed.files != g_object_get_data (source, "confirmed-files"))
    {
      show_toast (self, _("The mod list changed. Try again."));
      return;
    }
  for (guint i = 0; self->installed.files != NULL && i < self->installed.files->len; i++)
    {
      NuvashaLauncherContentFile *file = g_ptr_array_index (self->installed.files, i);
      if (file->enabled != enable && !nuvashalauncher_content_page_toggle_file (self, file))
        break;
    }
  rescan_installed (self);
}

static void
confirm_bulk (NuvashaLauncherContentPage *self, gboolean enable)
{
  const char *id = enable ? "enable" : "disable";
  AdwAlertDialog *dialog = ADW_ALERT_DIALOG (adw_alert_dialog_new (
    enable ? _("Enable all mods?") : _("Disable all mods?"), NULL));
  g_object_set_data_full (G_OBJECT (dialog), "confirmed-files",
                          g_ptr_array_ref (self->installed.files), (GDestroyNotify) g_ptr_array_unref);
  adw_alert_dialog_add_response (dialog, "cancel", _("Cancel"));
  adw_alert_dialog_add_response (dialog, id, enable ? _("Enable All") : _("Disable All"));
  adw_alert_dialog_set_default_response (dialog, "cancel");
  adw_alert_dialog_set_close_response (dialog, "cancel");
  adw_alert_dialog_choose (dialog, GTK_WIDGET (self), NULL, bulk_chosen, g_object_ref (self));
}

static const char *
mod_name (NuvashaLauncherContentFile *file)
{
  return file->project_name && *file->project_name ? file->project_name : file->filename;
}

typedef struct {
  guint section;
  char *id;
  char *range;
  GPtrArray *mods;
} DependencyGroup;

static void
dependency_group_free (gpointer data)
{
  DependencyGroup *group = data;
  g_free (group->id);
  g_free (group->range);
  g_ptr_array_unref (group->mods);
  g_free (group);
}

static void
add_connector_aliases (NuvashaLauncherContentPage *self, GHashTable *providers)
{
  NuvashaLauncherContentFile *connector = g_hash_table_lookup (providers, "u58R1TMW");
  if (!connector || !connector->enabled || g_strcmp0 (self->loader, "forge") != 0)
    return;

  g_autofree char *instance = g_path_get_dirname (self->folder);
  g_autofree char *path = g_build_filename (instance, "config", "connector.json", NULL);
  g_autoptr (JsonParser) parser = json_parser_new ();
  JsonObject *aliases = NULL;
  if (json_parser_load_from_file (parser, path, NULL))
    {
      JsonNode *root = json_parser_get_root (parser);
      if (root && JSON_NODE_HOLDS_OBJECT (root))
        aliases = nuvashalauncher_json_object_get_object (json_node_get_object (root), "globalModAliases");
    }

  /* Connector exposes Forge IDs with underscores replaced by hyphens.
   * Prefer exact declarations over generated aliases. */
  for (guint i = 0; i < self->installed.files->len; i++)
    {
      NuvashaLauncherContentFile *file = g_ptr_array_index (self->installed.files, i);
      const char *id = file->local_id;
      if (!id || !*id || g_hash_table_lookup (providers, id) != file)
        continue;
      g_autofree char *normalized = g_strdelimit (g_strdup (id), "_", '-');
      g_autofree char *configured = aliases ? nuvashalauncher_json_object_dup_string (aliases, id) : NULL;
      if (!g_hash_table_contains (providers, normalized))
        g_hash_table_insert (providers, g_steal_pointer (&normalized), file);
      if (configured && *configured && !g_hash_table_contains (providers, configured))
        g_hash_table_insert (providers, g_steal_pointer (&configured), file);
    }
}

static NuvashaLauncherContentFile *
fabric_loader_provider (NuvashaLauncherContentPage *self)
{
  if (g_strcmp0 (self->loader, "fabric") != 0 || !self->instance)
    return NULL;
  g_autofree char *version = NULL;
  g_object_get (self->instance, "loader-version", &version, NULL);
  if (!version || !*version || strchr (version, '/') || strstr (version, ".."))
    return NULL;

  g_autofree char *name = g_strdup_printf ("fabric-loader-%s.jar", version);
  g_autoptr (NuvashaLauncherContentFile) file = g_new0 (NuvashaLauncherContentFile, 1);
  file->path = g_build_filename (g_get_user_data_dir (), "nuvashalauncher", "libraries",
                                 "net", "fabricmc", "fabric-loader", version, name, NULL);
  file->filename = g_strdup (name);
  file->enabled = TRUE;
  nuvashalauncher_content_apply_local_metadata (file, NUVASHALAUNCHER_CONTENT_MOD);
  if (g_strcmp0 (file->local_id, "fabricloader") != 0)
    return NULL;
  return g_steal_pointer (&file);
}

static void
check_dependencies (NuvashaLauncherContentPage *self)
{
  if (self->installed.identifying)
    {
      show_toast (self, _("Some mod details are still loading. Check again shortly."));
      return;
    }

  GPtrArray *files = self->installed.files;
  g_autoptr (NuvashaLauncherContentFile) loader = fabric_loader_provider (self);
  g_autoptr (GHashTable) providers = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  for (guint i = 0; files != NULL && i < files->len; i++)
    {
      NuvashaLauncherContentFile *file = g_ptr_array_index (files, i);
      guint aliases = file->provided_ids ? file->provided_ids->len : 0;
      for (guint j = 0; j < aliases + 2; j++)
        {
          const char *id = j == 0 ? file->local_id : j == 1 ? file->project_id :
                           g_ptr_array_index (file->provided_ids, j - 2);
          if (id && *id && (file->enabled || !g_hash_table_contains (providers, id)))
            {
              g_hash_table_insert (providers, g_strdup (id), file);
              g_autofree char *lower = g_ascii_strdown (id, -1);
              if (file->enabled || !g_hash_table_contains (providers, lower))
                g_hash_table_insert (providers, g_steal_pointer (&lower), file);
            }
        }
    }

  add_connector_aliases (self, providers);
  for (guint i = 0; loader && i < loader->provided_ids->len; i++)
    {
      const char *id = g_ptr_array_index (loader->provided_ids, i);
      NuvashaLauncherContentFile *existing = g_hash_table_lookup (providers, id);
      if (!existing || !existing->enabled)
        g_hash_table_insert (providers, g_strdup (id), loader);
    }

  enum { UNMATCHED, WRONG_VERSION, DISABLED, CONFLICT, INSTALLED };
  const char *titles[] = { _("Missing"), _("Wrong Version"), _("Disabled"),
                           _("Conflicts"), _("Installed") };
  AdwPreferencesGroup *sections[G_N_ELEMENTS (titles)] = { NULL };
  g_autoptr (GHashTable) dependencies = g_hash_table_new_full (g_str_hash, g_str_equal, g_free,
                                                        dependency_group_free);
  g_autoptr (GPtrArray) order = g_ptr_array_new ();
  for (guint i = 0; files != NULL && i < files->len; i++)
    {
      NuvashaLauncherContentFile *file = g_ptr_array_index (files, i);
      if (!file->enabled)
        continue;
      GPtrArray *groups[] = { file->required_dependencies, file->incompatible_dependencies };
      for (guint group = 0; group < G_N_ELEMENTS (groups); group++)
        for (guint j = 0; groups[group] != NULL && j < groups[group]->len; j++)
          {
            const char *raw = g_ptr_array_index (groups[group], j);
            if (!raw || !*raw)
              continue;
            const char *tab = strchr (raw, '\t');
            g_autofree char *id_copy = tab != NULL ? g_strndup (raw, (gsize) (tab - raw)) : NULL;
            const char *id = id_copy != NULL ? id_copy : raw;
            const char *range = tab != NULL && tab[1] != '\0' ? tab + 1 : NULL;
            if (!*id)
              continue;
            NuvashaLauncherContentFile *provider = g_hash_table_lookup (providers, id);
            if (provider == NULL)
              {
                g_autofree char *lower_id = g_ascii_strdown (id, -1);
                provider = g_hash_table_lookup (providers, lower_id);
              }
            if (provider == file || (group == 1 && (!provider || !provider->enabled)))
              continue;
            gboolean wrong_version =
              group == 0 && provider != NULL && provider->enabled &&
              g_strcmp0 (provider->local_id, id) == 0 &&
              range != NULL && provider->local_version != NULL &&
              *provider->local_version != '\0' &&
              !nuvashalauncher_content_version_satisfies (provider->local_version, range);
            guint section = group == 1 ? CONFLICT : !provider ? UNMATCHED :
                            wrong_version ? WRONG_VERSION :
                            provider->enabled ? INSTALLED : DISABLED;
            /* Local and Modrinth IDs can refer to the same installed file. */
            g_autofree char *key = wrong_version
              ? g_strdup_printf ("%u:%s:%s", section, provider->filename, range)
              : g_strdup_printf ("%u:%s", section, provider ? provider->filename : id);
            DependencyGroup *entry = g_hash_table_lookup (dependencies, key);
            if (!entry)
              {
                entry = g_new0 (DependencyGroup, 1);
                entry->section = section;
                entry->id = g_strdup (id);
                entry->range = g_strdup (range);
                entry->mods = g_ptr_array_new ();
                g_hash_table_insert (dependencies, g_steal_pointer (&key), entry);
                g_ptr_array_add (order, entry);
              }
            if (!g_ptr_array_find (entry->mods, file, NULL))
              g_ptr_array_add (entry->mods, file);
          }
    }

  if (!order->len)
    {
      show_toast (self, _("No required dependencies or conflicts listed."));
      return;
    }

  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 16);
  for (guint i = 0; i < order->len; i++)
    {
      DependencyGroup *entry = g_ptr_array_index (order, i);
      guint section = entry->section;
      const char *id = entry->id;
      GPtrArray *mods = entry->mods;
      NuvashaLauncherContentFile *provider = g_hash_table_lookup (providers, id);
      if (!sections[section])
        sections[section] = ADW_PREFERENCES_GROUP (adw_preferences_group_new ());
      g_autoptr (GString) names = g_string_new (NULL);
      for (guint j = 0; j < mods->len; j++)
        {
          if (j)
            g_string_append (names, ", ");
          g_string_append (names, mod_name (g_ptr_array_index (mods, j)));
        }
      const char *name = provider ? mod_name (provider) :
                         g_hash_table_lookup (self->browse.model->project_titles, id);
      g_autofree char *subtitle = section == CONFLICT
        ? g_strdup_printf (_("Conflicts with %s"), names->str)
        : section == WRONG_VERSION
            ? g_strdup_printf (_("Needs %s, installed %s (required by %s)"),
                               entry->range, provider->local_version, names->str)
            : g_strdup_printf (_("Required by %s"), names->str);
      AdwActionRow *row = ADW_ACTION_ROW (adw_action_row_new ());
      adw_preferences_row_set_use_markup (ADW_PREFERENCES_ROW (row), FALSE);
      adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row), name && *name ? name : id);
      adw_action_row_set_subtitle (row, subtitle);
      adw_preferences_group_add (sections[section], GTK_WIDGET (row));
    }
  for (guint i = 0; i < G_N_ELEMENTS (sections); i++)
    if (sections[i])
      {
        adw_preferences_group_set_title (sections[i], titles[i]);
        gtk_box_append (GTK_BOX (box), GTK_WIDGET (sections[i]));
      }

  GtkScrolledWindow *scroll = GTK_SCROLLED_WINDOW (gtk_scrolled_window_new ());
  gtk_scrolled_window_set_policy (scroll, GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_max_content_height (scroll, 360);
  gtk_scrolled_window_set_propagate_natural_height (scroll, TRUE);
  gtk_scrolled_window_set_child (scroll, box);
  AdwAlertDialog *dialog = ADW_ALERT_DIALOG (adw_alert_dialog_new (_("Check Dependencies"), NULL));
  adw_alert_dialog_set_extra_child (dialog, GTK_WIDGET (scroll));
  adw_alert_dialog_add_response (dialog, "close", _("Close"));
  adw_dialog_present (ADW_DIALOG (dialog), GTK_WIDGET (self));
}

static void start_switch_to_curseforge (NuvashaLauncherContentPage *self);
static void start_switch_to_modrinth (NuvashaLauncherContentPage *self);

static void
activate_action (GSimpleAction *action, GVariant *parameter G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherContentPage *self = user_data;
  const char *name = g_action_get_name (G_ACTION (action));

  if (g_str_equal (name, "open-folder"))
    nuvashalauncher_content_page_on_open_folder_clicked (NULL, self);
  else if (g_str_equal (name, "refresh"))
    reload_installed (self);
  else if (g_str_equal (name, "check-dependencies"))
    check_dependencies (self);
  else if (g_str_equal (name, "update"))
    nuvashalauncher_content_page_on_update_all_clicked (NULL, self);
  else if (g_str_equal (name, "switch-curseforge"))
    start_switch_to_curseforge (self);
  else if (g_str_equal (name, "switch-modrinth"))
    start_switch_to_modrinth (self);
  else if (content_page_can_edit (self))
    {
      if (g_str_equal (name, "add"))
        add_file (self);
      else if (self->installed.files != NULL)
        confirm_bulk (self, g_str_equal (name, "enable"));
    }
}

typedef struct {
  NuvashaLauncherContentPage *page;
  GHashTable *by_fingerprint; /* GUINT_TO_POINTER(fp) -> char* path */
  GPtrArray *scanned_names;   /* char* filenames */
  NuvashaLauncherTaskScope *op;
} SwitchCfScan;

static void
switch_cf_scan_free (SwitchCfScan *scan)
{
  if (scan == NULL)
    return;
  if (scan->page != NULL)
    g_object_remove_weak_pointer (G_OBJECT (scan->page), (gpointer *) &scan->page);
  g_clear_pointer (&scan->by_fingerprint, g_hash_table_unref);
  g_clear_pointer (&scan->scanned_names, g_ptr_array_unref);
  g_clear_pointer (&scan->op, nuvashalauncher_task_scope_unref);
  g_free (scan);
}

static void
on_switch_cf_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer user_data)
{
  SwitchCfScan *scan = user_data;
  NuvashaLauncherContentPage *self = scan->page;
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) matches =
    nuvashalauncher_curseforge_fingerprints_finish (result, &error);

  if (self == NULL)
    {
      switch_cf_scan_free (scan);
      return;
    }

  if (matches == NULL)
    {
      if (!nuvashalauncher_error_is_cancelled (error))
        show_error (self, _("Could not scan CurseForge"), error);
      switch_cf_scan_free (scan);
      return;
    }

  g_autoptr (GHashTable) matched_paths =
    g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  guint switched = 0;

  for (guint i = 0; i < matches->len; i++)
    {
      NuvashaLauncherCurseforgeFingerprintMatch *m = g_ptr_array_index (matches, i);
      const char *path = g_hash_table_lookup (scan->by_fingerprint,
                                              GUINT_TO_POINTER (m->fingerprint));
      if (path == NULL || self->installed.files == NULL)
        continue;

      for (guint j = 0; j < self->installed.files->len; j++)
        {
          NuvashaLauncherContentFile *f = g_ptr_array_index (self->installed.files, j);
          if (g_strcmp0 (f->path, path) == 0)
            {
              g_free (f->provider);
              f->provider = g_strdup ("CurseForge");
              g_free (f->project_id);
              f->project_id = g_strdup_printf ("%u", m->mod_id);
              g_free (f->version_id);
              f->version_id = g_strdup_printf ("%u", m->file->file_id);
              queue_persist_identified_file (self, f);
              nuvashalauncher_content_page_refresh_file (self, f);
              g_hash_table_add (matched_paths, g_strdup (f->filename));
              switched++;
              break;
            }
        }
    }

  flush_dirty_index_files (self);

  g_autoptr (GString) missing = g_string_new (NULL);
  guint missing_count = 0;
  for (guint i = 0; i < scan->scanned_names->len; i++)
    {
      const char *fname = g_ptr_array_index (scan->scanned_names, i);
      if (!g_hash_table_contains (matched_paths, fname))
        {
          if (missing_count > 0)
            g_string_append_c (missing, '\n');
          g_string_append_printf (missing, "• %s", fname);
          missing_count++;
        }
    }

  if (missing_count == 0)
    {
      g_autofree char *msg = g_strdup_printf (
        ngettext ("Switched %u item to CurseForge.", "Switched %u items to CurseForge.", switched),
        switched);
      nuvashalauncher_ui_show_toast (GTK_WIDGET (self), GTK_WIDGET (self->toasts), msg);
    }
  else
    {
      g_autofree char *body = g_strdup_printf (
        _("Switched %u item(s) to CurseForge.\n\nCould not find %u item(s) on CurseForge:\n%s"),
        switched, missing_count, missing->str);
      AdwDialog *alert = adw_alert_dialog_new (_("CurseForge Provider Scan"), body);
      adw_alert_dialog_add_response (ADW_ALERT_DIALOG (alert), "close", _("Close"));
      adw_alert_dialog_set_default_response (ADW_ALERT_DIALOG (alert), "close");
      adw_dialog_present (alert, GTK_WIDGET (self));
    }

  switch_cf_scan_free (scan);
}

static void
start_switch_to_curseforge (NuvashaLauncherContentPage *self)
{
  if (self->installed.files == NULL || self->installed.files->len == 0)
    return;

  g_autoptr (GArray) fps = g_array_new (FALSE, FALSE, sizeof (guint32));
  SwitchCfScan *scan = g_new0 (SwitchCfScan, 1);
  scan->page = self;
  g_object_add_weak_pointer (G_OBJECT (self), (gpointer *) &scan->page);
  scan->by_fingerprint = g_hash_table_new_full (g_direct_hash, g_direct_equal, NULL, g_free);
  scan->scanned_names = g_ptr_array_new_with_free_func (g_free);

  for (guint i = 0; i < self->installed.files->len; i++)
    {
      NuvashaLauncherContentFile *f = g_ptr_array_index (self->installed.files, i);
      if (g_strcmp0 (f->provider, "CurseForge") == 0 || f->path == NULL)
        continue;

      guint32 fp = 0;
      if (nuvashalauncher_curseforge_fingerprint_file (f->path, &fp, NULL) && fp != 0)
        {
          g_array_append_val (fps, fp);
          g_hash_table_replace (scan->by_fingerprint, GUINT_TO_POINTER (fp), g_strdup (f->path));
          g_ptr_array_add (scan->scanned_names, g_strdup (f->filename));
        }
    }

  if (fps->len == 0)
    {
      nuvashalauncher_ui_show_toast (GTK_WIDGET (self), GTK_WIDGET (self->toasts),
                                     _("All items are already on CurseForge."));
      switch_cf_scan_free (scan);
      return;
    }

  scan->op = nuvashalauncher_curseforge_fingerprints_async (
    (const guint32 *) fps->data, fps->len, on_switch_cf_ready, scan);
}

typedef struct {
  NuvashaLauncherContentPage *page;
  GHashTable *by_sha1;      /* sha1 -> char* path */
  GPtrArray *scanned_names; /* char* filenames */
  NuvashaLauncherTaskScope *op;
} SwitchMrScan;

static void
switch_mr_scan_free (SwitchMrScan *scan)
{
  if (scan == NULL)
    return;
  if (scan->page != NULL)
    g_object_remove_weak_pointer (G_OBJECT (scan->page), (gpointer *) &scan->page);
  g_clear_pointer (&scan->by_sha1, g_hash_table_unref);
  g_clear_pointer (&scan->scanned_names, g_ptr_array_unref);
  g_clear_pointer (&scan->op, nuvashalauncher_task_scope_unref);
  g_free (scan);
}

static void
on_switch_mr_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer user_data)
{
  SwitchMrScan *scan = user_data;
  NuvashaLauncherContentPage *self = scan->page;
  g_autoptr (GError) error = NULL;
  g_autoptr (GHashTable) matches =
    nuvashalauncher_modrinth_versions_by_hashes_finish (result, &error);

  if (self == NULL)
    {
      switch_mr_scan_free (scan);
      return;
    }

  if (matches == NULL)
    {
      if (!nuvashalauncher_error_is_cancelled (error))
        show_error (self, _("Could not scan Modrinth"), error);
      switch_mr_scan_free (scan);
      return;
    }

  g_autoptr (GHashTable) matched_names =
    g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  guint switched = 0;

  GHashTableIter iter;
  gpointer key = NULL, val = NULL;
  g_hash_table_iter_init (&iter, matches);
  while (g_hash_table_iter_next (&iter, &key, &val))
    {
      const char *sha1 = key;
      NuvashaLauncherModrinthVersion *v = val;
      const char *path = g_hash_table_lookup (scan->by_sha1, sha1);
      if (path == NULL || self->installed.files == NULL)
        continue;

      for (guint j = 0; j < self->installed.files->len; j++)
        {
          NuvashaLauncherContentFile *f = g_ptr_array_index (self->installed.files, j);
          if (g_strcmp0 (f->path, path) == 0)
            {
              g_free (f->provider);
              f->provider = g_strdup ("Modrinth");
              g_free (f->project_id);
              f->project_id = g_strdup (v->project_id);
              g_free (f->version_id);
              f->version_id = g_strdup (v->version_id);
              queue_persist_identified_file (self, f);
              nuvashalauncher_content_page_refresh_file (self, f);
              g_hash_table_add (matched_names, g_strdup (f->filename));
              switched++;
              break;
            }
        }
    }

  flush_dirty_index_files (self);

  g_autoptr (GString) missing = g_string_new (NULL);
  guint missing_count = 0;
  for (guint i = 0; i < scan->scanned_names->len; i++)
    {
      const char *fname = g_ptr_array_index (scan->scanned_names, i);
      if (!g_hash_table_contains (matched_names, fname))
        {
          if (missing_count > 0)
            g_string_append_c (missing, '\n');
          g_string_append_printf (missing, "• %s", fname);
          missing_count++;
        }
    }

  if (missing_count == 0)
    {
      g_autofree char *msg = g_strdup_printf (
        ngettext ("Switched %u item to Modrinth.", "Switched %u items to Modrinth.", switched),
        switched);
      nuvashalauncher_ui_show_toast (GTK_WIDGET (self), GTK_WIDGET (self->toasts), msg);
    }
  else
    {
      g_autofree char *body = g_strdup_printf (
        _("Switched %u item(s) to Modrinth.\n\nCould not find %u item(s) on Modrinth:\n%s"),
        switched, missing_count, missing->str);
      AdwDialog *alert = adw_alert_dialog_new (_("Modrinth Provider Scan"), body);
      adw_alert_dialog_add_response (ADW_ALERT_DIALOG (alert), "close", _("Close"));
      adw_alert_dialog_set_default_response (ADW_ALERT_DIALOG (alert), "close");
      adw_dialog_present (alert, GTK_WIDGET (self));
    }

  switch_mr_scan_free (scan);
}

static void
start_switch_to_modrinth (NuvashaLauncherContentPage *self)
{
  if (self->installed.files == NULL || self->installed.files->len == 0)
    return;

  g_autoptr (GPtrArray) hashes = g_ptr_array_new_with_free_func (g_free);
  SwitchMrScan *scan = g_new0 (SwitchMrScan, 1);
  scan->page = self;
  g_object_add_weak_pointer (G_OBJECT (self), (gpointer *) &scan->page);
  scan->by_sha1 = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);
  scan->scanned_names = g_ptr_array_new_with_free_func (g_free);

  for (guint i = 0; i < self->installed.files->len; i++)
    {
      NuvashaLauncherContentFile *f = g_ptr_array_index (self->installed.files, i);
      if (g_strcmp0 (f->provider, "Modrinth") == 0 || f->sha1 == NULL || f->sha1[0] == '\0')
        continue;

      g_ptr_array_add (hashes, g_strdup (f->sha1));
      g_hash_table_replace (scan->by_sha1, g_strdup (f->sha1), g_strdup (f->path));
      g_ptr_array_add (scan->scanned_names, g_strdup (f->filename));
    }

  if (hashes->len == 0)
    {
      nuvashalauncher_ui_show_toast (GTK_WIDGET (self), GTK_WIDGET (self->toasts),
                                     _("All items are already on Modrinth."));
      switch_mr_scan_free (scan);
      return;
    }

  scan->op = nuvashalauncher_modrinth_versions_by_hashes_async (
    hashes, on_switch_mr_ready, scan);
}

static void
sync_actions (GtkWidget *popover G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherContentPage *self = user_data;
  gboolean any_enabled = FALSE, any_disabled = FALSE, can_update = FALSE;
  gboolean ready = !gtk_widget_get_visible (GTK_WIDGET (self->installed.loading));
  gboolean editable = ready && !self->install_model->updating && self->installed.update_run == NULL;

  for (guint i = 0; self->installed.files != NULL && i < self->installed.files->len; i++)
    {
      NuvashaLauncherContentFile *file = g_ptr_array_index (self->installed.files, i);
      if (file->sha1 != NULL && *file->sha1 != '\0')
        can_update = TRUE;
      if (file->enabled)
        any_enabled = TRUE;
      else
        any_disabled = TRUE;
    }

  GActionMap *map = G_ACTION_MAP (self->installed.actions);
  g_simple_action_set_enabled (G_SIMPLE_ACTION (g_action_map_lookup_action (map, "refresh")), ready);
  g_simple_action_set_enabled (G_SIMPLE_ACTION (g_action_map_lookup_action (map, "update")),
                               editable && can_update);
  g_simple_action_set_enabled (G_SIMPLE_ACTION (g_action_map_lookup_action (map, "add")), editable);
  if (self->type == NUVASHALAUNCHER_CONTENT_MOD)
    {
      g_simple_action_set_enabled (G_SIMPLE_ACTION (g_action_map_lookup_action (map, "enable")),
                                   editable && any_disabled);
      g_simple_action_set_enabled (G_SIMPLE_ACTION (g_action_map_lookup_action (map, "disable")),
                                   editable && any_enabled);
      g_simple_action_set_enabled (G_SIMPLE_ACTION (g_action_map_lookup_action (map, "check-dependencies")),
                                   ready && any_enabled);
    }
}

void
nuvashalauncher_content_page_build_actions (NuvashaLauncherContentPage *self)
{
  const struct {
    const char *name;
    const char *label;
    guint section;
    gboolean mods_only;
  } actions[] = {
    { "add", _("Add from File…"), 0, FALSE },
    { "open-folder", _("Open Folder"), 0, FALSE },
    { "refresh", _("Refresh"), 0, FALSE },
    { "update", _("Check for Updates"), 1, FALSE },
    { "check-dependencies", _("Check Dependencies"), 1, TRUE },
    { "switch-curseforge", _("Switch Provider to CurseForge"), 1, FALSE },
    { "switch-modrinth", _("Switch Provider to Modrinth"), 1, FALSE },
    { "enable", _("Enable All"), 2, TRUE },
    { "disable", _("Disable All"), 2, TRUE },
  };
  g_autoptr (GMenu) menu = g_menu_new ();
  g_autoptr (GSimpleActionGroup) group = g_simple_action_group_new ();
  g_autoptr (GMenu) section = NULL;
  for (guint i = 0; i < G_N_ELEMENTS (actions); i++)
    {
      if (actions[i].mods_only && self->type != NUVASHALAUNCHER_CONTENT_MOD)
        continue;
      if (i == 0 || actions[i].section != actions[i - 1].section)
        {
          g_clear_object (&section);
          section = g_menu_new ();
          g_menu_append_section (menu, NULL, G_MENU_MODEL (section));
        }
      g_autoptr (GSimpleAction) action = g_simple_action_new (actions[i].name, NULL);
      g_signal_connect_object (action, "activate", G_CALLBACK (activate_action), self, 0);
      g_action_map_add_action (G_ACTION_MAP (group), G_ACTION (action));
      g_autofree char *id = g_strconcat ("installed.", actions[i].name, NULL);
      g_menu_append (section, actions[i].label, id);
    }
  GtkWidget *popover = gtk_popover_menu_new_from_model (G_MENU_MODEL (menu));
  self->installed.actions_popover = GTK_POPOVER (popover);
  self->installed.actions = group;
  gtk_widget_insert_action_group (popover, "installed", G_ACTION_GROUP (group));
  g_signal_connect_object (popover, "show", G_CALLBACK (sync_actions), self, 0);
  nuvashalauncher_filter_entry_set_popover (
    NUVASHALAUNCHER_FILTER_ENTRY (self->installed.search_bar),
    GTK_POPOVER (popover), _("Installed actions"));
}
