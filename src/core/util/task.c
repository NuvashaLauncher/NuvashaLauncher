/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "task.h"

#define TASK_SCOPE_KEY "nuvashalauncher-task-scope"
#define TASK_SCOPE_MARKER TASK_SCOPE_KEY "-marker"

/* A cancellable followed by a task scope without taking ownership. The
 * signal handler is disconnected before the scope is destroyed. */
typedef struct
{
  GCancellable *cancellable;
  gulong handler;
} FollowedCancellable;

struct _NuvashaLauncherTaskScope
{
  gatomicrefcount refs;
  guint64 id;
  gint state;
  gint returned;
  GTask *task;
  GMainContext *context;
  GMutex sources_lock;
  GArray *sources;
  GArray *completions;
  GArray *followed;
  gboolean owns_task;
  gint unref_when_done;
  GTaskThreadFunc worker;
};

static gint next_task_id;

static NuvashaLauncherTaskScope *
nuvashalauncher_task_scope_alloc (void)
{
  NuvashaLauncherTaskScope *scope = g_new0 (NuvashaLauncherTaskScope, 1);

  g_atomic_ref_count_init (&scope->refs);
  g_mutex_init (&scope->sources_lock);
  scope->id = (guint64) g_atomic_int_add (&next_task_id, 1) + 1;
  scope->state = NUVASHALAUNCHER_TASK_STATE_QUEUED;
  scope->sources = g_array_new (FALSE, FALSE, sizeof (guint));
  scope->completions = g_array_new (FALSE, FALSE, sizeof (guint));
  scope->followed = g_array_new (FALSE, FALSE, sizeof (FollowedCancellable));

  return scope;
}

guint64
nuvashalauncher_task_scope_get_id (const NuvashaLauncherTaskScope *scope)
{
  g_return_val_if_fail (scope != NULL, 0);
  return scope->id;
}

NuvashaLauncherTaskState
nuvashalauncher_task_scope_get_state (const NuvashaLauncherTaskScope *scope)
{
  g_return_val_if_fail (scope != NULL, NUVASHALAUNCHER_TASK_STATE_FAILED);
  return (NuvashaLauncherTaskState) g_atomic_int_get (&scope->state);
}

void
nuvashalauncher_task_scope_set_source_tag (NuvashaLauncherTaskScope *scope, gpointer source_tag)
{
  g_return_if_fail (scope != NULL);
  if (scope->task != NULL)
    g_task_set_source_tag (scope->task, source_tag);
}

gboolean
nuvashalauncher_task_result_is_valid (GAsyncResult *result, const char *expected_tag)
{
  const char *tag;
  if (!G_IS_TASK (result))
    return FALSE;
  if (g_object_get_data (G_OBJECT (result), TASK_SCOPE_MARKER) == NULL)
    return FALSE;
  tag = g_task_get_source_tag (G_TASK (result));
  if (tag == NULL)
    return FALSE;

  if (expected_tag == NULL)
    return TRUE;

  if (g_str_equal (tag, expected_tag) ||
      g_str_equal (tag, "nuvashalauncher-task-sequence"))
    return TRUE;

  return g_str_equal (expected_tag, TASK_SCOPE_KEY);
}

void
nuvashalauncher_task_scope_set_state (NuvashaLauncherTaskScope *scope, NuvashaLauncherTaskState state)
{
  g_return_if_fail (scope != NULL);
  gint previous;

  do
    {
      previous = g_atomic_int_get (&scope->state);
      if (previous == (gint) state)
        return;
    }
  while (!g_atomic_int_compare_and_exchange (&scope->state, previous, (gint) state));

  g_debug ("operation=%" G_GUINT64_FORMAT " state=%d->%d", scope->id,
           previous, state);
}

static void
nuvashalauncher_task_scope_unfollow (NuvashaLauncherTaskScope *scope)
{
  g_autoptr (GArray) followed_list = NULL;

  g_mutex_lock (&scope->sources_lock);
  followed_list = g_steal_pointer (&scope->followed);
  scope->followed = g_array_new (FALSE, FALSE, sizeof (FollowedCancellable));
  g_mutex_unlock (&scope->sources_lock);

  for (guint i = 0; i < followed_list->len; i++)
    {
      FollowedCancellable *followed =
        &g_array_index (followed_list, FollowedCancellable, i);

      if (followed->handler != 0)
        g_cancellable_disconnect (followed->cancellable, followed->handler);
      g_clear_object (&followed->cancellable);
    }
}

NuvashaLauncherTaskScope *
nuvashalauncher_task_scope_new_tagged (GObject *source_object, GCancellable *cancellable,
                               GAsyncReadyCallback callback, gpointer user_data,
                               const char *source_tag)
{
  g_autoptr (GCancellable) owned = NULL;
  NuvashaLauncherTaskScope *scope = nuvashalauncher_task_scope_alloc ();

  /* A caller that owns the operation handle has to be able to stop it, so
   * an operation with no cancellable of its own is given one here rather
   * than leaving nuvashalauncher_task_scope_cancel() with nothing to cancel. */
  if (cancellable == NULL)
    owned = g_cancellable_new ();

  scope->task = g_task_new (source_object, cancellable != NULL ? cancellable
                                                                : owned,
                             callback, user_data);
  scope->context = g_main_context_ref (g_task_get_context (scope->task));
  /* Every scope has a useful diagnostic tag, including legacy callers that
   * do not provide a more specific operation tag. Public operations may
   * replace this with their API-specific tag. */
  g_task_set_source_tag (scope->task,
                         (gpointer) (source_tag != NULL ? source_tag
                                                          : TASK_SCOPE_KEY));
  g_object_set_data (G_OBJECT (scope->task),
                     TASK_SCOPE_MARKER, scope->task);
  /* Borrowed: the scope owns the task, so it outlives this pointer. */
  g_object_set_data (G_OBJECT (scope->task), TASK_SCOPE_KEY, scope);
  nuvashalauncher_task_scope_take_task (scope);
  return scope;
}

NuvashaLauncherTaskScope *
nuvashalauncher_task_scope_peek_attached (GTask *task)
{
  return g_object_get_data (G_OBJECT (task), TASK_SCOPE_KEY);
}

NuvashaLauncherTaskScope *
nuvashalauncher_task_scope_from_task (GTask *task)
{
  NuvashaLauncherTaskScope *existing;
  NuvashaLauncherTaskScope *scope;

  g_return_val_if_fail (G_IS_TASK (task), NULL);

  existing = nuvashalauncher_task_scope_peek_attached (task);
  if (existing != NULL)
    return nuvashalauncher_task_scope_ref (existing);

  scope = nuvashalauncher_task_scope_alloc ();
  scope->task = task;
  scope->context = g_main_context_ref (g_task_get_context (task));
  return scope;
}

NuvashaLauncherTaskScope *
nuvashalauncher_task_scope_ref (NuvashaLauncherTaskScope *scope)
{
  g_return_val_if_fail (scope != NULL, NULL);
  g_atomic_ref_count_inc (&scope->refs);
  return scope;
}

void
nuvashalauncher_task_scope_unref (NuvashaLauncherTaskScope *scope)
{
  if (scope == NULL || !g_atomic_ref_count_dec (&scope->refs))
    return;

  nuvashalauncher_task_scope_unfollow (scope);

  /* Drop the task first so borrower cleanup runs while the scope is valid. */
  if (scope->owns_task)
    g_clear_object (&scope->task);

  for (guint i = 0; i < scope->sources->len; i++)
    {
      guint source_id = g_array_index (scope->sources, guint, i);
      GSource *source = g_main_context_find_source_by_id (scope->context, source_id);
      if (source != NULL)
        g_source_destroy (source);
    }
  for (guint i = 0; i < scope->completions->len; i++)
    {
      guint source_id = g_array_index (scope->completions, guint, i);
      GSource *source = g_main_context_find_source_by_id (scope->context, source_id);
      if (source != NULL)
        g_source_destroy (source);
    }
  g_array_unref (scope->sources);
  g_array_unref (scope->completions);
  g_array_unref (scope->followed);
  g_mutex_clear (&scope->sources_lock);
  g_main_context_unref (scope->context);
  g_free (scope);
}

static void
attached_task_destroyed (gpointer user_data)
{
  NuvashaLauncherTaskScope *scope = user_data;

  if (!scope->owns_task)
    scope->task = NULL;
  nuvashalauncher_task_scope_unref (scope);
}

void
nuvashalauncher_task_scope_attach_task (GTask *task)
{
  g_return_if_fail (G_IS_TASK (task));

  if (g_task_get_source_tag (task) == NULL)
    g_task_set_source_tag (task, TASK_SCOPE_KEY);

  g_object_set_data (G_OBJECT (task),
                     TASK_SCOPE_MARKER, task);

  g_object_set_data_full (G_OBJECT (task), TASK_SCOPE_KEY,
                          nuvashalauncher_task_scope_from_task (task),
                          attached_task_destroyed);
}

GTask *
nuvashalauncher_task_scope_task (const NuvashaLauncherTaskScope *scope)
{
  g_return_val_if_fail (scope != NULL, NULL);
  return scope->task;
}

GCancellable *
nuvashalauncher_task_scope_get_cancellable (const NuvashaLauncherTaskScope *scope)
{
  g_return_val_if_fail (scope != NULL, NULL);
  return scope->task != NULL ? g_task_get_cancellable (scope->task) : NULL;
}

void
nuvashalauncher_task_scope_set_check_cancellable (NuvashaLauncherTaskScope *scope, gboolean check)
{
  g_return_if_fail (scope != NULL);
  if (scope->task != NULL)
    g_task_set_check_cancellable (scope->task, check);
}

/* Defer the caller's unref until the callback returns. This prevents callback
 * cleanup from destroying the scope while completion code still uses it. */
static gboolean
release_when_done_idle (gpointer user_data)
{
  nuvashalauncher_task_scope_unref (user_data);
  return G_SOURCE_REMOVE;
}

static void
scope_release_when_done (NuvashaLauncherTaskScope *scope)
{
  GSource *source = g_idle_source_new ();
  g_source_set_priority (source, G_PRIORITY_DEFAULT);
  g_source_set_callback (source, release_when_done_idle, scope, NULL);
  g_source_attach (source, scope->context);
  g_source_unref (source);
}

static void
scope_try_release_when_done (NuvashaLauncherTaskScope *scope, gboolean from_idle)
{
  if (g_atomic_int_compare_and_exchange (&scope->unref_when_done, TRUE, FALSE))
    {
      if (from_idle)
        nuvashalauncher_task_scope_unref (scope);
      else
        scope_release_when_done (scope);
    }
}

void
nuvashalauncher_task_scope_release_attached (GTask *task)
{
  NuvashaLauncherTaskScope *scope;

  g_return_if_fail (G_IS_TASK (task));

  scope = nuvashalauncher_task_scope_peek_attached (task);
  if (scope != NULL)
    scope_try_release_when_done (scope, FALSE);
}

gboolean
nuvashalauncher_task_scope_return_error_if_cancelled (NuvashaLauncherTaskScope *scope)
{
  gboolean cancelled;
  NuvashaLauncherTaskScope *hold;

  g_return_val_if_fail (scope != NULL, FALSE);

  if (scope->task == NULL ||
      !g_cancellable_is_cancelled (g_task_get_cancellable (scope->task)))
    return FALSE;

  if (!g_atomic_int_compare_and_exchange (&scope->returned, 0, 1))
    return TRUE;

  hold = nuvashalauncher_task_scope_ref (scope);
  cancelled = g_task_return_error_if_cancelled (scope->task);
  if (cancelled)
    {
      nuvashalauncher_task_scope_set_state (scope, NUVASHALAUNCHER_TASK_STATE_CANCELLED);
      scope_try_release_when_done (scope, FALSE);
    }
  else
    {
      g_atomic_int_set (&scope->returned, 0);
    }

  nuvashalauncher_task_scope_unref (hold);
  return cancelled;
}

static void
scope_return_pointer_internal (NuvashaLauncherTaskScope *scope,
                               gpointer                  result,
                               GDestroyNotify            result_free,
                               gboolean                  from_idle)
{
  NuvashaLauncherTaskScope *hold;

  g_return_if_fail (scope != NULL);
  if (!g_atomic_int_compare_and_exchange (&scope->returned, 0, 1))
    {
      if (result_free != NULL)
        result_free (result);
      return;
    }

  nuvashalauncher_task_scope_set_state (scope, NUVASHALAUNCHER_TASK_STATE_COMPLETED);

  hold = nuvashalauncher_task_scope_ref (scope);
  g_task_return_pointer (scope->task, result, result_free);
  scope_try_release_when_done (scope, from_idle);
  nuvashalauncher_task_scope_unref (hold);
}

void
nuvashalauncher_task_scope_return_pointer (NuvashaLauncherTaskScope *scope, gpointer result,
                                GDestroyNotify result_free)
{
  scope_return_pointer_internal (scope, result, result_free, FALSE);
}

static void
scope_return_error_internal (NuvashaLauncherTaskScope *scope,
                             GError                   *error,
                             gboolean                  from_idle)
{
  NuvashaLauncherTaskScope *hold;

  g_return_if_fail (scope != NULL);
  if (!g_atomic_int_compare_and_exchange (&scope->returned, 0, 1))
    {
      g_clear_error (&error);
      return;
    }

  nuvashalauncher_task_scope_set_state (scope, NUVASHALAUNCHER_TASK_STATE_FAILED);

  hold = nuvashalauncher_task_scope_ref (scope);
  g_task_return_error (scope->task, error);
  scope_try_release_when_done (scope, from_idle);
  nuvashalauncher_task_scope_unref (hold);
}

void
nuvashalauncher_task_scope_return_error (NuvashaLauncherTaskScope *scope, GError *error)
{
  scope_return_error_internal (scope, error, FALSE);
}

static void
scope_return_boolean_internal (NuvashaLauncherTaskScope *scope,
                               gboolean                  result,
                               gboolean                  from_idle)
{
  NuvashaLauncherTaskScope *hold;

  g_return_if_fail (scope != NULL);
  if (scope->task == NULL || !g_atomic_int_compare_and_exchange (&scope->returned, 0, 1))
    return;

  nuvashalauncher_task_scope_set_state (scope, result ? NUVASHALAUNCHER_TASK_STATE_COMPLETED
                                          : NUVASHALAUNCHER_TASK_STATE_FAILED);

  hold = nuvashalauncher_task_scope_ref (scope);
  g_task_return_boolean (scope->task, result);
  scope_try_release_when_done (scope, from_idle);
  nuvashalauncher_task_scope_unref (hold);
}

void
nuvashalauncher_task_scope_return_boolean (NuvashaLauncherTaskScope *scope, gboolean result)
{
  scope_return_boolean_internal (scope, result, FALSE);
}

NuvashaLauncherTaskScope *
nuvashalauncher_task_scope_unref_when_done (NuvashaLauncherTaskScope *scope)
{
  g_return_val_if_fail (scope != NULL, NULL);
  g_atomic_int_set (&scope->unref_when_done, TRUE);
  if (g_atomic_int_get (&scope->returned))
    scope_try_release_when_done (scope, FALSE);
  return scope;
}

void
nuvashalauncher_task_scope_release_when_done (NuvashaLauncherTaskScope *scope, GCancellable *cancellable)
{
  nuvashalauncher_task_scope_follow_cancellable (scope, cancellable);
  nuvashalauncher_task_scope_unref_when_done (scope);
}

/* Deferred completion for operations with no pending source. The scope tracks
 * the idle source and removes it before destruction. */
typedef enum
{
  DEFERRED_POINTER,
  DEFERRED_ERROR,
  DEFERRED_BOOLEAN
} DeferredKind;

typedef struct
{
  NuvashaLauncherTaskScope *scope;
  GTask *task;
  DeferredKind kind;
  gpointer value;
  GDestroyNotify value_free;
  GError *error;
  gboolean result;
} DeferredCompletion;

static void
deferred_completion_free (gpointer user_data)
{
  DeferredCompletion *deferred = user_data;

  /* A completion that was removed before it ran never handed its value to
     the task, so the value is released here. */
  if (deferred->kind == DEFERRED_POINTER && deferred->value_free != NULL)
    deferred->value_free (deferred->value);

  g_clear_error (&deferred->error);
  g_clear_object (&deferred->task);
  nuvashalauncher_task_scope_unref (deferred->scope);
  g_free (deferred);
}

static gboolean
deferred_completion_return (gpointer user_data)
{
  DeferredCompletion *deferred = user_data;
  GSource *current = g_main_current_source ();

  if (current != NULL && deferred->scope != NULL)
    {
      guint current_id = g_source_get_id (current);
      g_mutex_lock (&deferred->scope->sources_lock);
      for (guint i = 0; i < deferred->scope->completions->len; i++)
        {
          if (g_array_index (deferred->scope->completions, guint, i) == current_id)
            {
              g_array_remove_index_fast (deferred->scope->completions, i);
              break;
            }
        }
      g_mutex_unlock (&deferred->scope->sources_lock);
    }

  /* Cancelling does not drop an answer that is already on its way: the
     operation reports the cancellation instead, so whoever started it is
     still answered and can release the handle it was given. */
  if (g_cancellable_is_cancelled (nuvashalauncher_task_scope_get_cancellable (deferred->scope)))
    {
      scope_return_error_internal (
        deferred->scope,
        g_error_new_literal (G_IO_ERROR, G_IO_ERROR_CANCELLED,
                             "the operation was cancelled"),
        TRUE);
      return G_SOURCE_REMOVE;
    }

  switch (deferred->kind)
    {
    case DEFERRED_POINTER:
      scope_return_pointer_internal (deferred->scope, deferred->value,
                                     deferred->value_free, TRUE);
      deferred->value = NULL;
      deferred->value_free = NULL;
      break;
    case DEFERRED_ERROR:
      scope_return_error_internal (deferred->scope,
                                   g_steal_pointer (&deferred->error),
                                   TRUE);
      break;
    case DEFERRED_BOOLEAN:
      scope_return_boolean_internal (deferred->scope, deferred->result, TRUE);
      break;
    }

  return G_SOURCE_REMOVE;
}

static void
defer_completion (NuvashaLauncherTaskScope *scope, DeferredCompletion *deferred)
{
  guint source_id;

  g_return_if_fail (scope != NULL);

  deferred->scope = nuvashalauncher_task_scope_ref (scope);
  deferred->task = g_object_ref (scope->task);

  GSource *source = g_idle_source_new ();
  g_source_set_priority (source, G_PRIORITY_DEFAULT);
  g_source_set_callback (source, deferred_completion_return, deferred,
                         deferred_completion_free);
  g_mutex_lock (&scope->sources_lock);
  source_id = g_source_attach (source, scope->context);
  g_source_unref (source);
  if (source_id != 0)
    g_array_append_val (scope->completions, source_id);
  g_mutex_unlock (&scope->sources_lock);
}

void
nuvashalauncher_task_scope_return_pointer_deferred (NuvashaLauncherTaskScope *scope, gpointer result,
                                        GDestroyNotify result_free)
{
  g_return_if_fail (scope != NULL);

  DeferredCompletion *deferred = g_new0 (DeferredCompletion, 1);

  deferred->kind = DEFERRED_POINTER;
  deferred->value = result;
  deferred->value_free = result_free;
  defer_completion (scope, deferred);
}

void
nuvashalauncher_task_scope_return_error_deferred (NuvashaLauncherTaskScope *scope, GError *error)
{
  g_return_if_fail (scope != NULL);

  DeferredCompletion *deferred = g_new0 (DeferredCompletion, 1);

  deferred->kind = DEFERRED_ERROR;
  deferred->error = error;
  defer_completion (scope, deferred);
}

void
nuvashalauncher_task_scope_return_boolean_deferred (NuvashaLauncherTaskScope *scope, gboolean result)
{
  DeferredCompletion *deferred;

  g_return_if_fail (scope != NULL);

  deferred = g_new0 (DeferredCompletion, 1);
  deferred->kind = DEFERRED_BOOLEAN;
  deferred->result = result;
  defer_completion (scope, deferred);
}

void
nuvashalauncher_task_scope_track_source (NuvashaLauncherTaskScope *scope, guint source_id)
{
  g_return_if_fail (scope != NULL);

  if (source_id == 0)
    return;

  g_mutex_lock (&scope->sources_lock);
  /* Registered once. The same source twice would be removed twice, and the
     second removal would find whatever has been given that id since. */
  for (guint i = 0; i < scope->sources->len; i++)
    if (g_array_index (scope->sources, guint, i) == source_id)
      {
        g_mutex_unlock (&scope->sources_lock);
        return;
      }

  g_array_append_val (scope->sources, source_id);
  g_mutex_unlock (&scope->sources_lock);
}

void
nuvashalauncher_task_scope_remove_source (NuvashaLauncherTaskScope *scope, guint source_id)
{
  gboolean found = FALSE;

  g_return_if_fail (scope != NULL);
  g_mutex_lock (&scope->sources_lock);
  for (guint i = 0; i < scope->sources->len; i++)
    if (g_array_index (scope->sources, guint, i) == source_id)
      {
        g_array_remove_index_fast (scope->sources, i);
        found = TRUE;
        break;
      }
  g_mutex_unlock (&scope->sources_lock);

  if (found)
    {
      GSource *source = g_main_context_find_source_by_id (scope->context, source_id);
      if (source != NULL)
        g_source_destroy (source);
    }
}

void
nuvashalauncher_task_scope_forget_source (NuvashaLauncherTaskScope *scope, guint source_id)
{
  g_return_if_fail (scope != NULL);
  g_mutex_lock (&scope->sources_lock);
  for (guint i = 0; i < scope->sources->len; i++)
    if (g_array_index (scope->sources, guint, i) == source_id)
      {
        g_array_remove_index_fast (scope->sources, i);
        break;
      }
  g_mutex_unlock (&scope->sources_lock);
}

void
nuvashalauncher_task_scope_cancel (NuvashaLauncherTaskScope *scope)
{
  g_autoptr (GArray) sources = NULL;

  g_return_if_fail (scope != NULL);
  nuvashalauncher_task_scope_set_state (scope, NUVASHALAUNCHER_TASK_STATE_CANCELLED);
  GCancellable *cancellable =
    scope->task != NULL ? g_task_get_cancellable (scope->task) : NULL;
  if (cancellable != NULL)
    g_cancellable_cancel (cancellable);

  g_mutex_lock (&scope->sources_lock);
  sources = g_steal_pointer (&scope->sources);
  scope->sources = g_array_new (FALSE, FALSE, sizeof (guint));
  g_mutex_unlock (&scope->sources_lock);

  for (guint i = 0; i < sources->len; i++)
    {
      guint source_id = g_array_index (sources, guint, i);
      GSource *source = g_main_context_find_source_by_id (scope->context, source_id);
      if (source != NULL)
        g_source_destroy (source);
    }
}

static void
on_followed_cancellable_cancelled (GCancellable *cancellable G_GNUC_UNUSED,
                                   gpointer      user_data)
{
  nuvashalauncher_task_scope_cancel (user_data);
}

void
nuvashalauncher_task_scope_follow_cancellable (NuvashaLauncherTaskScope *scope, GCancellable *cancellable)
{
  FollowedCancellable followed;

  g_return_if_fail (scope != NULL);

  /* No cancellable is nothing to follow: the operation is simply not
     tied to anything else. */
  if (cancellable == NULL)
    return;

  /* Following the operation's own cancellable would call
     nuvashalauncher_task_scope_cancel() recursively when that cancellable is cancelled.
     Only a cancellable owned by some other object belongs here. */
  if (scope->task != NULL && cancellable == g_task_get_cancellable (scope->task))
    return;

  if (g_cancellable_is_cancelled (cancellable))
    {
      nuvashalauncher_task_scope_cancel (scope);
      return;
    }

  g_autoptr (NuvashaLauncherTaskScope) keep = nuvashalauncher_task_scope_ref (scope);
  followed.cancellable = g_object_ref (cancellable);
  followed.handler =
    g_cancellable_connect (cancellable,
                           G_CALLBACK ((void (*) (void))
                                        on_followed_cancellable_cancelled),
                           scope, NULL);
  g_mutex_lock (&scope->sources_lock);
  g_array_append_val (scope->followed, followed);
  g_mutex_unlock (&scope->sources_lock);
}


void
nuvashalauncher_task_scope_take_task (NuvashaLauncherTaskScope *scope)
{
  g_return_if_fail (scope != NULL);
  scope->owns_task = TRUE;
}

/* Thread entry for nuvashalauncher_task_scope_run_worker(). The worker
 * completes the task itself; this records how it ended and lets go of the
 * scope reference the thread was holding. */
static void
scope_worker_thread (GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
  NuvashaLauncherTaskScope *scope = nuvashalauncher_task_scope_peek_attached (task);

  nuvashalauncher_task_scope_set_state (scope, NUVASHALAUNCHER_TASK_STATE_RUNNING);
  scope->worker (task, source, data, cancellable);

  if (!g_task_had_error (task))
    nuvashalauncher_task_scope_set_state (scope, NUVASHALAUNCHER_TASK_STATE_COMPLETED);
  else if (g_cancellable_is_cancelled (cancellable))
    nuvashalauncher_task_scope_set_state (scope, NUVASHALAUNCHER_TASK_STATE_CANCELLED);
  else
    nuvashalauncher_task_scope_set_state (scope, NUVASHALAUNCHER_TASK_STATE_FAILED);

  g_atomic_int_set (&scope->returned, 1);
  scope_try_release_when_done (scope, FALSE);
  nuvashalauncher_task_scope_unref (scope);
}

GTask *
nuvashalauncher_task_new_tagged (GObject             *source_object,
                                 GCancellable        *cancellable,
                                 GAsyncReadyCallback  callback,
                                 gpointer             user_data,
                                 const char          *source_tag)
{
  GTask *task = g_task_new (source_object, cancellable, callback, user_data);

  if (source_tag != NULL)
    g_task_set_source_tag (task, (gpointer) source_tag);
  return task;
}

void
nuvashalauncher_task_run_in_thread (GTask           *task,
                                    GTaskThreadFunc  worker)
{
  g_return_if_fail (G_IS_TASK (task));
  g_return_if_fail (worker != NULL);

  g_task_run_in_thread (task, worker);
}

void
nuvashalauncher_task_scope_run_worker (NuvashaLauncherTaskScope *scope, GTaskThreadFunc worker,
                                       gpointer data, GDestroyNotify destroy)
{
  g_return_if_fail (scope != NULL && scope->task != NULL);

  scope->worker = worker;
  g_task_set_task_data (scope->task, data, destroy);
  g_atomic_int_set (&scope->unref_when_done, TRUE);
  nuvashalauncher_task_scope_ref (scope);
  g_task_run_in_thread (scope->task, scope_worker_thread);
}
