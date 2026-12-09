/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Preferences-page search bar and row filtering. */
#include "instance-page-private.h"
#include "util/i18n.h"

/* ---------------------------------------------------------- *
 * Settings search
 * ---------------------------------------------------------- */

#define SETTINGS_SEARCH_KEY "nuvashalauncher-settings-search"

typedef struct {
  AdwPreferencesGroup *group;
  GPtrArray *rows;
} SettingsSearchGroup;

typedef struct {
  GtkSearchEntry *search_entry;
  AdwClamp *header_search_clamp;
  GPtrArray *groups;
} SettingsSearchState;

static void
settings_search_group_free (gpointer data)
{
  SettingsSearchGroup *group = data;
  g_clear_pointer (&group->rows, g_ptr_array_unref);
  g_free (group);
}

static void
settings_search_state_free (gpointer data)
{
  SettingsSearchState *state = data;
  g_clear_object (&state->search_entry);
  g_clear_object (&state->header_search_clamp);
  g_clear_pointer (&state->groups, g_ptr_array_unref);
  g_free (state);
}

static SettingsSearchGroup *
settings_search_add_group (SettingsSearchState *state, AdwPreferencesGroup *group)
{
  SettingsSearchGroup *entry = g_new0 (SettingsSearchGroup, 1);
  entry->group = group;
  entry->rows = g_ptr_array_new ();
  g_ptr_array_add (state->groups, entry);
  return entry;
}

static void
settings_search_add_row (SettingsSearchGroup *group, GtkWidget *row)
{
  g_ptr_array_add (group->rows, row);
}

static gboolean
row_matches_query (GtkWidget *row, const char *folded_query)
{
  const char *title = adw_preferences_row_get_title (ADW_PREFERENCES_ROW (row));
  const char *subtitle = NULL;
  g_autofree char *folded_title = NULL;
  g_autofree char *folded_subtitle = NULL;

  if (title != NULL && *title != '\0')
    {
      folded_title = g_utf8_casefold (title, -1);
      if (strstr (folded_title, folded_query) != NULL)
        return TRUE;
    }

  if (ADW_IS_ACTION_ROW (row))
    subtitle = adw_action_row_get_subtitle (ADW_ACTION_ROW (row));

  if (subtitle != NULL && *subtitle != '\0')
    {
      folded_subtitle = g_utf8_casefold (subtitle, -1);
      if (strstr (folded_subtitle, folded_query) != NULL)
        return TRUE;
    }

  return FALSE;
}

static void
apply_settings_filter (SettingsSearchState *state)
{
  const char *raw = gtk_editable_get_text (GTK_EDITABLE (state->search_entry));
  g_autofree char *trimmed = g_strdup (raw != NULL ? raw : "");
  g_autofree char *folded = NULL;
  gboolean empty;

  g_strstrip (trimmed);
  empty = (*trimmed == '\0');
  if (!empty)
    folded = g_utf8_casefold (trimmed, -1);

  for (guint g = 0; g < state->groups->len; g++)
    {
      SettingsSearchGroup *group = g_ptr_array_index (state->groups, g);
      gboolean any_visible = FALSE;

      for (guint r = 0; r < group->rows->len; r++)
        {
          GtkWidget *row = g_ptr_array_index (group->rows, r);
          gboolean hidden_by_search =
            GPOINTER_TO_INT (g_object_get_data (G_OBJECT (row), "nuvashalauncher-search-hidden"));

          if (empty)
            {
              if (hidden_by_search)
                {
                  g_object_set_data (G_OBJECT (row), "nuvashalauncher-search-hidden", NULL);
                  gtk_widget_set_visible (row, TRUE);
                }
              if (gtk_widget_get_visible (row))
                any_visible = TRUE;
            }
          else
            {
              gboolean currently_visible = gtk_widget_get_visible (row);
              if (!currently_visible && !hidden_by_search)
                continue;

              gboolean matches = row_matches_query (row, folded);
              g_object_set_data (G_OBJECT (row), "nuvashalauncher-search-hidden",
                                 GINT_TO_POINTER (!matches));
              gtk_widget_set_visible (row, matches);
              if (matches)
                any_visible = TRUE;
            }
        }

      gtk_widget_set_visible (GTK_WIDGET (group->group), empty || any_visible);
    }
}

static void
on_settings_search_changed (GtkSearchEntry *entry G_GNUC_UNUSED, gpointer user_data)
{
  apply_settings_filter ((SettingsSearchState *) user_data);
}

static SettingsSearchState *
settings_search_state_from_widget (GtkWidget *widget)
{
  if (widget == NULL || !G_IS_OBJECT (widget))
    return NULL;

  return g_object_get_data (G_OBJECT (widget), SETTINGS_SEARCH_KEY);
}

gboolean
nuvashalauncher_settings_page_has_search (GtkWidget *widget)
{
  return settings_search_state_from_widget (widget) != NULL;
}

gboolean
nuvashalauncher_settings_page_is_search_visible (GtkWidget *widget)
{
  SettingsSearchState *state = settings_search_state_from_widget (widget);

  return state != NULL &&
         state->search_entry != NULL &&
         gtk_widget_get_visible (GTK_WIDGET (state->search_entry));
}

void
nuvashalauncher_settings_page_set_search_visible (GtkWidget *widget, gboolean visible)
{
  SettingsSearchState *state = settings_search_state_from_widget (widget);

  if (state == NULL || state->search_entry == NULL)
    return;

  gtk_widget_set_visible (GTK_WIDGET (state->search_entry), visible);
  if (state->header_search_clamp != NULL)
    gtk_widget_set_visible (GTK_WIDGET (state->header_search_clamp), visible);
  if (visible)
    gtk_widget_grab_focus (GTK_WIDGET (state->search_entry));
  else
    gtk_editable_set_text (GTK_EDITABLE (state->search_entry), "");
}

void
nuvashalauncher_settings_page_attach_header (GtkWidget *widget, AdwHeaderBar *header)
{
  SettingsSearchState *state = settings_search_state_from_widget (widget);

  if (state == NULL || header == NULL)
    return;

  if (state->header_search_clamp == NULL)
    {
      state->header_search_clamp = g_object_ref_sink (ADW_CLAMP (adw_clamp_new ()));
      adw_clamp_set_maximum_size (state->header_search_clamp, 460);
      gtk_widget_set_hexpand (GTK_WIDGET (state->header_search_clamp), TRUE);
      adw_clamp_set_child (state->header_search_clamp, GTK_WIDGET (state->search_entry));
    }

  gtk_widget_set_visible (GTK_WIDGET (state->header_search_clamp),
                          gtk_widget_get_visible (GTK_WIDGET (state->search_entry)));
  adw_header_bar_set_title_widget (header, GTK_WIDGET (state->header_search_clamp));
}

void
nuvashalauncher_settings_page_detach_header (GtkWidget *widget, AdwHeaderBar *header)
{
  SettingsSearchState *state = settings_search_state_from_widget (widget);

  if (state == NULL || header == NULL)
    return;

  if (adw_header_bar_get_title_widget (header) == GTK_WIDGET (state->header_search_clamp))
    adw_header_bar_set_title_widget (header, NULL);
}

gpointer
nuvashalauncher_preferences_search_attach (AdwPreferencesPage *page)
{
  SettingsSearchState *search_state = g_new0 (SettingsSearchState, 1);

  search_state->groups = g_ptr_array_new_with_free_func (settings_search_group_free);
  search_state->search_entry = GTK_SEARCH_ENTRY (g_object_ref_sink (gtk_search_entry_new ()));
  gtk_search_entry_set_placeholder_text (search_state->search_entry, _("Search"));
  gtk_widget_set_hexpand (GTK_WIDGET (search_state->search_entry), TRUE);
  gtk_widget_set_visible (GTK_WIDGET (search_state->search_entry), FALSE);
  g_signal_connect (search_state->search_entry, "search-changed",
                    G_CALLBACK (on_settings_search_changed), search_state);
  g_object_set_data_full (G_OBJECT (page), SETTINGS_SEARCH_KEY, search_state,
                          settings_search_state_free);
  return search_state;
}

gpointer
nuvashalauncher_preferences_search_add_group (gpointer search, AdwPreferencesGroup *group)
{
  return settings_search_add_group (search, group);
}

void
nuvashalauncher_preferences_search_add_row (gpointer group, GtkWidget *row)
{
  settings_search_add_row (group, row);
}

