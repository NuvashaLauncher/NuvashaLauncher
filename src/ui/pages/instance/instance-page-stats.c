/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#define _GNU_SOURCE

#include "config.h"
#include "instance-page-private.h"
#include "util/task.h"
#include "util/i18n.h"
#include "util/fs.h"
#include "widgets/ui-feedback.h"

/* The Stats page of an instance: activity history and instance storage/creation
 * metadata. Read-only, searchable via the shared header search bar. */

typedef struct {
  gatomicrefcount refs;
  NuvashaLauncherInstance *instance;
  GtkLabel *time_played;
  GtkLabel *last_played;
  GtkLabel *total_launches;
  GtkLabel *total_crashes;
  GtkLabel *total_size;
  GtkLabel *created_on;
  GCancellable *size_cancel;
  gboolean alive;
} StatsState;

static StatsState *
stats_state_ref (StatsState *state)
{
  g_atomic_ref_count_inc (&state->refs);
  return state;
}

static void
stats_state_unref (StatsState *state)
{
  if (state == NULL || !g_atomic_ref_count_dec (&state->refs))
    return;
  g_clear_object (&state->size_cancel);
  g_clear_object (&state->instance);
  g_free (state);
}

static void
set_uint_label (GtkLabel *label, guint value)
{
  g_autofree char *text = g_strdup_printf ("%u", value);

  gtk_label_set_label (label, text);
}

static void
refresh_stats (StatsState *state)
{
  guint64 play_seconds = 0;
  gint64 last_played = 0;
  gint64 created_at = 0;
  guint launches = 0;
  guint crashes = 0;
  g_autofree char *directory = NULL;
  g_autofree char *played_text = NULL;
  g_autofree char *last_played_text = NULL;
  g_autofree char *created_text = NULL;

  g_object_get (state->instance,
                "directory", &directory,
                "play-seconds", &play_seconds,
                "last-played-at", &last_played,
                "created-at", &created_at,
                "launch-count", &launches,
                "crash-count", &crashes,
                NULL);

  played_text = nuvashalauncher_ui_format_duration (play_seconds, _("Not played yet"));
  gtk_label_set_label (state->time_played, played_text);

  last_played_text = nuvashalauncher_ui_format_timestamp (last_played, TRUE, _("Never"));
  gtk_label_set_label (state->last_played, last_played_text);

  set_uint_label (state->total_launches, launches);
  set_uint_label (state->total_crashes, crashes);

  created_text = nuvashalauncher_ui_format_timestamp (created_at, FALSE, "—");
  gtk_label_set_label (state->created_on, created_text);
}

typedef struct {
  guint64 size;
  gint64 created_at;
} SizeScanResult;

static void
size_worker (GTask *task, gpointer source_object G_GNUC_UNUSED,
             gpointer task_data, GCancellable *cancellable)
{
  const char *directory = task_data;
  guint64 total = nuvashalauncher_fs_directory_size_recursive (directory, cancellable);

  if (g_cancellable_is_cancelled (cancellable))
    {
      g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_CANCELLED,
                               "cancelled");
      return;
    }

  SizeScanResult *res = g_new0 (SizeScanResult, 1);
  res->size = total;
  res->created_at = nuvashalauncher_fs_directory_created_timestamp (directory);
  g_task_return_pointer (task, res, g_free);
}

static void
on_size_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer user_data)
{
  StatsState *state = user_data;
  g_autofree SizeScanResult *res = g_task_propagate_pointer (G_TASK (result), NULL);

  if (state->alive && res != NULL)
    {
      g_autofree char *formatted = g_format_size (res->size);
      gtk_label_set_label (state->total_size, formatted);

      gint64 created_at = 0;
      g_object_get (state->instance, "created-at", &created_at, NULL);
      if (created_at <= 0 && res->created_at > 0)
        {
          g_autofree char *created_text = nuvashalauncher_ui_format_timestamp (res->created_at, FALSE, "—");
          gtk_label_set_label (state->created_on, created_text);
        }
    }

  stats_state_unref (state);
}

static void
start_size_scan (StatsState *state)
{
  g_autofree char *directory = NULL;

  if (state->size_cancel != NULL)
    {
      g_cancellable_cancel (state->size_cancel);
      g_clear_object (&state->size_cancel);
    }

  g_object_get (state->instance, "directory", &directory, NULL);
  if (directory == NULL)
    {
      gtk_label_set_label (state->total_size, "—");
      return;
    }

  gtk_label_set_label (state->total_size, _("Calculating…"));
  state->size_cancel = g_cancellable_new ();

  nuvashalauncher_task_scope_run_worker (
    nuvashalauncher_task_scope_new (NULL, state->size_cancel, on_size_ready, stats_state_ref (state)),
    size_worker, g_strdup (directory), g_free);
}

static void
on_stats_map (GtkWidget *widget G_GNUC_UNUSED, gpointer user_data)
{
  StatsState *state = user_data;

  refresh_stats (state);
  start_size_scan (state);
}

static void
on_stats_destroy (GtkWidget *widget G_GNUC_UNUSED, gpointer user_data)
{
  StatsState *state = user_data;

  state->alive = FALSE;
  if (state->size_cancel != NULL)
    {
      g_cancellable_cancel (state->size_cancel);
      g_clear_object (&state->size_cancel);
    }
}

static void
on_stats_unmap (GtkWidget *widget G_GNUC_UNUSED, gpointer user_data)
{
  StatsState *state = user_data;

  if (state->size_cancel != NULL)
    {
      g_cancellable_cancel (state->size_cancel);
      g_clear_object (&state->size_cancel);
    }
}

static void
on_instance_stat_changed (GObject *object G_GNUC_UNUSED,
                          GParamSpec *pspec G_GNUC_UNUSED,
                          gpointer user_data)
{
  StatsState *state = g_object_get_data (G_OBJECT (user_data),
                                         "nuvashalauncher-stats-state");

  if (state != NULL && state->alive)
    refresh_stats (state);
}

static void
stats_state_free (StatsState *state)
{
  state->alive = FALSE;
  if (state->size_cancel != NULL)
    {
      g_cancellable_cancel (state->size_cancel);
      g_clear_object (&state->size_cancel);
    }
  g_signal_handlers_disconnect_by_data (state->instance, state);
  stats_state_unref (state);
}

GtkWidget *
create_stats_page (NuvashaLauncherInstancePage *self)
{
  g_autoptr (GtkBuilder) builder =
    gtk_builder_new_from_resource (NUVASHALAUNCHER_RESOURCE_PATH "/ui/instance-stats-page.ui");
  AdwPreferencesPage *page = ADW_PREFERENCES_PAGE (gtk_builder_get_object (builder, "page"));
  AdwPreferencesGroup *activity =
    ADW_PREFERENCES_GROUP (gtk_builder_get_object (builder, "activity_group"));
  AdwPreferencesGroup *instance_group =
    ADW_PREFERENCES_GROUP (gtk_builder_get_object (builder, "instance_group"));
  gpointer search = nuvashalauncher_preferences_search_attach (page);
  gpointer activity_search = nuvashalauncher_preferences_search_add_group (search, activity);
  gpointer instance_search = nuvashalauncher_preferences_search_add_group (search, instance_group);
  StatsState *state = g_new0 (StatsState, 1);
  g_atomic_ref_count_init (&state->refs);

  state->instance = g_object_ref (self->instance);
  state->alive = TRUE;
  g_signal_connect (page, "destroy", G_CALLBACK (on_stats_destroy), state);

  state->time_played = GTK_LABEL (gtk_builder_get_object (builder, "time_played"));
  state->last_played = GTK_LABEL (gtk_builder_get_object (builder, "last_played"));
  state->total_launches = GTK_LABEL (gtk_builder_get_object (builder, "total_launches"));
  state->total_crashes = GTK_LABEL (gtk_builder_get_object (builder, "total_crashes"));
  state->total_size = GTK_LABEL (gtk_builder_get_object (builder, "total_size"));
  state->created_on = GTK_LABEL (gtk_builder_get_object (builder, "created_on"));

  nuvashalauncher_preferences_search_add_row (
    activity_search, GTK_WIDGET (gtk_builder_get_object (builder, "time_played_row")));
  nuvashalauncher_preferences_search_add_row (
    activity_search, GTK_WIDGET (gtk_builder_get_object (builder, "last_played_row")));
  nuvashalauncher_preferences_search_add_row (
    activity_search, GTK_WIDGET (gtk_builder_get_object (builder, "total_launches_row")));
  nuvashalauncher_preferences_search_add_row (
    activity_search, GTK_WIDGET (gtk_builder_get_object (builder, "total_crashes_row")));
  nuvashalauncher_preferences_search_add_row (
    instance_search, GTK_WIDGET (gtk_builder_get_object (builder, "total_size_row")));
  nuvashalauncher_preferences_search_add_row (
    instance_search, GTK_WIDGET (gtk_builder_get_object (builder, "created_on_row")));

  refresh_stats (state);

  g_object_set_data_full (G_OBJECT (page), "nuvashalauncher-stats-state", state,
                          (GDestroyNotify) stats_state_free);

  {
    static const char *props[] = {
      "notify::play-seconds",
      "notify::last-played-at",
      "notify::launch-count",
      "notify::crash-count",
    };

    for (guint i = 0; i < G_N_ELEMENTS (props); i++)
      g_signal_connect_object (self->instance, props[i],
                               G_CALLBACK (on_instance_stat_changed), page, 0);
  }
  g_signal_connect (page, "map", G_CALLBACK (on_stats_map), state);
  g_signal_connect (page, "unmap", G_CALLBACK (on_stats_unmap), state);

  return GTK_WIDGET (g_object_ref (page));
}
