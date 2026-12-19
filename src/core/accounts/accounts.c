#define _GNU_SOURCE

/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "accounts.h"
#include "accounts-private.h"
#include "auth-microsoft.h"
#include "util/i18n.h"
#include "secret-store.h"
#include "util/task-private.h"

#include <string.h>

GQuark
nuvashalauncher_accounts_error_quark (void)
{
  return g_quark_from_static_string ("nuvashalauncher-accounts-error");
}

/* ---------------------------------------------------------- *
 * One account
 * ---------------------------------------------------------- */

void
nuvashalauncher_secure_clear_string (char **str_ptr)
{
  if (str_ptr != NULL && *str_ptr != NULL)
    {
      explicit_bzero (*str_ptr, strlen (*str_ptr));
      g_free (*str_ptr);
      *str_ptr = NULL;
    }
}

void
nuvashalauncher_account_free (NuvashaLauncherAccount *account)
{
  if (account == NULL)
    return;

  g_free (account->id);
  g_free (account->name);
  g_free (account->uuid);
  nuvashalauncher_secure_clear_string (&account->access_token);
  nuvashalauncher_secure_clear_string (&account->refresh_token);
  g_free (account->avatar_url);
  g_free (account->skin_model);
  g_free (account->cape_id);
  g_free (account->cape_alias);
  g_free (account->cape_url);
  g_free (account);
}

NuvashaLauncherAccount *
nuvashalauncher_account_copy (const NuvashaLauncherAccount *account)
{
  NuvashaLauncherAccount *copy = NULL;

  g_return_val_if_fail (account != NULL, NULL);

  copy = g_new0 (NuvashaLauncherAccount, 1);
  *copy = *account;
  copy->id = g_strdup (account->id);
  copy->name = g_strdup (account->name);
  copy->uuid = g_strdup (account->uuid);
  copy->access_token = g_strdup (account->access_token);
  copy->refresh_token = g_strdup (account->refresh_token);
  copy->avatar_url = g_strdup (account->avatar_url);
  copy->skin_model = g_strdup (account->skin_model);
  copy->cape_id = g_strdup (account->cape_id);
  copy->cape_alias = g_strdup (account->cape_alias);
  copy->cape_url = g_strdup (account->cape_url);

  return copy;
}

const char *
nuvashalauncher_account_type_name (NuvashaLauncherAccountType type)
{
  return type == NUVASHALAUNCHER_ACCOUNT_MICROSOFT ? _("Microsoft") : _("Offline");
}

char *
nuvashalauncher_account_offline_uuid (const char *name)
{
  g_autofree char *seed = NULL;
  g_autoptr (GChecksum) checksum = NULL;
  guint8 digest[16];
  gsize length = sizeof digest;

  g_return_val_if_fail (name != NULL, NULL);

  seed = g_strconcat ("OfflinePlayer:", name, NULL);
  checksum = g_checksum_new (G_CHECKSUM_MD5);
  g_checksum_update (checksum, (const guchar *) seed, (gssize) strlen (seed));
  g_checksum_get_digest (checksum, digest, &length);

  digest[6] = (digest[6] & 0x0f) | 0x30; /* version 3 */
  digest[8] = (digest[8] & 0x3f) | 0x80; /* IETF variant */

  return g_strdup_printf (
    "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
    digest[0], digest[1], digest[2], digest[3], digest[4], digest[5],
    digest[6], digest[7], digest[8], digest[9], digest[10], digest[11],
    digest[12], digest[13], digest[14], digest[15]);
}

/* Validate a player name using the game's allowed format. */
static gboolean
name_is_a_player_name (const char *name, const char **why)
{
  gsize length = 0;

  if (name == NULL || *name == '\0')
    {
      *why = _("A name cannot be empty.");
      return FALSE;
    }

  length = strlen (name);

  if (length < 3 || length > 16)
    {
      *why = _("A name has to be 3 to 16 characters long.");
      return FALSE;
    }

  for (gsize i = 0; i < length; i++)
    {
      if (g_ascii_isalnum (name[i]) || name[i] == '_')
        continue;

      *why = _("A name can only hold letters, digits and underscores.");
      return FALSE;
    }

  return TRUE;
}

GType
nuvashalauncher_account_get_type (void)
{
  static gsize type_id = 0;

  if (g_once_init_enter (&type_id))
    {
      GType type = g_boxed_type_register_static ("NuvashaLauncherAccount",
                                                (GBoxedCopyFunc) nuvashalauncher_account_copy,
                                                (GBoxedFreeFunc) nuvashalauncher_account_free);

      g_once_init_leave (&type_id, type);
    }

  return type_id;
}

NuvashaLauncherAccount *
nuvashalauncher_account_new_offline (const char *name, GError **error)
{
  const char *why = NULL;
  NuvashaLauncherAccount *account = NULL;

  g_return_val_if_fail (error == NULL || *error == NULL, NULL);

  if (!name_is_a_player_name (name, &why))
    {
      g_set_error (error, NUVASHALAUNCHER_ACCOUNTS_ERROR, NUVASHALAUNCHER_ACCOUNTS_ERROR_INVALID,
                   "%s", why);
      return NULL;
    }

  account = g_new0 (NuvashaLauncherAccount, 1);
  account->type = NUVASHALAUNCHER_ACCOUNT_OFFLINE;
  account->id = g_strdup (name);
  account->name = g_strdup (name);
  account->uuid = nuvashalauncher_account_offline_uuid (name);

  return account;
}

gboolean
nuvashalauncher_account_token_is_valid (const NuvashaLauncherAccount *account, gint64 now)
{
  g_return_val_if_fail (account != NULL, FALSE);

  /* An offline account has no token and needs none. */
  if (account->type == NUVASHALAUNCHER_ACCOUNT_OFFLINE)
    return TRUE;

  if (account->access_token == NULL || *account->access_token == '\0')
    return FALSE;

  if (account->expires_at <= NUVASHALAUNCHER_ACCOUNTS_TOKEN_MARGIN)
    return FALSE;

  return now < account->expires_at - NUVASHALAUNCHER_ACCOUNTS_TOKEN_MARGIN;
}

/* ---------------------------------------------------------- *
 * Secret Service-backed store
 * ---------------------------------------------------------- */

typedef enum {
  WRITE_OP_SAVE_ACCOUNT,
  WRITE_OP_SAVE_ACTIVE,
  WRITE_OP_REMOVE_ACCOUNT,
  WRITE_OP_CLEAR_ACTIVE
} AccountWriteOpKind;

typedef struct {
  AccountWriteOpKind      kind;
  NuvashaLauncherAccount *account;
  char                   *account_id;
} AccountWriteOp;

static void
account_write_op_free (gpointer data)
{
  AccountWriteOp *op = data;
  if (op == NULL)
    return;
  g_clear_pointer (&op->account, nuvashalauncher_account_free);
  g_free (op->account_id);
  g_free (op);
}

struct _NuvashaLauncherAccounts
{
  GObject parent_instance;

  GPtrArray *accounts; /* NuvashaLauncherAccount*, element free nuvashalauncher_account_free */
  char *active_id;

  GQueue write_queue; /* AccountWriteOp* */
  gboolean write_in_flight;
  GError *write_error;
  GPtrArray *flush_tasks; /* FlushWaiter* */
  guint refresh_timer;
  GHashTable *refreshes; /* Account ID -> AccountRefresh, owned by the auth callback */
};

G_DEFINE_FINAL_TYPE (NuvashaLauncherAccounts, nuvashalauncher_accounts, G_TYPE_OBJECT)

static guint nuvashalauncher_accounts_signals[NUVASHALAUNCHER_ACCOUNTS_N_SIGNALS];

static void
emit_changed (NuvashaLauncherAccounts *self)
{
  g_signal_emit (self, nuvashalauncher_accounts_signals[NUVASHALAUNCHER_ACCOUNTS_SIGNAL_CHANGED], 0);
}

static gboolean
active_is (NuvashaLauncherAccounts *self, const char *id)
{
  return self->active_id != NULL && g_str_equal (self->active_id, id);
}

NuvashaLauncherAccount *
nuvashalauncher_accounts_find (NuvashaLauncherAccounts *self, const char *id)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_ACCOUNTS (self), NULL);

  if (id == NULL)
    return NULL;

  for (guint i = 0; i < self->accounts->len; i++)
    {
      NuvashaLauncherAccount *account = g_ptr_array_index (self->accounts, i);

      if (g_str_equal (account->id, id))
        return account;
    }

  return NULL;
}

static void accounts_pump_writes (NuvashaLauncherAccounts *self);

typedef struct {
  NuvashaLauncherAccounts *self;
  AccountWriteOp          *op;
} WriteOpCall;

typedef struct {
  NuvashaLauncherAccounts *self; /* borrowed while queued in flush_tasks */
  GTask                   *task;
  guint                    cancel_source;
} FlushWaiter;

static void
flush_waiter_disarm (FlushWaiter *waiter)
{
  if (waiter->cancel_source != 0)
    {
      GMainContext *ctx = g_task_get_context (waiter->task);
      GSource *src = g_main_context_find_source_by_id (ctx, waiter->cancel_source);
      waiter->cancel_source = 0;
      if (src != NULL)
        g_source_destroy (src);
    }
}

static void
flush_waiter_free (gpointer data)
{
  FlushWaiter *waiter = data;
  if (waiter == NULL)
    return;
  flush_waiter_disarm (waiter);
  g_clear_object (&waiter->task);
  g_free (waiter);
}

static gboolean
on_flush_cancelled (gpointer user_data)
{
  FlushWaiter *waiter = user_data;
  GTask *task = g_object_ref (waiter->task);

  waiter->cancel_source = 0;
  if (waiter->self->flush_tasks != NULL)
    g_ptr_array_remove (waiter->self->flush_tasks, waiter);
  else
    flush_waiter_free (waiter);

  g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_CANCELLED,
                           "account flush was cancelled");
  g_object_unref (task);
  return G_SOURCE_REMOVE;
}

static void
complete_flush_tasks (NuvashaLauncherAccounts *self)
{
  if (self->flush_tasks == NULL || self->flush_tasks->len == 0)
    return;

  g_autoptr (GError) write_error = g_steal_pointer (&self->write_error);
  g_autoptr (GPtrArray) tasks = g_steal_pointer (&self->flush_tasks);
  for (guint i = 0; i < tasks->len; i++)
    {
      FlushWaiter *waiter = g_ptr_array_index (tasks, i);
      flush_waiter_disarm (waiter);
      if (write_error != NULL)
        g_task_return_error (waiter->task, g_error_copy (write_error));
      else
        g_task_return_boolean (waiter->task, TRUE);
    }
}

static void
on_write_op_ready (GObject      *source G_GNUC_UNUSED,
                   GAsyncResult *result,
                   gpointer      user_data)
{
  WriteOpCall *call = user_data;
  g_autoptr (NuvashaLauncherAccounts) self = call->self;
  AccountWriteOp *op = call->op;
  g_autoptr (GError) error = NULL;
  gboolean ok = TRUE;

  switch (op->kind)
    {
    case WRITE_OP_SAVE_ACCOUNT:
      ok = nuvashalauncher_secret_store_save_account_finish (result, &error);
      break;
    case WRITE_OP_SAVE_ACTIVE:
      ok = nuvashalauncher_secret_store_save_active_finish (result, &error);
      break;
    case WRITE_OP_REMOVE_ACCOUNT:
      ok = nuvashalauncher_secret_store_remove_account_finish (result, &error);
      break;
    case WRITE_OP_CLEAR_ACTIVE:
      ok = nuvashalauncher_secret_store_clear_active_finish (result, &error);
      break;
    }

  if (!ok)
    {
      if (error != NULL)
        g_warning ("cannot persist account change to Secret Service: %s", error->message);
      if (self->write_error == NULL)
        self->write_error = error != NULL
          ? g_steal_pointer (&error)
          : g_error_new_literal (NUVASHALAUNCHER_ACCOUNTS_ERROR,
                                 NUVASHALAUNCHER_ACCOUNTS_ERROR_IO,
                                 "cannot persist account change to Secret Service");
    }

  account_write_op_free (op);
  g_free (call);

  self->write_in_flight = FALSE;
  accounts_pump_writes (self);
}

static void
accounts_pump_writes (NuvashaLauncherAccounts *self)
{
  if (self->write_in_flight)
    return;

  AccountWriteOp *op = g_queue_pop_head (&self->write_queue);
  if (op == NULL)
    {
      complete_flush_tasks (self);
      g_signal_emit (
        self,
        nuvashalauncher_accounts_signals[NUVASHALAUNCHER_ACCOUNTS_SIGNAL_WRITES_IDLE],
        0);
      return;
    }

  self->write_in_flight = TRUE;
  WriteOpCall *call = g_new0 (WriteOpCall, 1);
  call->self = g_object_ref (self);
  call->op = op;

  switch (op->kind)
    {
    case WRITE_OP_SAVE_ACCOUNT:
      nuvashalauncher_secret_store_save_account_async (op->account, NULL,
                                                       on_write_op_ready, call);
      break;
    case WRITE_OP_SAVE_ACTIVE:
      nuvashalauncher_secret_store_save_active_async (op->account_id, NULL,
                                                      on_write_op_ready, call);
      break;
    case WRITE_OP_REMOVE_ACCOUNT:
      nuvashalauncher_secret_store_remove_account_async (op->account_id, NULL,
                                                         on_write_op_ready, call);
      break;
    case WRITE_OP_CLEAR_ACTIVE:
      nuvashalauncher_secret_store_clear_active_async (NULL,
                                                       on_write_op_ready, call);
      break;
    }
}

static void
enqueue_save_account (NuvashaLauncherAccounts      *self,
                      const NuvashaLauncherAccount *account)
{
  AccountWriteOp *op = g_new0 (AccountWriteOp, 1);
  op->kind = WRITE_OP_SAVE_ACCOUNT;
  op->account = nuvashalauncher_account_copy (account);
  g_queue_push_tail (&self->write_queue, op);
  accounts_pump_writes (self);
}

static void
enqueue_save_active (NuvashaLauncherAccounts *self, const char *id)
{
  AccountWriteOp *op = g_new0 (AccountWriteOp, 1);
  op->kind = WRITE_OP_SAVE_ACTIVE;
  op->account_id = g_strdup (id);
  g_queue_push_tail (&self->write_queue, op);
  accounts_pump_writes (self);
}

static void
enqueue_remove_account (NuvashaLauncherAccounts *self, const char *id)
{
  AccountWriteOp *op = g_new0 (AccountWriteOp, 1);
  op->kind = WRITE_OP_REMOVE_ACCOUNT;
  op->account_id = g_strdup (id);
  g_queue_push_tail (&self->write_queue, op);
  accounts_pump_writes (self);
}

static void
enqueue_clear_active (NuvashaLauncherAccounts *self)
{
  AccountWriteOp *op = g_new0 (AccountWriteOp, 1);
  op->kind = WRITE_OP_CLEAR_ACTIVE;
  g_queue_push_tail (&self->write_queue, op);
  accounts_pump_writes (self);
}

NuvashaLauncherAccounts *
nuvashalauncher_accounts_new (void)
{
  return g_object_new (NUVASHALAUNCHER_TYPE_ACCOUNTS, NULL);
}

static void
on_accounts_load_ready (GObject      *source G_GNUC_UNUSED,
                        GAsyncResult *result,
                        gpointer      user_data)
{
  g_autoptr (GTask) task = G_TASK (user_data);
  NuvashaLauncherAccounts *self = g_task_get_source_object (task);
  g_autoptr (GPtrArray) loaded = NULL;
  g_autofree char *active = NULL;
  g_autoptr (GError) error = NULL;

  if (!nuvashalauncher_secret_store_load_finish (result, &loaded, &active, &error))
    {
      if (error == NULL)
        g_set_error_literal (&error, NUVASHALAUNCHER_ACCOUNTS_ERROR,
                             NUVASHALAUNCHER_ACCOUNTS_ERROR_IO,
                             "could not load saved accounts");
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  g_autoptr (GHashTable) seen = g_hash_table_new (g_str_hash, g_str_equal);
  for (guint i = 0; i < self->accounts->len; i++)
    {
      NuvashaLauncherAccount *existing = g_ptr_array_index (self->accounts, i);
      if (existing != NULL && existing->id != NULL)
        g_hash_table_add (seen, existing->id);
    }

  gboolean changed = FALSE;
  for (guint i = 0; i < loaded->len; i++)
    {
      NuvashaLauncherAccount *account = g_ptr_array_index (loaded, i);

      if (account != NULL && account->id != NULL &&
          !g_hash_table_contains (seen, account->id))
        {
          NuvashaLauncherAccount *copy = nuvashalauncher_account_copy (account);
          if (copy != NULL)
            {
              g_hash_table_add (seen, copy->id);
              g_ptr_array_add (self->accounts, copy);
              changed = TRUE;
            }
        }
    }

  if (self->active_id == NULL && active != NULL && g_hash_table_contains (seen, active))
    {
      self->active_id = g_steal_pointer (&active);
      changed = TRUE;
    }

  if (changed)
    emit_changed (self);

  g_task_return_boolean (task, TRUE);
}

void
nuvashalauncher_accounts_load_async (NuvashaLauncherAccounts *self,
                                     GCancellable            *cancellable,
                                     GAsyncReadyCallback      callback,
                                     gpointer                 user_data)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_ACCOUNTS (self));

  GTask *task = g_task_new (self, cancellable, callback, user_data);
  nuvashalauncher_secret_store_load_async (cancellable, on_accounts_load_ready, task);
}

gboolean
nuvashalauncher_accounts_load_finish (NuvashaLauncherAccounts  *self,
                                      GAsyncResult             *result,
                                      GError                  **error)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_ACCOUNTS (self), FALSE);
  g_return_val_if_fail (g_task_is_valid (result, self), FALSE);

  return g_task_propagate_boolean (G_TASK (result), error);
}

gboolean
nuvashalauncher_accounts_has_pending_writes (NuvashaLauncherAccounts *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_ACCOUNTS (self), FALSE);

  return self->write_in_flight || !g_queue_is_empty (&self->write_queue);
}

void
nuvashalauncher_accounts_flush_async (NuvashaLauncherAccounts *self,
                                      GCancellable            *cancellable,
                                      GAsyncReadyCallback      callback,
                                      gpointer                 user_data)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_ACCOUNTS (self));

  GTask *task = g_task_new (self, cancellable, callback, user_data);

  if (g_task_return_error_if_cancelled (task))
    {
      g_object_unref (task);
      return;
    }

  if (!nuvashalauncher_accounts_has_pending_writes (self))
    {
      g_autoptr (GError) write_error = g_steal_pointer (&self->write_error);
      if (write_error != NULL)
        g_task_return_error (task, g_steal_pointer (&write_error));
      else
        g_task_return_boolean (task, TRUE);
      g_object_unref (task);
      return;
    }

  if (self->flush_tasks == NULL)
    self->flush_tasks = g_ptr_array_new_with_free_func (flush_waiter_free);

  FlushWaiter *waiter = g_new0 (FlushWaiter, 1);
  waiter->self = self;
  waiter->task = task;
  if (cancellable != NULL)
    waiter->cancel_source = nuvashalauncher_cancellable_watch (
      cancellable, on_flush_cancelled, waiter, NULL);
  g_ptr_array_add (self->flush_tasks, waiter);
}

gboolean
nuvashalauncher_accounts_flush_finish (NuvashaLauncherAccounts  *self,
                                       GAsyncResult             *result,
                                       GError                  **error)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_ACCOUNTS (self), FALSE);
  g_return_val_if_fail (g_task_is_valid (result, self), FALSE);

  return g_task_propagate_boolean (G_TASK (result), error);
}

typedef struct {
  GMainLoop *loop;
  gboolean   ok;
  GError    *error;
} SyncWait;

static void
on_sync_load_done (GObject *source, GAsyncResult *result, gpointer user_data)
{
  SyncWait *wait = user_data;
  wait->ok = nuvashalauncher_accounts_load_finish (NUVASHALAUNCHER_ACCOUNTS (source),
                                                   result, &wait->error);
  g_main_loop_quit (wait->loop);
}

gboolean
nuvashalauncher_accounts_load_sync (NuvashaLauncherAccounts  *self,
                                    GError                  **error)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_ACCOUNTS (self), FALSE);
  g_return_val_if_fail (g_main_depth () == 0, FALSE);

  SyncWait wait = { .loop = g_main_loop_new (g_main_context_get_thread_default (), FALSE) };
  nuvashalauncher_accounts_load_async (self, NULL, on_sync_load_done, &wait);
  g_main_loop_run (wait.loop);
  g_main_loop_unref (wait.loop);

  if (!wait.ok && wait.error != NULL)
    g_propagate_error (error, wait.error);
  else if (wait.error != NULL)
    g_error_free (wait.error);

  return wait.ok;
}

static void
on_sync_flush_done (GObject *source, GAsyncResult *result, gpointer user_data)
{
  SyncWait *wait = user_data;
  wait->ok = nuvashalauncher_accounts_flush_finish (NUVASHALAUNCHER_ACCOUNTS (source),
                                                    result, &wait->error);
  g_main_loop_quit (wait->loop);
}

gboolean
nuvashalauncher_accounts_flush_sync (NuvashaLauncherAccounts  *self,
                                     GError                  **error)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_ACCOUNTS (self), FALSE);
  g_return_val_if_fail (g_main_depth () == 0, FALSE);

  if (!nuvashalauncher_accounts_has_pending_writes (self))
    {
      g_autoptr (GError) write_error = g_steal_pointer (&self->write_error);
      if (write_error != NULL)
        {
          g_propagate_error (error, g_steal_pointer (&write_error));
          return FALSE;
        }
      return TRUE;
    }

  SyncWait wait = { .loop = g_main_loop_new (g_main_context_get_thread_default (), FALSE) };
  nuvashalauncher_accounts_flush_async (self, NULL, on_sync_flush_done, &wait);
  g_main_loop_run (wait.loop);
  g_main_loop_unref (wait.loop);

  if (!wait.ok && wait.error != NULL)
    g_propagate_error (error, wait.error);
  else if (wait.error != NULL)
    g_error_free (wait.error);

  return wait.ok;
}

GPtrArray *
nuvashalauncher_accounts_list (NuvashaLauncherAccounts *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_ACCOUNTS (self), NULL);

  return self->accounts;
}

guint
nuvashalauncher_accounts_count (NuvashaLauncherAccounts *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_ACCOUNTS (self), 0);

  return self->accounts->len;
}

gboolean
nuvashalauncher_accounts_has_microsoft (NuvashaLauncherAccounts *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_ACCOUNTS (self), FALSE);

  for (guint i = 0; i < self->accounts->len; i++)
    {
      NuvashaLauncherAccount *account = g_ptr_array_index (self->accounts, i);
      if (account->type == NUVASHALAUNCHER_ACCOUNT_MICROSOFT)
        return TRUE;
    }

  return FALSE;
}

NuvashaLauncherAccount *
nuvashalauncher_accounts_get_active (NuvashaLauncherAccounts *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_ACCOUNTS (self), NULL);

  if (self->active_id == NULL)
    return NULL;

  return nuvashalauncher_accounts_find (self, self->active_id);
}

const char *
nuvashalauncher_accounts_get_active_id (NuvashaLauncherAccounts *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_ACCOUNTS (self), NULL);

  return self->active_id;
}

gboolean
nuvashalauncher_accounts_set_active (NuvashaLauncherAccounts *self, const char *id, GError **error)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_ACCOUNTS (self), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  if (nuvashalauncher_accounts_find (self, id) == NULL)
    {
      g_set_error (error, NUVASHALAUNCHER_ACCOUNTS_ERROR, NUVASHALAUNCHER_ACCOUNTS_ERROR_UNKNOWN,
                   "there is no account \"%s\"", id != NULL ? id : "");
      return FALSE;
    }

  /* One active account, always: picking the one that is active changes
     nothing and is not a change worth telling a view about. */
  if (active_is (self, id))
    return TRUE;

  g_free (self->active_id);
  self->active_id = g_strdup (id);
  enqueue_save_active (self, id);

  emit_changed (self);

  return TRUE;
}

static gboolean
accounts_add_internal (NuvashaLauncherAccounts       *self,
                       const NuvashaLauncherAccount *account,
                       gboolean                      make_active,
                       gboolean                      require_existing,
                       GError                      **error)
{
  NuvashaLauncherAccount *known = NULL;
  g_autofree char *previous_active_id = NULL;
  guint added_index = G_MAXUINT;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_ACCOUNTS (self), FALSE);
  g_return_val_if_fail (account != NULL, FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  if (account->id == NULL || *account->id == '\0' ||
      account->name == NULL || *account->name == '\0' ||
      account->uuid == NULL || *account->uuid == '\0')
    {
      g_set_error (error, NUVASHALAUNCHER_ACCOUNTS_ERROR, NUVASHALAUNCHER_ACCOUNTS_ERROR_INVALID,
                   "an account needs a name, an id and a uuid to be stored");
      return FALSE;
    }

  known = nuvashalauncher_accounts_find (self, account->id);
  if (require_existing && known == NULL)
    {
      g_set_error (error, NUVASHALAUNCHER_ACCOUNTS_ERROR, NUVASHALAUNCHER_ACCOUNTS_ERROR_UNKNOWN,
                   "there is no account \"%s\" to update", account->id);
      return FALSE;
    }

  previous_active_id = g_strdup (self->active_id);

  if (known != NULL)
    {
      /* Signing in again replaces what was there, which is how a
         refreshed token and a changed profile are stored. */
      NuvashaLauncherAccount *replacement = nuvashalauncher_account_copy (account);

      if (!require_existing)
        {
          /* A sign-in that did not say anything about the avatar or skin
             keeps what is already known about them. Cape metadata is kept
             only if the active cape_id itself did not change. */
          if (replacement->avatar_url == NULL)
            replacement->avatar_url = g_strdup (known->avatar_url);
          if (replacement->skin_model == NULL)
            replacement->skin_model = g_strdup (known->skin_model);
          if (replacement->cape_id != NULL &&
              g_strcmp0 (replacement->cape_id, known->cape_id) == 0)
            {
              if (replacement->cape_alias == NULL)
                replacement->cape_alias = g_strdup (known->cape_alias);
              if (replacement->cape_url == NULL)
                replacement->cape_url = g_strdup (known->cape_url);
            }
        }

      g_free (known->id);
      g_free (known->name);
      g_free (known->uuid);
      nuvashalauncher_secure_clear_string (&known->access_token);
      nuvashalauncher_secure_clear_string (&known->refresh_token);
      g_clear_pointer (&known->avatar_url, g_free);
      g_clear_pointer (&known->skin_model, g_free);
      g_clear_pointer (&known->cape_id, g_free);
      g_clear_pointer (&known->cape_alias, g_free);
      g_clear_pointer (&known->cape_url, g_free);
      known->type = replacement->type;
      known->id = g_steal_pointer (&replacement->id);
      known->name = g_steal_pointer (&replacement->name);
      known->uuid = g_steal_pointer (&replacement->uuid);
      known->access_token = g_steal_pointer (&replacement->access_token);
      known->expires_at = replacement->expires_at;
      known->refresh_token = g_steal_pointer (&replacement->refresh_token);
      known->avatar_url = g_steal_pointer (&replacement->avatar_url);
      known->skin_model = g_steal_pointer (&replacement->skin_model);
      known->cape_id = g_steal_pointer (&replacement->cape_id);
      known->cape_alias = g_steal_pointer (&replacement->cape_alias);
      known->cape_url = g_steal_pointer (&replacement->cape_url);
      nuvashalauncher_account_free (replacement);
    }
  else
    {
      added_index = self->accounts->len;
      g_ptr_array_add (self->accounts, nuvashalauncher_account_copy (account));
    }

  if (make_active || self->active_id == NULL)
    {
      g_free (self->active_id);
      self->active_id = g_strdup (account->id);
    }

  const NuvashaLauncherAccount *target =
    known != NULL ? known : g_ptr_array_index (self->accounts, added_index);

  gboolean active_changed = g_strcmp0 (previous_active_id, self->active_id) != 0;

  enqueue_save_account (self, target);
  if (active_changed && self->active_id != NULL)
    enqueue_save_active (self, self->active_id);

  emit_changed (self);

  return TRUE;
}

gboolean
nuvashalauncher_accounts_add (NuvashaLauncherAccounts *self, const NuvashaLauncherAccount *account, GError **error)
{
  return accounts_add_internal (self, account, TRUE, FALSE, error);
}

gboolean
nuvashalauncher_accounts_update (NuvashaLauncherAccounts *self, const NuvashaLauncherAccount *account,
                     GError **error)
{
  return accounts_add_internal (self, account, FALSE, TRUE, error);
}

/* A skin dialog may predate a background token rotation. Merge its
 * appearance into the current account before the store copies it. */
gboolean
nuvashalauncher_accounts_update_appearance (NuvashaLauncherAccounts *self,
                                            const NuvashaLauncherAccount *appearance,
                                            GError **error)
{
  const NuvashaLauncherAccount *current = nuvashalauncher_accounts_find (self, appearance->id);
  if (current == NULL)
    {
      g_set_error_literal (error, NUVASHALAUNCHER_ACCOUNTS_ERROR,
                           NUVASHALAUNCHER_ACCOUNTS_ERROR_UNKNOWN, "account not found");
      return FALSE;
    }

  NuvashaLauncherAccount merged = *current;
  merged.avatar_url = appearance->avatar_url;
  merged.skin_model = appearance->skin_model;
  merged.cape_id = appearance->cape_id;
  merged.cape_alias = appearance->cape_alias;
  merged.cape_url = appearance->cape_url;
  return nuvashalauncher_accounts_update (self, &merged, error);
}

typedef struct _AccountRefresh AccountRefresh;

struct _AccountRefresh {
  NuvashaLauncherAccounts *accounts;
  NuvashaLauncherAccount *original;
  GPtrArray *waiters;
};

typedef struct {
  AccountRefresh *refresh; /* borrowed while queued in refresh->waiters */
  GTask          *task;
  guint           cancel_source;
} RefreshWaiter;

static void
refresh_waiter_disarm (RefreshWaiter *waiter)
{
  if (waiter->cancel_source != 0)
    {
      GMainContext *ctx = g_task_get_context (waiter->task);
      GSource *src = g_main_context_find_source_by_id (ctx, waiter->cancel_source);
      waiter->cancel_source = 0;
      if (src != NULL)
        g_source_destroy (src);
    }
}

static void
refresh_waiter_free (gpointer data)
{
  RefreshWaiter *waiter = data;
  if (waiter == NULL)
    return;
  refresh_waiter_disarm (waiter);
  g_clear_object (&waiter->task);
  g_free (waiter);
}

static gboolean
on_refresh_waiter_cancelled (gpointer user_data)
{
  RefreshWaiter *waiter = user_data;
  GTask *task = g_object_ref (waiter->task);

  waiter->cancel_source = 0;
  if (waiter->refresh != NULL && waiter->refresh->waiters != NULL)
    g_ptr_array_remove (waiter->refresh->waiters, waiter);
  else
    refresh_waiter_free (waiter);

  if (!g_task_return_error_if_cancelled (task))
    g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_CANCELLED,
                             "account refresh was cancelled");
  g_object_unref (task);
  return G_SOURCE_REMOVE;
}

static void
account_refresh_add_waiter (AccountRefresh *refresh,
                            GTask          *task,
                            GCancellable   *cancellable)
{
  RefreshWaiter *waiter = g_new0 (RefreshWaiter, 1);
  waiter->refresh = refresh;
  waiter->task = task;
  if (cancellable != NULL)
    waiter->cancel_source = nuvashalauncher_cancellable_watch (
      cancellable, on_refresh_waiter_cancelled, waiter, NULL);
  g_ptr_array_add (refresh->waiters, waiter);
}

static void
on_shared_account_refresh (GObject *source G_GNUC_UNUSED,
                           GAsyncResult *result,
                           gpointer user_data)
{
  AccountRefresh *refresh = user_data;
  NuvashaLauncherAccounts *self = refresh->accounts;
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherAccount) updated =
    nuvashalauncher_auth_refresh_finish (result, &error);
  const NuvashaLauncherAccount *current =
    nuvashalauncher_accounts_find (self, refresh->original->id);

  g_hash_table_remove (self->refreshes, refresh->original->id);

  if (current == NULL ||
      (updated != NULL && g_strcmp0 (current->id, updated->id) != 0))
    {
      g_clear_error (&error);
      g_set_error_literal (&error, NUVASHALAUNCHER_ACCOUNTS_ERROR,
                           NUVASHALAUNCHER_ACCOUNTS_ERROR_UNKNOWN,
                           "the account changed during refresh");
    }
  else if (g_strcmp0 (current->refresh_token, refresh->original->refresh_token) != 0 ||
           g_strcmp0 (current->access_token, refresh->original->access_token) != 0)
    {
      g_clear_error (&error);
      if (!nuvashalauncher_account_token_is_valid (current, g_get_real_time () / G_USEC_PER_SEC))
        g_set_error_literal (&error, NUVASHALAUNCHER_AUTH_ERROR,
                             NUVASHALAUNCHER_AUTH_ERROR_REAUTH,
                             "the account changed during refresh");
    }
  else if (updated != NULL)
    nuvashalauncher_accounts_update (self, updated, &error);
  else if (g_error_matches (error, NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_REAUTH) ||
           g_error_matches (error, NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_DECLINED))
    {
      g_autoptr (NuvashaLauncherAccount) expired = nuvashalauncher_account_copy (current);
      nuvashalauncher_secure_clear_string (&expired->access_token);
      nuvashalauncher_secure_clear_string (&expired->refresh_token);
      expired->expires_at = 0;
      nuvashalauncher_accounts_update (self, expired, NULL);
    }
  else if (nuvashalauncher_account_token_is_valid (current, g_get_real_time () / G_USEC_PER_SEC))
    {
      /* A failed preventive refresh needn't block a waiting launch. */
      g_clear_error (&error);
    }

  for (guint i = 0; i < refresh->waiters->len; i++)
    {
      RefreshWaiter *waiter = g_ptr_array_index (refresh->waiters, i);
      refresh_waiter_disarm (waiter);
      if (error != NULL)
        g_task_return_error (waiter->task, g_error_copy (error));
      else
        g_task_return_boolean (waiter->task, TRUE);
    }

  g_ptr_array_unref (refresh->waiters);
  nuvashalauncher_account_free (refresh->original);
  g_object_unref (self);
  g_free (refresh);
}

static void
start_refresh (NuvashaLauncherAccounts *self, const NuvashaLauncherAccount *account,
               GTask *waiter, GCancellable *cancellable)
{
  AccountRefresh *refresh = g_new0 (AccountRefresh, 1);
  refresh->accounts = g_object_ref (self);
  refresh->original = nuvashalauncher_account_copy (account);
  refresh->waiters = g_ptr_array_new_with_free_func (refresh_waiter_free);
  if (waiter != NULL)
    account_refresh_add_waiter (refresh, waiter, cancellable);
  g_hash_table_insert (self->refreshes, refresh->original->id, refresh);
  nuvashalauncher_task_scope_unref_when_done (
    nuvashalauncher_auth_refresh_async (account, on_shared_account_refresh, refresh));
}

gboolean
nuvashalauncher_account_needs_sign_in (const NuvashaLauncherAccount *account, gint64 now)
{
  return account->type == NUVASHALAUNCHER_ACCOUNT_MICROSOFT &&
         (account->refresh_token == NULL || *account->refresh_token == '\0') &&
         !nuvashalauncher_account_token_is_valid (account, now);
}

gboolean
nuvashalauncher_account_refresh_due (const NuvashaLauncherAccount *account, gint64 now)
{
  return account->type == NUVASHALAUNCHER_ACCOUNT_MICROSOFT &&
         account->launches == 0 && account->refresh_token != NULL &&
         *account->refresh_token != '\0' &&
         (!nuvashalauncher_account_token_is_valid (account, now) ||
          account->expires_at - now < 12 * 3600);
}

gboolean
nuvashalauncher_accounts_is_refreshing (NuvashaLauncherAccounts *self, const char *id)
{
  return g_hash_table_contains (self->refreshes, id);
}

static gboolean
refresh_due_accounts (gpointer data)
{
  NuvashaLauncherAccounts *self = data;
  gint64 now = g_get_real_time () / G_USEC_PER_SEC;

  for (guint i = 0; i < self->accounts->len; i++)
    {
      NuvashaLauncherAccount *account = g_ptr_array_index (self->accounts, i);
      if (nuvashalauncher_account_refresh_due (account, now) &&
          !nuvashalauncher_accounts_is_refreshing (self, account->id))
        start_refresh (self, account, NULL, NULL);
    }
  return G_SOURCE_CONTINUE;
}

void
nuvashalauncher_accounts_start_refresh_timer (NuvashaLauncherAccounts *self)
{
  if (self->refresh_timer != 0)
    return;
  self->refresh_timer = g_timeout_add_seconds (3600, refresh_due_accounts, self);
  refresh_due_accounts (self);
}

void
nuvashalauncher_accounts_refresh_async (NuvashaLauncherAccounts *self,
                                       const char *id,
                                       GCancellable *cancellable,
                                       GAsyncReadyCallback callback,
                                       gpointer user_data)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_ACCOUNTS (self));
  g_return_if_fail (id != NULL);

  g_autoptr (GTask) waiter = g_task_new (self, cancellable, callback, user_data);
  const NuvashaLauncherAccount *account = nuvashalauncher_accounts_find (self, id);

  if (g_task_return_error_if_cancelled (waiter))
    return;
  if (account == NULL)
    {
      g_task_return_new_error (waiter, NUVASHALAUNCHER_ACCOUNTS_ERROR,
                               NUVASHALAUNCHER_ACCOUNTS_ERROR_UNKNOWN,
                               "the account was not found");
      return;
    }
  AccountRefresh *refresh = g_hash_table_lookup (self->refreshes, account->id);
  if (refresh != NULL)
    {
      account_refresh_add_waiter (refresh, g_steal_pointer (&waiter), cancellable);
      return;
    }

  if (nuvashalauncher_account_token_is_valid (account, g_get_real_time () / G_USEC_PER_SEC))
    {
      g_task_return_boolean (waiter, TRUE);
      return;
    }

  if (account->launches > 0)
    {
      g_task_return_new_error (waiter, NUVASHALAUNCHER_ACCOUNTS_ERROR,
                               NUVASHALAUNCHER_ACCOUNTS_ERROR_IN_USE, "account in use");
      return;
    }
  start_refresh (self, account, g_steal_pointer (&waiter), cancellable);
}

gboolean
nuvashalauncher_accounts_refresh_finish (NuvashaLauncherAccounts *self,
                                        GAsyncResult *result,
                                        GError **error)
{
  g_return_val_if_fail (g_task_is_valid (result, self), FALSE);
  return g_task_propagate_boolean (G_TASK (result), error);
}

gboolean
nuvashalauncher_accounts_remove (NuvashaLauncherAccounts *self, const char *id, GError **error)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_ACCOUNTS (self), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  if (id == NULL)
    {
      g_set_error (error, NUVASHALAUNCHER_ACCOUNTS_ERROR, NUVASHALAUNCHER_ACCOUNTS_ERROR_UNKNOWN,
                   "there is no account to remove");
      return FALSE;
    }

  /* Copy @id up front because callers may pass nuvashalauncher_accounts_get_active_id(),
   * which aliases self->active_id and is freed below when removing the active account. */
  g_autofree char *target_id = g_strdup (id);

  for (guint i = 0; i < self->accounts->len; i++)
    {
      NuvashaLauncherAccount *account = g_ptr_array_index (self->accounts, i);
      g_autofree char *old_active_id = NULL;
      if (!g_str_equal (account->id, target_id))
        continue;

      old_active_id = g_strdup (self->active_id);
      account = g_ptr_array_steal_index (self->accounts, i);

      /* The account that was active is gone: what is left takes its
         place, and a store with nothing left has no active account. */
      if (active_is (self, target_id))
        {
          g_clear_pointer (&self->active_id, g_free);

          if (self->accounts->len > 0)
            self->active_id =
              g_strdup (((NuvashaLauncherAccount *) g_ptr_array_index (self->accounts, 0))
                          ->id);
        }

      enqueue_remove_account (self, target_id);
      if (old_active_id != NULL && g_str_equal (old_active_id, target_id))
        {
          if (self->active_id != NULL)
            enqueue_save_active (self, self->active_id);
          else
            enqueue_clear_active (self);
        }

      nuvashalauncher_account_free (account);
      emit_changed (self);

      return TRUE;
    }

  g_set_error (error, NUVASHALAUNCHER_ACCOUNTS_ERROR, NUVASHALAUNCHER_ACCOUNTS_ERROR_UNKNOWN,
               "there is no account \"%s\" to remove", target_id);

  return FALSE;
}

/* ---------------------------------------------------------- *
 * The GObject
 * ---------------------------------------------------------- */

static void
nuvashalauncher_accounts_finalize (GObject *object)
{
  NuvashaLauncherAccounts *self = NUVASHALAUNCHER_ACCOUNTS (object);

  g_queue_clear_full (&self->write_queue, account_write_op_free);
  g_clear_error (&self->write_error);
  g_clear_pointer (&self->flush_tasks, g_ptr_array_unref);
  g_clear_handle_id (&self->refresh_timer, g_source_remove);
  g_clear_pointer (&self->refreshes, g_hash_table_unref);
  g_clear_pointer (&self->accounts, g_ptr_array_unref);
  g_free (self->active_id);

  G_OBJECT_CLASS (nuvashalauncher_accounts_parent_class)->finalize (object);
}

static void
nuvashalauncher_accounts_class_init (NuvashaLauncherAccountsClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);

  object_class->finalize = nuvashalauncher_accounts_finalize;

  nuvashalauncher_accounts_signals[NUVASHALAUNCHER_ACCOUNTS_SIGNAL_CHANGED] =
    g_signal_new ("changed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0,
                  NULL, NULL, NULL, G_TYPE_NONE, 0);

  nuvashalauncher_accounts_signals[NUVASHALAUNCHER_ACCOUNTS_SIGNAL_WRITES_IDLE] =
    g_signal_new ("writes-idle", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0,
                  NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void
nuvashalauncher_accounts_init (NuvashaLauncherAccounts *self)
{
  self->accounts = g_ptr_array_new_with_free_func (
    (GDestroyNotify) nuvashalauncher_account_free);
  self->refreshes = g_hash_table_new (g_str_hash, g_str_equal);
}
