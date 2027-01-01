/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include <gio/gio.h>
#include <glib.h>

#include "content/content-index.h"
#include "util/fs.h"
#include "util/task.h"

typedef struct {
  NuvashaLauncherTaskSequence *sequence;
  guint calls;
  gboolean data_freed;
} SequenceData;

typedef struct {
  GMainLoop *loop;
  char *answer;
} SequenceResult;

static void
sequence_data_free (gpointer user_data)
{
  SequenceData *data = user_data;

  data->data_freed = TRUE;
}

static void
sequence_step (NuvashaLauncherTaskSequence *sequence G_GNUC_UNUSED, gpointer user_data)
{
  SequenceData *data = user_data;

  data->calls++;

  if (data->calls == 1)
    {
      nuvashalauncher_task_sequence_next (data->sequence);
      return;
    }

  nuvashalauncher_task_sequence_return_pointer (data->sequence, g_strdup ("complete"),
                                    g_free);
}

static void
sequence_done (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
               gpointer user_data)
{
  SequenceResult *result_data = user_data;
  g_autoptr (GError) error = NULL;

  result_data->answer =
    g_task_propagate_pointer (G_TASK (result), &error);
  g_assert_no_error (error);
  g_main_loop_quit (result_data->loop);
}

static void
test_sequence_progresses_and_cleans_up (void)
{
  SequenceData data = { 0 };
  SequenceResult result = { 0 };

  result.loop = g_main_loop_new (NULL, FALSE);

  data.sequence = nuvashalauncher_task_sequence_new (NULL, sequence_done, &result,
                                          sequence_step, &data,
                                          sequence_data_free);
  nuvashalauncher_task_sequence_start (data.sequence);
  nuvashalauncher_task_sequence_unref (data.sequence);
  g_main_loop_run (result.loop);

  g_assert_cmpuint (data.calls, ==, 2);
  g_assert_true (data.data_freed);
  g_assert_cmpstr (result.answer, ==, "complete");
  g_free (result.answer);
  g_main_loop_unref (result.loop);
  g_print ("ok - task sequence advances, returns results and frees state\n");
}

static void
test_scope_ids_and_states (void)
{
  g_autoptr (NuvashaLauncherTaskScope) first = nuvashalauncher_task_scope_new (NULL, NULL, NULL, NULL);
  g_autoptr (NuvashaLauncherTaskScope) second = nuvashalauncher_task_scope_new (NULL, NULL, NULL, NULL);

  g_assert_cmpuint (nuvashalauncher_task_scope_get_id (first), >, 0);
  g_assert_cmpuint (nuvashalauncher_task_scope_get_id (first), !=,
                    nuvashalauncher_task_scope_get_id (second));
  g_assert_cmpint (nuvashalauncher_task_scope_get_state (first), ==,
                   NUVASHALAUNCHER_TASK_STATE_QUEUED);

  nuvashalauncher_task_scope_set_state (first, NUVASHALAUNCHER_TASK_STATE_RUNNING);
  g_assert_cmpint (nuvashalauncher_task_scope_get_state (first), ==,
                   NUVASHALAUNCHER_TASK_STATE_RUNNING);
  nuvashalauncher_task_scope_cancel (first);
  g_assert_cmpint (nuvashalauncher_task_scope_get_state (first), ==,
                   NUVASHALAUNCHER_TASK_STATE_CANCELLED);

  nuvashalauncher_task_scope_return_boolean (second, TRUE);
  g_assert_cmpint (nuvashalauncher_task_scope_get_state (second), ==,
                   NUVASHALAUNCHER_TASK_STATE_COMPLETED);
  g_print ("ok - operation ids and lifecycle states are observable\n");
}

typedef struct
{
  GMainLoop *loop;
  gboolean called;
} ContextResult;

static void
custom_context_done (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                     gpointer user_data)
{
  ContextResult *data = user_data;
  g_autoptr (GError) error = NULL;

  g_assert_true (g_task_propagate_boolean (G_TASK (result), &error));
  g_assert_no_error (error);
  data->called = TRUE;
  g_main_loop_quit (data->loop);
}

static void
test_scope_uses_task_context (void)
{
  GMainContext *context = g_main_context_new ();
  ContextResult result = { 0 };
  g_autoptr (NuvashaLauncherTaskScope) scope = NULL;

  result.loop = g_main_loop_new (context, FALSE);
  g_main_context_push_thread_default (context);
  scope = nuvashalauncher_task_scope_new (NULL, NULL, custom_context_done,
                                          &result);
  g_main_context_pop_thread_default (context);

  nuvashalauncher_task_scope_return_boolean_deferred (scope, TRUE);
  g_main_loop_run (result.loop);

  g_assert_true (result.called);
  g_main_loop_unref (result.loop);
  g_main_context_unref (context);
  g_print ("ok - task completions use their thread-default context\n");
}

static void
error_step (NuvashaLauncherTaskSequence *sequence G_GNUC_UNUSED, gpointer user_data)
{
  SequenceData *data = user_data;

  data->calls++;
  nuvashalauncher_task_sequence_return_error (
    data->sequence,
    g_error_new_literal (G_IO_ERROR, G_IO_ERROR_FAILED, "step failed"));
}

static void
error_done (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
            gpointer user_data)
{
  SequenceResult *result_data = user_data;
  g_autoptr (GError) error = NULL;
  gpointer value = g_task_propagate_pointer (G_TASK (result), &error);

  g_assert_null (value);
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_FAILED);
  g_main_loop_quit (result_data->loop);
}

static void
test_sequence_returns_errors (void)
{
  SequenceData data = { 0 };
  SequenceResult result = { 0 };

  result.loop = g_main_loop_new (NULL, FALSE);
  data.sequence = nuvashalauncher_task_sequence_new (NULL, error_done, &result,
                                          error_step, &data,
                                          sequence_data_free);
  nuvashalauncher_task_sequence_start (data.sequence);
  nuvashalauncher_task_sequence_unref (data.sequence);
  g_main_loop_run (result.loop);

  g_assert_cmpuint (data.calls, ==, 1);
  g_assert_true (data.data_freed);
  g_main_loop_unref (result.loop);
  g_print ("ok - task sequence returns errors and frees state\n");
}

static void
cancel_done (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
             gpointer user_data)
{
  SequenceResult *result_data = user_data;
  g_autoptr (GError) error = NULL;
  gpointer value = g_task_propagate_pointer (G_TASK (result), &error);

  g_assert_null (value);
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
  g_main_loop_quit (result_data->loop);
}

static void
test_sequence_honors_cancellation (void)
{
  SequenceData data = { 0 };
  SequenceResult result = { 0 };
  g_autoptr (GCancellable) cancellable = g_cancellable_new ();

  result.loop = g_main_loop_new (NULL, FALSE);
  g_cancellable_cancel (cancellable);
  data.sequence = nuvashalauncher_task_sequence_new (cancellable, cancel_done, &result,
                                          sequence_step, &data,
                                          sequence_data_free);
  nuvashalauncher_task_sequence_start (data.sequence);
  nuvashalauncher_task_sequence_unref (data.sequence);
  g_main_loop_run (result.loop);

  g_assert_cmpuint (data.calls, ==, 0);
  g_assert_true (data.data_freed);
  g_main_loop_unref (result.loop);
  g_print ("ok - task sequence stops before a cancelled step\n");
}

static gboolean
scope_probe (gpointer user_data)
{
  gboolean *ran = user_data;
  *ran = TRUE;
  return G_SOURCE_REMOVE;
}

static gboolean
scope_stress_probe (gpointer user_data)
{
  guint *callbacks = user_data;
  (*callbacks)++;
  return G_SOURCE_REMOVE;
}

/* Everything below is about a source that has already fired.
 * ---------------------------------------------------------- */

/* GLib does not complain when a live source is removed: that is what
 * removal is for. It complains when the id no longer names a source,
 * because then the main loop's bookkeeping is being told to undo
 * something that was never recorded. A tracked id outlives its source,
 * so a scope that removes sources on the way out has to check that the
 * source is still there first, and these tests are what proves it does.
 *
 * The counter catches the complaint the same way test-window does. */
static guint criticals;

static GLogWriterOutput
count_criticals (GLogLevelFlags   log_level,
                 const GLogField *fields,
                 gsize            n_fields,
                 gpointer         user_data)
{
  (void) user_data;

  if ((log_level & G_LOG_LEVEL_CRITICAL) != 0)
    criticals++;

  return g_log_writer_default (log_level, fields, n_fields, NULL);
}

static gboolean
already_fired_probe (gpointer user_data)
{
  guint *fired = user_data;
  (*fired)++;
  return G_SOURCE_REMOVE;
}

/* Hands back the id of a source that has run and been destroyed, so the
 * id names nothing by the time it is returned. */
static guint
fire_and_dissolve (guint *fired)
{
  guint source = g_timeout_add (1, already_fired_probe, fired);

  while (*fired == 0)
    g_main_context_iteration (NULL, FALSE);

  g_assert_cmpuint (*fired, ==, 1);
  g_assert_null (g_main_context_find_source_by_id (NULL, source));

  return source;
}

static void
test_scope_free_releases_a_source_that_fired (void)
{
  guint fired = 0;
  guint before = criticals;
  g_autoptr (GCancellable) cancellable = g_cancellable_new ();
  NuvashaLauncherTaskScope *scope = nuvashalauncher_task_scope_new (NULL, cancellable, NULL, NULL);
  guint source = fire_and_dissolve (&fired);

  nuvashalauncher_task_scope_track_source (scope, source);
  nuvashalauncher_task_scope_unref (scope);

  g_assert_cmpuint (criticals, ==, before);
  g_print ("ok - freeing a scope releases a source that already fired\n");
}

static void
test_scope_cancel_releases_a_source_that_fired (void)
{
  guint fired = 0;
  guint before = criticals;
  g_autoptr (GCancellable) cancellable = g_cancellable_new ();
  NuvashaLauncherTaskScope *scope = nuvashalauncher_task_scope_new (NULL, cancellable, NULL, NULL);
  guint source = fire_and_dissolve (&fired);

  nuvashalauncher_task_scope_track_source (scope, source);
  nuvashalauncher_task_scope_cancel (scope);
  nuvashalauncher_task_scope_unref (scope);

  g_assert_cmpuint (criticals, ==, before);
  g_print ("ok - cancelling a scope releases a source that already fired\n");
}

static void
test_scope_removes_a_source_that_fired (void)
{
  guint fired = 0;
  guint before = criticals;
  g_autoptr (GCancellable) cancellable = g_cancellable_new ();
  NuvashaLauncherTaskScope *scope = nuvashalauncher_task_scope_new (NULL, cancellable, NULL, NULL);
  guint source = fire_and_dissolve (&fired);

  nuvashalauncher_task_scope_track_source (scope, source);
  nuvashalauncher_task_scope_remove_source (scope, source);
  nuvashalauncher_task_scope_unref (scope);

  g_assert_cmpuint (criticals, ==, before);
  g_print ("ok - removing one spent source leaves the rest of the scope\n");
}

static void
test_scope_releases_mixed_sources (void)
{
  guint fired = 0;
  gboolean live_ran = FALSE;
  guint before = criticals;
  g_autoptr (GCancellable) cancellable = g_cancellable_new ();
  NuvashaLauncherTaskScope *scope = nuvashalauncher_task_scope_new (NULL, cancellable, NULL, NULL);
  guint spent = fire_and_dissolve (&fired);
  guint live = g_idle_add (scope_probe, &live_ran);

  nuvashalauncher_task_scope_track_source (scope, spent);
  nuvashalauncher_task_scope_track_source (scope, live);
  nuvashalauncher_task_scope_unref (scope);

  while (g_main_context_pending (NULL))
    g_main_context_iteration (NULL, FALSE);

  g_assert_false (live_ran);
  g_assert_cmpuint (criticals, ==, before);
  g_print ("ok - a scope with both spent and live sources cleans up once\n");
}

static void
test_scope_cancels_owned_sources (void)
{
  gboolean ran = FALSE;
  g_autoptr (GCancellable) cancellable = g_cancellable_new ();
  NuvashaLauncherTaskScope *scope = nuvashalauncher_task_scope_new (NULL, cancellable, NULL, NULL);
  guint source = g_idle_add (scope_probe, &ran);

  nuvashalauncher_task_scope_track_source (scope, source);
  nuvashalauncher_task_scope_cancel (scope);
  while (g_main_context_pending (NULL))
    g_main_context_iteration (NULL, FALSE);

  g_assert_false (ran);
  nuvashalauncher_task_scope_unref (scope);
  g_print ("ok - task scopes cancel and release owned sources\n");
}

static void
test_scope_cancellation_stress (void)
{
  guint callbacks = 0;

  for (guint i = 0; i < 1000; i++)
    {
      g_autoptr (GCancellable) cancellable = g_cancellable_new ();
      NuvashaLauncherTaskScope *scope = nuvashalauncher_task_scope_new (NULL, cancellable, NULL,
                                                NULL);
      guint source = g_idle_add_full (
        G_PRIORITY_DEFAULT, scope_stress_probe, &callbacks, NULL);

      nuvashalauncher_task_scope_track_source (scope, source);
      nuvashalauncher_task_scope_cancel (scope);
      nuvashalauncher_task_scope_unref (scope);
    }

  while (g_main_context_pending (NULL))
    g_main_context_iteration (NULL, FALSE);

  g_assert_cmpuint (callbacks, ==, 0);
  g_print ("ok - task scope cancellation remains leak-free under stress\n");
}

static void
test_scope_reference_keeps_operation_alive (void)
{
  NuvashaLauncherTaskScope *scope = nuvashalauncher_task_scope_new (NULL, NULL, NULL, NULL);
  NuvashaLauncherTaskScope *held = nuvashalauncher_task_scope_ref (scope);
  g_autoptr (GCancellable) cancellable =
    g_object_ref (nuvashalauncher_task_scope_get_cancellable (held));

  nuvashalauncher_task_scope_unref (scope);
  g_assert_true (g_cancellable_is_cancelled (cancellable) == FALSE);
  nuvashalauncher_task_scope_cancel (held);
  g_assert_true (g_cancellable_is_cancelled (cancellable));
  g_autoptr (GTask) task = g_object_ref (nuvashalauncher_task_scope_task (held));
  nuvashalauncher_task_scope_unref (held);
  g_assert_null (nuvashalauncher_task_scope_peek_attached (task));

  g_print ("ok - task scope references keep operation state alive\n");
}

/* The handle an operation hands back has to be releasable from its own
 * completion callback, which means the callback must not run before the
 * constructor has returned it. */
typedef struct
{
  NuvashaLauncherTaskScope *operation;
  gboolean finished;
  gpointer value;
  char *path;
  GError *error;
} DeferredWait;

static void
deferred_done (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
               gpointer user_data)
{
  DeferredWait *wait = user_data;

  wait->finished = TRUE;
  wait->value = g_task_propagate_pointer (G_TASK (result), &wait->error);
  wait->path = wait->value;
  nuvashalauncher_task_scope_unref (wait->operation);
  wait->operation = NULL;
}

static void
test_immediate_failure_completes_after_the_constructor (void)
{
  DeferredWait wait = { 0 };

  wait.operation = nuvashalauncher_task_scope_new (NULL, NULL, deferred_done, &wait);
  nuvashalauncher_task_scope_return_error_deferred (
    wait.operation,
    g_error_new_literal (G_IO_ERROR, G_IO_ERROR_FAILED, "nothing to do"));

  g_assert_false (wait.finished);
  g_assert_nonnull (wait.operation);

  while (g_main_context_pending (NULL))
    g_main_context_iteration (NULL, FALSE);

  g_assert_true (wait.finished);
  g_assert_null (wait.value);
  g_assert_error (wait.error, G_IO_ERROR, G_IO_ERROR_FAILED);
  g_clear_error (&wait.error);

  /* The pointer and boolean shapes carry the same guarantee: the answer
   * arrives with its value, and it arrives after the constructor. */
  wait.finished = FALSE;
  wait.value = NULL;
  wait.operation = nuvashalauncher_task_scope_new (NULL, NULL, deferred_done, &wait);
  nuvashalauncher_task_scope_return_pointer_deferred (wait.operation,
                                          g_strdup ("/a/path"), g_free);
  g_assert_false (wait.finished);

  while (g_main_context_pending (NULL))
    g_main_context_iteration (NULL, FALSE);

  g_assert_true (wait.finished);
  g_assert_no_error (wait.error);
  g_assert_cmpstr (wait.path, ==, "/a/path");
  g_clear_pointer (&wait.path, g_free);
  wait.value = NULL;
  g_print ("ok - an operation that finishes at once still returns its handle\n");
}

/* A cancel button that belongs to a row the caller does not own still has
 * to stop the operation. */
typedef struct
{
  NuvashaLauncherTaskScope *operation;
  gboolean finished;
  gboolean cancelled;
  GError *error;
} FollowedWait;

static void
followed_done (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
               gpointer user_data)
{
  FollowedWait *wait = user_data;

  wait->finished = TRUE;
  g_task_propagate_boolean (G_TASK (result), &wait->error);
  nuvashalauncher_task_scope_unref (wait->operation);
  wait->operation = NULL;
}

static gboolean
followed_report_cancelled (gpointer user_data)
{
  FollowedWait *wait = user_data;

  wait->cancelled = nuvashalauncher_task_scope_return_error_if_cancelled (wait->operation);
  return G_SOURCE_REMOVE;
}

static void
test_scope_follows_a_cancellable_it_does_not_own (void)
{
  FollowedWait wait = { 0 };
  g_autoptr (GCancellable) row = g_cancellable_new ();
  g_autoptr (GCancellable) own = NULL;
  guint before = criticals;

  wait.operation = nuvashalauncher_task_scope_new (NULL, NULL, followed_done, &wait);
  own = g_object_ref (nuvashalauncher_task_scope_get_cancellable (wait.operation));
  nuvashalauncher_task_scope_follow_cancellable (wait.operation, row);

  g_assert_false (g_cancellable_is_cancelled (own));
  g_cancellable_cancel (row);
  g_assert_true (g_cancellable_is_cancelled (own));

  nuvashalauncher_task_scope_track_source (
    wait.operation, g_idle_add (followed_report_cancelled, &wait));

  while (g_main_context_pending (NULL))
    g_main_context_iteration (NULL, FALSE);

  g_assert_true (wait.finished);
  g_assert_true (wait.cancelled);
  g_assert_error (wait.error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
  g_clear_error (&wait.error);
  g_assert_cmpuint (criticals, ==, before);
  g_print ("ok - an operation follows a cancellable owned by its caller\n");
}

/* The shape that broke a modpack download: the operation is completed, and
 * the code that completed it then frees state that borrows the scope.
 * That state has to find the scope still there. */
typedef struct
{
  NuvashaLauncherTaskScope *scope;
} BorrowedState;

static void
borrowed_done (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
               gpointer user_data)
{
  (void) user_data;
  g_task_propagate_boolean (G_TASK (result), NULL);
}

static void
borrowed_state_free (BorrowedState *state)
{
  /* This is what every request cleanup does: it takes the scope's sources
     away. It must run against a scope that is still alive. */
  if (state->scope != NULL)
    nuvashalauncher_task_scope_remove_source (state->scope, 0);

  g_free (state);
}

static void
test_a_released_operation_outlives_the_code_that_completed_it (void)
{
  BorrowedState *state = g_new0 (BorrowedState, 1);
  guint before = criticals;

  state->scope = nuvashalauncher_task_scope_unref_when_done (
    nuvashalauncher_task_scope_new (NULL, NULL, borrowed_done, NULL));

  /* The completion runs from inside this call, as it does for an
     operation that finds out it has nothing to do. */
  nuvashalauncher_task_scope_return_boolean (state->scope, TRUE);

  borrowed_state_free (state);

  while (g_main_context_pending (NULL))
    g_main_context_iteration (NULL, FALSE);

  g_assert_cmpuint (criticals, ==, before);
  g_print ("ok - a released operation outlives the code that completed it\n");
}

/* Public callers commonly release their owned handle from the completion
 * callback. The scope must therefore remain alive until the whole
 * g_task_return_* call has returned, not merely until the callback starts. */
typedef struct
{
  NuvashaLauncherTaskScope *scope;
} CallbackRelease;

static void
callback_releases_operation (GObject *source G_GNUC_UNUSED,
                             GAsyncResult *result,
                             gpointer user_data)
{
  CallbackRelease *release = user_data;

  g_task_propagate_boolean (G_TASK (result), NULL);
  nuvashalauncher_task_scope_unref (release->scope);
  release->scope = NULL;
}

static void
test_callback_can_release_owned_operation (void)
{
  CallbackRelease release = { NULL };
  guint before = criticals;

  release.scope = nuvashalauncher_task_scope_new (NULL, NULL,
                                      callback_releases_operation, &release);
  nuvashalauncher_task_scope_return_boolean (release.scope, TRUE);

  while (g_main_context_pending (NULL))
    g_main_context_iteration (NULL, FALSE);

  g_assert_null (release.scope);
  g_assert_cmpuint (criticals, ==, before);
  g_print ("ok - the completion callback can release its operation\n");
}

static void
test_scope_does_not_follow_its_own_cancellable (void)
{
  g_autoptr (NuvashaLauncherTaskScope) scope = nuvashalauncher_task_scope_new (NULL, NULL, NULL, NULL);
  guint before = criticals;

  nuvashalauncher_task_scope_follow_cancellable (scope,
                                    nuvashalauncher_task_scope_get_cancellable (scope));
  nuvashalauncher_task_scope_cancel (scope);

  g_assert_cmpuint (criticals, ==, before);
  g_print ("ok - a scope does not recursively follow itself\n");
}

/* A step that starts nothing and finishes nothing, so the test decides
 * when and how the sequence completes. */
static void
manual_step (NuvashaLauncherTaskSequence *sequence G_GNUC_UNUSED, gpointer user_data)
{
  guint *steps = user_data;
  (*steps)++;
}

/* Completing a sequence twice used to read the finished flag out of freed
 * memory: the flag was written and the struct freed together, so it could
 * never be seen as set. The sequence now lives as long as the task, which
 * is what makes the flag mean anything at all. */
static void
test_sequence_survives_completing_twice (void)
{
  guint steps = 0;
  SequenceResult result = { 0 };
  NuvashaLauncherTaskSequence *sequence;
  g_autofree char *first = g_strdup ("the one that counts");

  result.loop = g_main_loop_new (NULL, FALSE);

  sequence = nuvashalauncher_task_sequence_new (NULL, sequence_done, &result, manual_step,
                                    &steps, NULL);
  nuvashalauncher_task_sequence_ref (sequence);
  nuvashalauncher_task_sequence_start (sequence);
  nuvashalauncher_task_sequence_unref (sequence);
  g_assert_cmpuint (steps, ==, 1);

  nuvashalauncher_task_sequence_return_pointer (sequence, g_steal_pointer (&first),
                                    g_free);

  /* Every way a late completion can arrive, each of which has to stop
     rather than act on state that is gone. The results handed to the
     ones that stop have to be released, which is what the result_free
     and the error are for. */
  nuvashalauncher_task_sequence_return_pointer (sequence, g_strdup ("again"), g_free);
  nuvashalauncher_task_sequence_return_error (sequence,
                                  g_error_new_literal (G_IO_ERROR,
                                                       G_IO_ERROR_FAILED,
                                                       "again"));
  nuvashalauncher_task_sequence_next (sequence);

  g_main_loop_run (result.loop);

  /* The caller-owned reference keeps a late completion safe after the
   * result callback has released the task's reference. */
  nuvashalauncher_task_sequence_return_pointer (sequence, g_strdup ("late"), g_free);
  nuvashalauncher_task_sequence_unref (sequence);

  /* One step, one completion, and the value the first one carried. */
  g_assert_cmpuint (steps, ==, 1);
  g_assert_cmpstr (result.answer, ==, "the one that counts");
  g_free (result.answer);

  g_main_loop_unref (result.loop);
  g_print ("ok - a sequence completed twice stays finished\n");
}

static void
test_sequence_scope_survives_task_completion (void)
{
  SequenceData data = { 0 };
  SequenceResult result = { 0 };
  g_autoptr (NuvashaLauncherTaskScope) scope = NULL;

  result.loop = g_main_loop_new (NULL, FALSE);
  data.sequence = nuvashalauncher_task_sequence_new (NULL, sequence_done, &result,
                                          sequence_step, &data,
                                          sequence_data_free);
  scope = nuvashalauncher_task_sequence_scope (data.sequence);
  nuvashalauncher_task_sequence_start (data.sequence);
  nuvashalauncher_task_sequence_unref (data.sequence);
  g_main_loop_run (result.loop);

  /* Cancelling or inspecting a retained operation handle after the sequence's
   * underlying GTask has finalized must not touch a dangling GTask pointer. */
  g_assert_null (nuvashalauncher_task_scope_get_cancellable (scope));
  nuvashalauncher_task_scope_cancel (scope);

  g_free (result.answer);
  g_main_loop_unref (result.loop);
  g_print ("ok - retained sequence scope outlives its completed GTask safely\n");
}

typedef struct {
  GMainLoop *loop;
  guint remaining;
} ThreadedCancelWait;

static void
on_threaded_index_done (GObject *source G_GNUC_UNUSED,
                        GAsyncResult *result,
                        gpointer user_data)
{
  ThreadedCancelWait *wait = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) entries =
    nuvashalauncher_content_index_load_finish (result, &error);

  if (--wait->remaining == 0)
    g_main_loop_quit (wait->loop);
}

static void
on_threaded_remove_done (GObject *source G_GNUC_UNUSED,
                         GAsyncResult *result,
                         gpointer user_data)
{
  ThreadedCancelWait *wait = user_data;
  g_autoptr (GError) error = NULL;

  (void) nuvashalauncher_fs_remove_tree_finish (result, &error);
  if (--wait->remaining == 0)
    g_main_loop_quit (wait->loop);
}

static void
test_threaded_scope_survives_early_cancel_and_unref (void)
{
  guint before = criticals;
  g_autofree char *root = g_dir_make_tmp ("nuvashalauncher-thread-scope-XXXXXX", NULL);
  g_autofree char *tree = g_build_filename (root, "tree", NULL);
  ThreadedCancelWait wait = { 0 };

  g_assert_nonnull (root);
  g_assert_true (nuvashalauncher_fs_make_directory (tree, 0755, NULL));

  wait.loop = g_main_loop_new (NULL, FALSE);
  wait.remaining = 2;

  /* Start worker-thread operations and immediately cancel + unref their
   * scopes on the main thread before the worker threads finish. The worker
   * threads must keep their own scope reference until they return. */
  NuvashaLauncherTaskScope *index_scope =
    nuvashalauncher_content_index_load_async (root, NUVASHALAUNCHER_CONTENT_MOD,
                                              on_threaded_index_done, &wait);
  nuvashalauncher_task_scope_cancel (index_scope);
  nuvashalauncher_task_scope_unref (index_scope);

  NuvashaLauncherTaskScope *remove_scope =
    nuvashalauncher_fs_remove_tree_async (tree, on_threaded_remove_done, &wait);
  nuvashalauncher_task_scope_cancel (remove_scope);
  nuvashalauncher_task_scope_unref (remove_scope);

  g_main_loop_run (wait.loop);
  g_main_loop_unref (wait.loop);
  nuvashalauncher_fs_remove_tree (root);

  g_assert_cmpuint (criticals, ==, before);
  g_print ("ok - threaded task scopes survive early cancel and unref\n");
}

typedef struct {
  GMainLoop *loop;
  gint remaining;
  gint completed;
  gint cancelled;
} ConcurrentCancelState;

static void
concurrent_worker_func (GTask        *task,
                        gpointer      source_object G_GNUC_UNUSED,
                        gpointer      task_data,
                        GCancellable *cancellable)
{
  guint idx = GPOINTER_TO_UINT (task_data);
  if (idx % 3 == 0)
    g_usleep ((gulong) ((idx % 7) * 500));

  if (g_cancellable_is_cancelled (cancellable))
    {
      g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_CANCELLED, "cancelled");
      return;
    }

  g_task_return_boolean (task, TRUE);
}

static void
concurrent_worker_done (GObject      *source G_GNUC_UNUSED,
                        GAsyncResult *result,
                        gpointer      user_data)
{
  ConcurrentCancelState *state = user_data;
  g_autoptr (GError) error = NULL;
  gboolean ok = g_task_propagate_boolean (G_TASK (result), &error);

  if (ok)
    {
      g_assert_no_error (error);
      state->completed++;
    }
  else
    {
      g_assert_error (error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
      state->cancelled++;
    }

  state->remaining--;
  if (state->remaining == 0)
    g_main_loop_quit (state->loop);
}

static void
test_scope_concurrent_cancellation_stress (void)
{
  enum { TASK_COUNT = 64 };
  ConcurrentCancelState state = {
    .loop = g_main_loop_new (NULL, FALSE),
    .remaining = TASK_COUNT,
    .completed = 0,
    .cancelled = 0,
  };
  NuvashaLauncherTaskScope *scopes[TASK_COUNT];

  for (guint i = 0; i < TASK_COUNT; i++)
    {
      scopes[i] = nuvashalauncher_task_scope_new (NULL, NULL, concurrent_worker_done, &state);
      GTask *task = nuvashalauncher_task_scope_task (scopes[i]);
      g_task_set_task_data (task, GUINT_TO_POINTER (i), NULL);
      if (i % 4 == 0)
        nuvashalauncher_task_scope_cancel (scopes[i]);
      g_task_run_in_thread (task, concurrent_worker_func);
    }

  /* Race cancellation from main thread against running thread-pool workers. */
  for (guint i = 0; i < TASK_COUNT; i++)
    {
      if (i % 2 == 1)
        nuvashalauncher_task_scope_cancel (scopes[i]);
      nuvashalauncher_task_scope_unref (scopes[i]);
    }

  g_main_loop_run (state.loop);
  g_main_loop_unref (state.loop);

  g_assert_cmpint (state.completed + state.cancelled, ==, TASK_COUNT);
  g_assert_cmpint (state.cancelled, >, 0);
  g_print ("ok - 64 concurrent thread-pool task scopes survive cancel races\n");
}

static void
test_attached_scope_validation (void)
{
  g_autoptr (GTask) task = g_task_new (NULL, NULL, NULL, NULL);
  GAsyncResult *result = G_ASYNC_RESULT (task);
  g_task_set_source_tag (task, "test-operation");

  g_assert_null (nuvashalauncher_task_scope_peek_attached (task));
  g_assert_false (nuvashalauncher_task_result_is_valid (result, NULL));

  nuvashalauncher_task_scope_attach_task (task);
  g_assert_nonnull (nuvashalauncher_task_scope_peek_attached (task));
  g_assert_true (nuvashalauncher_task_result_is_valid (result, NULL));
  g_assert_true (nuvashalauncher_task_result_is_valid (result, "test-operation"));
  g_assert_false (nuvashalauncher_task_result_is_valid (result, "other-operation"));
}

int
main (int argc, char **argv)
{
  (void) argc;
  (void) argv;

  g_log_set_writer_func (count_criticals, NULL, NULL);

  g_print ("# Task sequence\n");
  test_sequence_progresses_and_cleans_up ();
  test_sequence_returns_errors ();
  test_sequence_honors_cancellation ();
  test_sequence_survives_completing_twice ();
  test_sequence_scope_survives_task_completion ();
  test_threaded_scope_survives_early_cancel_and_unref ();
  test_scope_concurrent_cancellation_stress ();
  test_scope_cancels_owned_sources ();
  test_scope_cancellation_stress ();
  test_scope_reference_keeps_operation_alive ();
  test_immediate_failure_completes_after_the_constructor ();
  test_scope_follows_a_cancellable_it_does_not_own ();
  test_a_released_operation_outlives_the_code_that_completed_it ();
  test_callback_can_release_owned_operation ();
  test_scope_does_not_follow_its_own_cancellable ();
  test_attached_scope_validation ();
  test_scope_ids_and_states ();
  test_scope_uses_task_context ();

  g_print ("# Task scope and sources it has already lost\n");
  test_scope_free_releases_a_source_that_fired ();
  test_scope_cancel_releases_a_source_that_fired ();
  test_scope_removes_a_source_that_fired ();
  test_scope_releases_mixed_sources ();
  return 0;
}
