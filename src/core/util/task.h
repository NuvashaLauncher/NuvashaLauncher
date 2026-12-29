/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_TASK_H
#define NUVASHALAUNCHER_TASK_H

#include <gio/gio.h>

G_BEGIN_DECLS

/* TRUE when running under the test suite's fast-timer mode. */
static inline gboolean
nuvashalauncher_task_use_fast_timers (void)
{
  return g_getenv ("NUVASHALAUNCHER_TEST_FAST_TIMERS") != NULL;
}

typedef struct _NuvashaLauncherTaskSequence NuvashaLauncherTaskSequence;
typedef struct _NuvashaLauncherTaskScope NuvashaLauncherTaskScope;
typedef enum {
  NUVASHALAUNCHER_TASK_STATE_QUEUED,
  NUVASHALAUNCHER_TASK_STATE_RUNNING,
  NUVASHALAUNCHER_TASK_STATE_RETRYING,
  NUVASHALAUNCHER_TASK_STATE_COMPLETED,
  NUVASHALAUNCHER_TASK_STATE_FAILED,
  NUVASHALAUNCHER_TASK_STATE_CANCELLED,
  NUVASHALAUNCHER_TASK_STATE_CLEANING
} NuvashaLauncherTaskState;
typedef void (*NuvashaLauncherTaskSequenceStep) (NuvashaLauncherTaskSequence *sequence,
                                     gpointer         user_data);

/* A small sequential async-task runner. A step starts one asynchronous
 * operation and calls nuvashalauncher_task_sequence_next() from its completion callback.
 * The sequence owns @user_data until it completes or fails.
 *
 * Completing a sequence frees its step state. Keep a reference with
 * nuvashalauncher_task_sequence_ref() when an asynchronous callback may use the
 * sequence after the completion callback has run. The caller owns the
 * reference returned by this constructor and must release it with
 * nuvashalauncher_task_sequence_unref(), normally after starting the sequence. */
NuvashaLauncherTaskSequence *nuvashalauncher_task_sequence_new (GCancellable *cancellable,
                                        GAsyncReadyCallback callback,
                                        gpointer callback_data,
                                        NuvashaLauncherTaskSequenceStep step,
                                        gpointer user_data,
                                        GDestroyNotify user_data_free);
NuvashaLauncherTaskSequence *nuvashalauncher_task_sequence_ref (NuvashaLauncherTaskSequence *sequence);
void nuvashalauncher_task_sequence_unref (NuvashaLauncherTaskSequence *sequence);
void nuvashalauncher_task_sequence_start (NuvashaLauncherTaskSequence *sequence);
void nuvashalauncher_task_sequence_next (NuvashaLauncherTaskSequence *sequence);
GCancellable *nuvashalauncher_task_sequence_get_cancellable (const NuvashaLauncherTaskSequence *sequence);
/* An operation handle for the sequence, for a caller that wants to stop it
 * or to hold one thing for the whole run. It holds its own reference on the
 * task, so releasing it does not stop the sequence. */
NuvashaLauncherTaskScope *nuvashalauncher_task_sequence_scope (NuvashaLauncherTaskSequence *sequence);
void nuvashalauncher_task_sequence_return_pointer (NuvashaLauncherTaskSequence *sequence,
                                       gpointer result,
                                       GDestroyNotify result_free);
void nuvashalauncher_task_sequence_return_error (NuvashaLauncherTaskSequence *sequence,
                                     GError *error);

/* Owned operation state for asynchronous work. The scope owns the task's
 * source IDs and removes them before its task data is destroyed. Each owner
 * must hold a reference until it no longer needs the operation; this makes
 * it safe to hand one operation to both the task data and a caller. */
NuvashaLauncherTaskScope *nuvashalauncher_task_scope_new_tagged (GObject *source_object,
                                          GCancellable *cancellable,
                                          GAsyncReadyCallback callback,
                                          gpointer user_data,
                                          const char *source_tag);
#define nuvashalauncher_task_scope_new(source_object, cancellable, callback, user_data) \
  nuvashalauncher_task_scope_new_tagged ((GObject *) (source_object), (cancellable), (callback), \
                                 (user_data), G_STRFUNC)
NuvashaLauncherTaskScope *nuvashalauncher_task_scope_ref (NuvashaLauncherTaskScope *scope);
void nuvashalauncher_task_scope_unref (NuvashaLauncherTaskScope *scope);
guint64 nuvashalauncher_task_scope_get_id (const NuvashaLauncherTaskScope *scope);
NuvashaLauncherTaskState nuvashalauncher_task_scope_get_state (const NuvashaLauncherTaskScope *scope);
void nuvashalauncher_task_scope_set_source_tag (NuvashaLauncherTaskScope *scope,
                                        gpointer          source_tag);
/* A NULL expected tag accepts any tagged task from this module. */
gboolean nuvashalauncher_task_result_is_valid (GAsyncResult *result,
                                       const char *expected_tag);
void nuvashalauncher_task_scope_set_state (NuvashaLauncherTaskScope *scope, NuvashaLauncherTaskState state);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (NuvashaLauncherTaskScope, nuvashalauncher_task_scope_unref)
GCancellable *nuvashalauncher_task_scope_get_cancellable (const NuvashaLauncherTaskScope *scope);
void nuvashalauncher_task_scope_set_check_cancellable (NuvashaLauncherTaskScope *scope,
                                           gboolean       check);
gboolean nuvashalauncher_task_scope_return_error_if_cancelled (NuvashaLauncherTaskScope *scope);
void nuvashalauncher_task_scope_return_pointer (NuvashaLauncherTaskScope *scope,
                                    gpointer       result,
                                    GDestroyNotify result_free);
void nuvashalauncher_task_scope_return_boolean (NuvashaLauncherTaskScope *scope, gboolean result);
void nuvashalauncher_task_scope_return_error (NuvashaLauncherTaskScope *scope, GError *error);

/* Completes an operation that has nothing to wait for. The callback runs
 * from an idle, never from inside the *_async() call, so a caller can
 * always store the handle it has to release in the callback. A constructor
 * that can answer on the spot uses these instead of the plain returns. */
void nuvashalauncher_task_scope_return_pointer_deferred (NuvashaLauncherTaskScope *scope,
                                              gpointer       result,
                                              GDestroyNotify result_free);
void nuvashalauncher_task_scope_return_error_deferred (NuvashaLauncherTaskScope *scope, GError *error);
void nuvashalauncher_task_scope_return_boolean_deferred (NuvashaLauncherTaskScope *scope,
                                            gboolean result);
void nuvashalauncher_task_scope_track_source (NuvashaLauncherTaskScope *scope, guint source_id);
void nuvashalauncher_task_scope_remove_source (NuvashaLauncherTaskScope *scope, guint source_id);
void nuvashalauncher_task_scope_forget_source (NuvashaLauncherTaskScope *scope, guint source_id);
void nuvashalauncher_task_scope_cancel (NuvashaLauncherTaskScope *scope);

/* Hands the caller's reference back: the operation releases itself once
 * it completes. For work whose answer nobody is waiting for, where the
 * handle exists only to be able to cancel the work. Returns @scope so it
 * can be chained onto a call that hands one back.
 *
 * The release happens on the next main-loop turn, never inside the
 * completion itself: state that borrows the scope is usually freed right
 * after the operation completes, and it must still find the scope there. */
NuvashaLauncherTaskScope *nuvashalauncher_task_scope_unref_when_done (NuvashaLauncherTaskScope *scope);

/* Hands the caller's reference back and ties the operation to
 * @cancellable. For work whose answer nobody is waiting for but which
 * still has to stop when whatever asked for it is stopped. */
void nuvashalauncher_task_scope_release_when_done (NuvashaLauncherTaskScope *scope,
                                       GCancellable *cancellable);

/* Cancels @scope whenever @cancellable is cancelled, for an operation
 * whose cancel button belongs to an object the caller does not own. A
 * NULL @cancellable ties the operation to nothing. The scope stops
 * watching when its last reference goes away. */
void nuvashalauncher_task_scope_follow_cancellable (NuvashaLauncherTaskScope *scope,
                                        GCancellable *cancellable);

/* Bridge for operations implemented on top of an existing GTask.
 * Public callers own NuvashaLauncherTaskScope; the task keeps its own reference. */
/* Borrowed, or NULL when no scope is attached. */
NuvashaLauncherTaskScope *nuvashalauncher_task_scope_peek_attached (GTask *task);
NuvashaLauncherTaskScope *nuvashalauncher_task_scope_from_task (GTask *task);
void nuvashalauncher_task_scope_attach_task (GTask *task);
void nuvashalauncher_task_scope_release_attached (GTask *task);
GTask *nuvashalauncher_task_scope_task (const NuvashaLauncherTaskScope *scope);
void nuvashalauncher_task_scope_take_task (NuvashaLauncherTaskScope *scope);

/* Centralized GTask creation and thread dispatch helpers for callers that
 * expose GAsyncResult directly without returning NuvashaLauncherTaskScope. */
GTask *nuvashalauncher_task_new_tagged (GObject             *source_object,
                                        GCancellable        *cancellable,
                                        GAsyncReadyCallback  callback,
                                        gpointer             user_data,
                                        const char          *source_tag);
#define nuvashalauncher_task_new(source_object, cancellable, callback, user_data) \
  nuvashalauncher_task_new_tagged ((GObject *) (source_object), (cancellable), (callback), \
                                   (user_data), G_STRFUNC)
void nuvashalauncher_task_run_in_thread (GTask           *task,
                                         GTaskThreadFunc  worker);

/* Runs @worker on a thread for a scope made with nuvashalauncher_task_scope_new().
 * The worker completes the task with g_task_return_*(). The task owns @data
 * until after the callback returns. This hands the caller's scope reference
 * over: the scope releases itself when the worker finishes. Take a reference
 * first to keep a handle for cancelling. */
void nuvashalauncher_task_scope_run_worker (NuvashaLauncherTaskScope *scope, GTaskThreadFunc worker,
                                            gpointer data, GDestroyNotify destroy);

/* Cancellable watch with caller-owned callback data. */
guint nuvashalauncher_cancellable_watch (GCancellable  *cancellable,
                                         GSourceFunc    callback,
                                         gpointer       user_data,
                                         GDestroyNotify notify);

G_END_DECLS

#endif /* NUVASHALAUNCHER_TASK_H */
