/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Task sequence implementation. */

#include "task-private.h"

struct _NuvashaLauncherTaskSequence
{
  gatomicrefcount refs;
  GTask *task;
  NuvashaLauncherTaskSequenceStep step;
  gpointer user_data;
  GDestroyNotify user_data_free;
  gboolean finished;
};

static void
sequence_finalize (gpointer user_data)
{
  nuvashalauncher_task_sequence_unref (user_data);
}

static void
sequence_finish (NuvashaLauncherTaskSequence *sequence)
{
  if (sequence->user_data_free != NULL)
    {
      sequence->user_data_free (sequence->user_data);
      sequence->user_data_free = NULL;
      sequence->user_data = NULL;
    }

  nuvashalauncher_task_scope_release_attached (sequence->task);
  g_clear_object (&sequence->task);
  nuvashalauncher_task_sequence_unref (sequence);
}

NuvashaLauncherTaskSequence *
nuvashalauncher_task_sequence_ref (NuvashaLauncherTaskSequence *sequence)
{
  g_return_val_if_fail (sequence != NULL, NULL);
  g_atomic_ref_count_inc (&sequence->refs);
  return sequence;
}

void
nuvashalauncher_task_sequence_unref (NuvashaLauncherTaskSequence *sequence)
{
  if (sequence == NULL || !g_atomic_ref_count_dec (&sequence->refs))
    return;

  if (sequence->user_data_free != NULL)
    {
      sequence->user_data_free (sequence->user_data);
      sequence->user_data_free = NULL;
      sequence->user_data = NULL;
    }
  g_clear_object (&sequence->task);
  g_free (sequence);
}

NuvashaLauncherTaskSequence *
nuvashalauncher_task_sequence_new (GCancellable *cancellable,
                       GAsyncReadyCallback callback,
                       gpointer callback_data,
                       NuvashaLauncherTaskSequenceStep step,
                       gpointer user_data,
                       GDestroyNotify user_data_free)
{
  g_autoptr (GCancellable) owned = NULL;
  NuvashaLauncherTaskSequence *sequence = g_new0 (NuvashaLauncherTaskSequence, 1);

  if (cancellable == NULL)
    owned = g_cancellable_new ();

  g_atomic_ref_count_init (&sequence->refs);
  /* Hold one reference for the active sequence until sequence_finish() and one
   * on the GTask so late async callbacks stay safe until task finalization. */
  g_atomic_ref_count_inc (&sequence->refs);
  sequence->task = g_task_new (NULL, cancellable != NULL ? cancellable : owned,
                               callback, callback_data);
  g_task_set_task_data (sequence->task, nuvashalauncher_task_sequence_ref (sequence),
                        sequence_finalize);
  g_task_set_source_tag (sequence->task, "nuvashalauncher-task-sequence");
  g_object_set_data (G_OBJECT (sequence->task), "nuvashalauncher-task-scope-marker",
                     GINT_TO_POINTER (1));
  nuvashalauncher_task_scope_attach_task (sequence->task);
  sequence->step = step;
  sequence->user_data = user_data;
  sequence->user_data_free = user_data_free;
  return sequence;
}

GCancellable *
nuvashalauncher_task_sequence_get_cancellable (const NuvashaLauncherTaskSequence *sequence)
{
  g_return_val_if_fail (sequence != NULL, NULL);
  if (sequence->task == NULL)
    return NULL;
  return g_task_get_cancellable (sequence->task);
}

NuvashaLauncherTaskScope *
nuvashalauncher_task_sequence_scope (NuvashaLauncherTaskSequence *sequence)
{
  NuvashaLauncherTaskScope *scope;

  g_return_val_if_fail (sequence != NULL, NULL);
  if (sequence->task == NULL)
    return NULL;

  /* A scope that takes over a reference of its own: the sequence keeps
     the task running regardless, and this is the reference that lets the
     handle outlive the caller that stored it. */
  scope = g_object_get_data (G_OBJECT (sequence->task), "nuvashalauncher-task-scope");
  if (scope != NULL)
    return nuvashalauncher_task_scope_ref (scope);

  scope = nuvashalauncher_task_scope_from_task (g_object_ref (sequence->task));
  nuvashalauncher_task_scope_take_task (scope);
  return scope;
}

void
nuvashalauncher_task_sequence_start (NuvashaLauncherTaskSequence *sequence)
{
  g_return_if_fail (sequence != NULL);
  g_return_if_fail (sequence->step != NULL);

  if (g_task_return_error_if_cancelled (sequence->task))
    {
      sequence->finished = TRUE;
      sequence_finish (sequence);
      return;
    }

  sequence->step (sequence, sequence->user_data);
}

void
nuvashalauncher_task_sequence_next (NuvashaLauncherTaskSequence *sequence)
{
  g_return_if_fail (sequence != NULL);

  if (sequence->finished)
    return;

  if (g_task_return_error_if_cancelled (sequence->task))
    {
      sequence->finished = TRUE;
      sequence_finish (sequence);
      return;
    }

  sequence->step (sequence, sequence->user_data);
}

void
nuvashalauncher_task_sequence_return_pointer (NuvashaLauncherTaskSequence *sequence,
                                  gpointer result,
                                  GDestroyNotify result_free)
{
  g_return_if_fail (sequence != NULL);

  if (sequence->finished)
    {
      if (result_free != NULL)
        result_free (result);
      return;
    }

  sequence->finished = TRUE;
  g_task_return_pointer (sequence->task, result, result_free);
  sequence_finish (sequence);
}

void
nuvashalauncher_task_sequence_return_error (NuvashaLauncherTaskSequence *sequence, GError *error)
{
  g_return_if_fail (sequence != NULL);

  if (sequence->finished)
    {
      g_clear_error (&error);
      return;
    }

  sequence->finished = TRUE;
  g_task_return_error (sequence->task, error);
  sequence_finish (sequence);
}
