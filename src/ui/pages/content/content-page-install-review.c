/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "config.h"
#include "content-page-install-private.h"
#include "util/i18n.h"
#include "widgets/ui-feedback.h"
#include "widgets/modrinth-project.h"
#include "content/content-index.h"
#include "curseforge/curseforge.h"
#include "util/task.h"

typedef struct {
  InstallFile *file;
  GtkCheckButton *check;
  AdwExpanderRow *row;
  GPtrArray *dependencies;
  gboolean needed;
  GPtrArray *pinned;
  gboolean possible;
  gboolean wanted;
} Choice;

typedef struct {
  NuvashaLauncherContentPage *page;
  GPtrArray *files;
  Choice *choices;
  guint count;
  GtkCheckButton *all;
  GtkButton *apply;
  GtkLabel *warning;
  gboolean changing;
  gboolean updating;
  gboolean accepted;
  ContentInstallFinishedFunc finished;
  gpointer data;
} Review;

static void
review_free (gpointer data)
{
  Review *review = data;
  if (review->finished)
    review->finished (FALSE, review->data);
  for (guint i = 0; i < review->count; i++)
    {
      g_ptr_array_unref (review->choices[i].dependencies);
      g_ptr_array_unref (review->choices[i].pinned);
    }
  g_free (review->choices);
  g_object_unref (review->page);
  g_free (review);
}

/* Like Prism, use a loose filename match only to suggest an unchecked
 * download. It must never authorize replacing an installed file. */
static char *
filename_key (const char *name)
{
  g_autofree char *base = nuvashalauncher_content_disabled_name (name, TRUE);
  g_autofree char *folded = g_utf8_casefold (base, -1);
  g_autoptr (GString) key = g_string_new (NULL);
  gboolean space = FALSE;
  for (const char *p = folded; *p; p++)
    {
      if (strchr ("-+._", *p) || g_ascii_isdigit (*p) || g_ascii_isspace (*p))
        space = key->len > 0;
      else
        {
          if (space)
            g_string_append_c (key, ' ');
          g_string_append_c (key, *p);
          space = FALSE;
        }
    }
  return g_string_free (g_steal_pointer (&key), FALSE);
}

static const char *
file_title (InstallFile *file)
{
  return file->project_name ? file->project_name : file->filename;
}

static gboolean
same_project (InstallFile *a, InstallFile *b)
{
  return a->project_id && a->is_curseforge == b->is_curseforge &&
         g_strcmp0 (a->project_id, b->project_id) == 0;
}

static gboolean
prepare_choices (Review *review)
{
  GPtrArray *installed = review->page->installed.files;
  g_autoptr (GHashTable) names = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  for (guint i = 0; installed && i < installed->len; i++)
    {
      NuvashaLauncherContentFile *old = g_ptr_array_index (installed, i);
      if (old->filename)
        g_hash_table_add (names, filename_key (old->filename));
    }
  gboolean possible = FALSE;
  for (guint i = 0; i < review->count; i++)
    {
      Choice *choice = &review->choices[i];
      InstallFile *file = g_ptr_array_index (review->files, i);
      choice->file = file;
      choice->dependencies = g_ptr_array_new ();
      choice->pinned = g_ptr_array_new ();
      g_autofree char *key = filename_key (file->filename);
      choice->possible = !file->replaces && !file->selected_target &&
                         g_hash_table_contains (names, key);
      if (!file->replaces && !file->selected_target && file->project_id)
        {
          NuvashaLauncherContentFile *known = installed_project_file (review->page, file->project_id);
          if (known && content_file_is_curseforge (known) == file->is_curseforge)
            choice->possible = TRUE;
        }
      for (guint j = 0; j < i; j++)
        if (same_project (file, review->choices[j].file) ||
            g_str_equal (file->filename, review->choices[j].file->filename))
          choice->possible = TRUE;
      possible |= choice->possible;
    }
  return possible;
}

static char *
link_requirements (Review *review, Choice *child)
{
  g_autoptr (GString) parents = g_string_new (NULL);
  for (guint i = 0; i < review->count; i++)
    {
      Choice *parent = &review->choices[i];
      if (parent == child || parent->file->is_curseforge != child->file->is_curseforge)
        continue;
      GPtrArray *requirements = parent->file->requirements;
      for (guint j = 0; requirements && j < requirements->len; j++)
        {
          NuvashaLauncherCatalogDependency *dep = g_ptr_array_index (requirements, j);
          if (dep->project_id ? g_strcmp0 (dep->project_id, child->file->project_id) != 0 :
              !dep->version_id || g_strcmp0 (dep->version_id, child->file->version_id) != 0)
            continue;
          g_ptr_array_add (parent->dependencies, child);
          if (dep->version_id)
            g_ptr_array_add (parent->pinned, child);
          if (parents->len)
            g_string_append (parents, ", ");
          g_string_append (parents, file_title (parent->file));
          break;
        }
    }
  return g_string_free (g_steal_pointer (&parents), FALSE);
}

static gboolean
selected (Choice *choice)
{
  return choice->needed && choice->wanted;
}

static void
mark_needed (Review *review)
{
  g_auto (GQueue) queue = G_QUEUE_INIT;
  for (guint i = 0; i < review->count; i++)
    {
      Choice *choice = &review->choices[i];
      choice->needed = !choice->file->dependency;
      if (selected (choice))
        g_queue_push_tail (&queue, choice);
    }
  while (!g_queue_is_empty (&queue))
    {
      Choice *parent = g_queue_pop_head (&queue);
      for (guint j = 0; j < parent->dependencies->len; j++)
        {
          Choice *child = g_ptr_array_index (parent->dependencies, j);
          if (child->needed)
            continue;
          child->needed = TRUE;
          if (selected (child))
            g_queue_push_tail (&queue, child);
        }
    }
}

static const char *
selection_issue (Review *review)
{
  for (guint i = 0; i < review->count; i++)
    {
      Choice *a = &review->choices[i];
      if (!selected (a))
        continue;
      for (guint j = 0; j < a->pinned->len; j++)
        {
          Choice *child = g_ptr_array_index (a->pinned, j);
          if (!selected (child))
            return _("Select the required version or uncheck the item that needs it.");
        }
      for (guint j = 0; j < i; j++)
        {
          Choice *b = &review->choices[j];
          if (selected (b) && (same_project (a->file, b->file) ||
                               g_str_equal (a->file->filename, b->file->filename)))
            return _("Select only one copy of each project.");
        }
    }
  return NULL;
}

static void
refresh_selection (GtkCheckButton *changed, AdwDialog *dialog)
{
  Review *review = g_object_get_data (G_OBJECT (dialog), "review");
  if (review->changing || !review->finished)
    return;
  review->changing = TRUE;
  for (guint i = 0; i < review->count; i++)
    if (changed == review->all || changed == review->choices[i].check)
      review->choices[i].wanted = gtk_check_button_get_active (changed);

  mark_needed (review);
  guint checked = 0;
  for (guint i = 0; i < review->count; i++)
    {
      Choice *choice = &review->choices[i];
      gtk_check_button_set_active (choice->check, selected (choice));
      gtk_widget_set_sensitive (GTK_WIDGET (choice->row), choice->needed);
      checked += selected (choice);
    }
  gtk_check_button_set_active (review->all, checked == review->count);
  gtk_check_button_set_inconsistent (review->all, checked > 0 && checked < review->count);
  const char *issue = selection_issue (review);
  gtk_widget_set_visible (GTK_WIDGET (review->warning), issue != NULL);
  gtk_label_set_text (review->warning, issue ? issue : "");
  gtk_widget_set_sensitive (GTK_WIDGET (review->apply), checked > 0 && !issue);
  review->changing = FALSE;
}

static void
apply_choices (Review *review)
{
  NuvashaLauncherContentInstallModel *model = review->page->install_model;
  for (guint i = review->count; i > 0; i--)
    {
      Choice *choice = &review->choices[i - 1];
      if (selected (choice))
        continue;
      /* The update planner appends dependencies after the original items. */
      if (review->updating && !choice->file->dependency)
        g_ptr_array_remove_index (model->updates, i - 1);
      g_ptr_array_remove_index (review->files, i - 1);
    }
  if (review->updating)
    model->update_index = model->updates->len;
}

static void
review_closed (AdwDialog *dialog)
{
  Review *review = g_object_get_data (G_OBJECT (dialog), "review");
  ContentInstallFinishedFunc finished = review->finished;
  if (!finished)
    return;
  review->finished = NULL;
  if (review->updating && !review->page->install_model->updates)
    review->accepted = FALSE;
  if (review->accepted)
    apply_choices (review);
  finished (review->accepted, review->data);
}

static void
review_apply (GtkButton *button G_GNUC_UNUSED, AdwDialog *dialog)
{
  Review *review = g_object_get_data (G_OBJECT (dialog), "review");
  review->accepted = TRUE;
  adw_dialog_close (dialog);
}

static const char *
old_version (Review *review, InstallFile *file)
{
  GPtrArray *installed = review->page->installed.files;
  for (guint i = 0; installed && i < installed->len; i++)
    {
      NuvashaLauncherContentFile *old = g_ptr_array_index (installed, i);
      if (file->replaces ? g_strcmp0 (old->path, file->replaces) == 0 :
          file->selected_target && g_strcmp0 (old->filename, file->filename) == 0)
        return old->version_number ? old->version_number :
               old->local_version ? old->local_version :
               old->version_name ? old->version_name : old->filename;
    }
  return NULL;
}

typedef struct {
  char *markdown;
  guint project;
  guint version;
  gboolean loaded;
  NuvashaLauncherTaskScope *request;
} ReleaseNotes;

static void
release_notes_free (gpointer data)
{
  ReleaseNotes *notes = data;
  if (notes->request)
    {
      nuvashalauncher_task_scope_cancel (notes->request);
      nuvashalauncher_task_scope_unref (notes->request);
    }
  g_free (notes->markdown);
  g_free (notes);
}

static void
changelog_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer data)
{
  g_autofree GWeakRef *target = data;
  g_autoptr (GtkBox) box = g_weak_ref_get (target);
  g_weak_ref_clear (target);
  g_autoptr (GError) error = NULL;
  g_autofree char *html = nuvashalauncher_curseforge_changelog_finish (result, &error);
  if (!box)
    return;

  ReleaseNotes *notes = g_object_get_data (G_OBJECT (box), "release-notes");
  g_clear_pointer (&notes->request, nuvashalauncher_task_scope_unref);
  gtk_box_remove (box, gtk_widget_get_first_child (GTK_WIDGET (box)));
  if (error)
    {
      g_debug ("CurseForge changelog: %s", error->message);
      GtkWidget *label = gtk_label_new (_("Could not load release notes. Reopen this item to retry."));
      gtk_label_set_wrap (GTK_LABEL (label), TRUE);
      gtk_box_append (box, label);
      return;
    }
  notes->loaded = TRUE;
  nuvashalauncher_render_release_notes (box, html, FALSE);
  gtk_widget_set_visible (GTK_WIDGET (box), gtk_widget_get_first_child (GTK_WIDGET (box)) != NULL);
}

static void
show_release_notes (AdwExpanderRow *row, GParamSpec *pspec G_GNUC_UNUSED, GtkBox *box)
{
  ReleaseNotes *notes = g_object_get_data (G_OBJECT (box), "release-notes");
  if (!adw_expander_row_get_expanded (row) || notes->loaded || notes->request)
    return;
  gtk_widget_set_visible (GTK_WIDGET (box), TRUE);
  if (notes->markdown)
    {
      notes->loaded = TRUE;
      nuvashalauncher_render_release_notes (box, notes->markdown, TRUE);
      return;
    }
  GtkWidget *previous = gtk_widget_get_first_child (GTK_WIDGET (box));
  if (previous)
    gtk_box_remove (box, previous);
  gtk_box_append (box, adw_spinner_new ());
  GWeakRef *target = g_new0 (GWeakRef, 1);
  g_weak_ref_init (target, box);
  notes->request = nuvashalauncher_curseforge_changelog_async (
    notes->project, notes->version, changelog_ready, target);
}

static void
prepare_release_notes (AdwExpanderRow *row, GtkBox *box, InstallFile *file)
{
  gint64 project = 0, version = 0;
  if (file->is_curseforge)
    {
      project = nuvashalauncher_content_index_numeric_id (file->project_id);
      version = nuvashalauncher_content_index_numeric_id (file->version_id);
      if (project <= 0 || project > G_MAXUINT || version <= 0 || version > G_MAXUINT)
        return;
    }
  else if (!file->changelog || !*file->changelog)
    return;
  ReleaseNotes *notes = g_new0 (ReleaseNotes, 1);
  notes->project = project;
  notes->version = version;
  if (!file->is_curseforge)
    notes->markdown = g_strdup (file->changelog);
  g_object_set_data_full (G_OBJECT (box), "release-notes", notes, release_notes_free);
  g_signal_connect_object (row, "notify::expanded", G_CALLBACK (show_release_notes), box, 0);
}

static void
append_choice (AdwDialog *dialog, GtkListBox *list, Review *review, Choice *choice)
{
  g_autoptr (GtkBuilder) builder = gtk_builder_new_from_resource (
    NUVASHALAUNCHER_RESOURCE_PATH "/ui/content-review-row.ui");
  choice->row = ADW_EXPANDER_ROW (gtk_builder_get_object (builder, "row"));
  choice->check = GTK_CHECK_BUTTON (gtk_builder_get_object (builder, "check"));
  GtkLabel *details = GTK_LABEL (gtk_builder_get_object (builder, "details"));
  InstallFile *file = choice->file;
  const char *title = file_title (file);
  const char *old = old_version (review, file);
  const char *version = file->version_number ? file->version_number : file->version_name;
  g_autofree char *parents = link_requirements (review, choice);
  g_autoptr (GString) summary = g_string_new (NULL);
  if (old)
    g_string_append_printf (summary, "%s → ", old);
  g_string_append (summary, version ? version : file->filename);
  if (g_strcmp0 (file->release_type, "beta") == 0)
    g_string_append (summary, " · Beta");
  else if (g_strcmp0 (file->release_type, "alpha") == 0)
    g_string_append (summary, " · Alpha");
  if (choice->possible)
    g_string_append_printf (summary, "\n%s", _("May already be installed"));
  if (*parents)
    g_string_append_printf (summary, _("\nRequired by %s"), parents);

  g_autoptr (GString) text = g_string_new (file->is_curseforge ? "CurseForge" : "Modrinth");
  if (file->replaces)
    {
      g_autofree char *name = g_path_get_basename (file->replaces);
      g_string_append_printf (text, "\n%s → %s", name, file->filename);
    }
  else
    g_string_append_printf (text, "\n%s", file->filename);
  prepare_release_notes (choice->row, GTK_BOX (gtk_builder_get_object (builder, "notes")), file);
  gtk_label_set_text (details, text->str);
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (choice->row), title);
  adw_expander_row_set_subtitle (choice->row, summary->str);
  gtk_accessible_update_property (GTK_ACCESSIBLE (choice->check),
                                  GTK_ACCESSIBLE_PROPERTY_LABEL, title,
                                  GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, summary->str, -1);
  choice->wanted = !choice->possible;
  g_signal_connect_object (choice->check, "toggled", G_CALLBACK (refresh_selection), dialog, 0);
  gtk_list_box_append (list, GTK_WIDGET (choice->row));
}

void
content_review_files (NuvashaLauncherContentPage *page, GPtrArray *files,
                      gboolean updating, gboolean batch,
                      ContentInstallFinishedFunc finished, gpointer data)
{
  Review *review = g_new0 (Review, 1);
  review->files = files;
  review->count = files->len;
  review->page = g_object_ref (page);
  review->choices = g_new0 (Choice, review->count);
  review->updating = updating;
  gboolean needs_review = prepare_choices (review) || batch;
  if (!needs_review || !files->len || !gtk_widget_get_root (GTK_WIDGET (page)))
    {
      gboolean proceed = !needs_review && files->len;
      finished (proceed, data);
      review_free (review);
      return;
    }

  review->finished = finished;
  review->data = data;
  g_autoptr (GtkBuilder) builder = gtk_builder_new_from_resource (
    NUVASHALAUNCHER_RESOURCE_PATH "/ui/content-review.ui");
  AdwDialog *dialog = ADW_DIALOG (gtk_builder_get_object (builder, "dialog"));
  g_object_set_data_full (G_OBJECT (dialog), "review", review, review_free);
  adw_dialog_set_title (dialog, updating ? _("Review Updates") : _("Review Installation"));
  review->apply = GTK_BUTTON (gtk_builder_get_object (builder, "apply"));
  gtk_button_set_label (review->apply, updating ? _("Update") : _("Install"));
  review->all = GTK_CHECK_BUTTON (gtk_builder_get_object (builder, "all"));
  review->warning = GTK_LABEL (gtk_builder_get_object (builder, "warning"));
  gboolean deps = FALSE;
  for (guint i = 0; i < review->count; i++)
    {
      Choice *choice = &review->choices[i];
      deps |= choice->file->dependency;
      const char *id = choice->file->dependency ? "deps" : "projects";
      append_choice (dialog, GTK_LIST_BOX (gtk_builder_get_object (builder, id)), review, choice);
    }
  gtk_widget_set_visible (GTK_WIDGET (gtk_builder_get_object (builder, "group")), deps);
  g_signal_connect_object (review->all, "toggled", G_CALLBACK (refresh_selection), dialog, 0);
  g_signal_connect_object (review->apply, "clicked", G_CALLBACK (review_apply), dialog, 0);
  g_signal_connect_object (gtk_builder_get_object (builder, "cancel"), "clicked",
                           G_CALLBACK (nuvashalauncher_ui_cancel_dialog), dialog, 0);
  g_signal_connect (dialog, "closed", G_CALLBACK (review_closed), NULL);
  refresh_selection (NULL, dialog);
  adw_dialog_present (dialog, GTK_WIDGET (page));
}
