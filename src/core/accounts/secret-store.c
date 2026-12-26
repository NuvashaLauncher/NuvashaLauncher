/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "secret-store.h"
#include "app/errors.h"
#include "accounts-private.h"

#include <json-glib/json-glib.h>
#include <libsecret/secret.h>

/* This is deliberately a new schema. Older keyring entries are not part of
 * the current account store and are neither read nor migrated. */
static const SecretSchema account_schema = {
  .name = "io.github.nuvashalauncher.nuvashalauncher.Account",
  .flags = SECRET_SCHEMA_NONE,
  .attributes = {
    { "account-id", SECRET_SCHEMA_ATTRIBUTE_STRING },
    { NULL, 0 }
  }
};

static const SecretSchema active_schema = {
  .name = "io.github.nuvashalauncher.nuvashalauncher.ActiveAccount",
  .flags = SECRET_SCHEMA_NONE,
  .attributes = {
    { "kind", SECRET_SCHEMA_ATTRIBUTE_STRING },
    { NULL, 0 }
  }
};

static const SecretSchema api_key_schema = {
  .name = "io.github.nuvashalauncher.nuvashalauncher.ApiKey",
  .flags = SECRET_SCHEMA_NONE,
  .attributes = {
    { "service", SECRET_SCHEMA_ATTRIBUTE_STRING },
    { NULL, 0 }
  }
};

#ifdef NUVASHALAUNCHER_TEST_BUILD
/* Tests run against a separate schema so they can never enumerate, update,
 * or remove a real user's account items, even when the test process has
 * access to the user's Secret Service. */
static const SecretSchema test_account_schema = {
  .name = "io.github.nuvashalauncher.nuvashalauncher.TestAccount",
  .flags = SECRET_SCHEMA_NONE,
  .attributes = {
    { "account-id", SECRET_SCHEMA_ATTRIBUTE_STRING },
    { NULL, 0 }
  }
};

static const SecretSchema test_active_schema = {
  .name = "io.github.nuvashalauncher.nuvashalauncher.TestActiveAccount",
  .flags = SECRET_SCHEMA_NONE,
  .attributes = {
    { "kind", SECRET_SCHEMA_ATTRIBUTE_STRING },
    { NULL, 0 }
  }
};

static const SecretSchema test_api_key_schema = {
  .name = "io.github.nuvashalauncher.nuvashalauncher.TestApiKey",
  .flags = SECRET_SCHEMA_NONE,
  .attributes = {
    { "service", SECRET_SCHEMA_ATTRIBUTE_STRING },
    { NULL, 0 }
  }
};

static GMutex file_store_mutex;

static const SecretSchema *
account_schema_for_store (void)
{
  return g_strcmp0 (g_getenv ("NUVASHALAUNCHER_TEST_SECRET_STORE"), "1") == 0
    ? &test_account_schema : &account_schema;
}

static const SecretSchema *
active_schema_for_store (void)
{
  return g_strcmp0 (g_getenv ("NUVASHALAUNCHER_TEST_SECRET_STORE"), "1") == 0
    ? &test_active_schema : &active_schema;
}

static const SecretSchema *
api_key_schema_for_store (void)
{
  return g_strcmp0 (g_getenv ("NUVASHALAUNCHER_TEST_SECRET_STORE"), "1") == 0
    ? &test_api_key_schema : &api_key_schema;
}
#else
#define account_schema_for_store() (&account_schema)
#define active_schema_for_store() (&active_schema)
#define api_key_schema_for_store() (&api_key_schema)
#endif

static GError *
wrap_secret_error (GError *cause)
{
  GError *wrapped = NULL;

  if (cause != NULL)
    {
      if (nuvashalauncher_error_is_cancelled (cause))
        return cause;

      /* Keep the diagnostic, but identify keyring failures as account errors
       * rather than mistaking D-Bus failures for network or file errors. */
      wrapped = g_error_new_literal (NUVASHALAUNCHER_ACCOUNTS_ERROR,
                                     NUVASHALAUNCHER_ACCOUNTS_ERROR_IO,
                                     cause->message);
      g_error_free (cause);
    }
  else
    {
      wrapped = g_error_new_literal (NUVASHALAUNCHER_ACCOUNTS_ERROR,
                                     NUVASHALAUNCHER_ACCOUNTS_ERROR_IO,
                                     "Secret Service returned no account data");
    }

  return wrapped;
}

static char *
account_payload (const NuvashaLauncherAccount *account)
{
  g_autoptr (JsonBuilder) builder = json_builder_new ();
  g_autoptr (JsonGenerator) generator = json_generator_new ();
  g_autoptr (JsonNode) root = NULL;

  account_to_json (builder, account);
  root = json_builder_get_root (builder);
  json_generator_set_root (generator, root);
  return json_generator_to_data (generator, NULL);
}

static NuvashaLauncherAccount *
account_from_payload (const char *payload)
{
  g_autoptr (JsonParser) parser = json_parser_new ();
  JsonNode *root = NULL;

  if (payload == NULL || !json_parser_load_from_data (parser, payload, -1, NULL))
    return NULL;

  root = json_parser_get_root (parser);
  if (root == NULL || !JSON_NODE_HOLDS_OBJECT (root))
    return NULL;

  return account_from_json (json_node_get_object (root));
}

typedef struct {
  GPtrArray *accounts;
  char      *active_id;
} LoadResult;

static void
load_result_free (gpointer data)
{
  LoadResult *res = data;
  if (res == NULL)
    return;
  g_clear_pointer (&res->accounts, g_ptr_array_unref);
  g_free (res->active_id);
  g_free (res);
}

#ifdef NUVASHALAUNCHER_TEST_BUILD
static const char *
test_secret_store_file (void)
{
  const char *path = NULL;

  if (g_strcmp0 (g_getenv ("NUVASHALAUNCHER_TEST_SECRET_STORE"), "1") != 0)
    return NULL;

  path = g_getenv ("NUVASHALAUNCHER_TEST_SECRET_STORE_FILE");
  return (path != NULL && path[0] != '\0') ? path : NULL;
}

static gboolean
file_store_read (const char  *path,
                 GPtrArray  **accounts,
                 char       **active_id,
                 GError     **error)
{
  g_autoptr (GPtrArray) loaded =
    g_ptr_array_new_with_free_func ((GDestroyNotify) nuvashalauncher_account_free);
  g_autofree char *active = NULL;
  g_autofree char *contents = NULL;
  gsize len = 0;
  g_autoptr (GError) local_error = NULL;
  g_autoptr (JsonParser) parser = NULL;
  JsonNode *root = NULL;
  JsonObject *obj = NULL;

  if (!g_file_test (path, G_FILE_TEST_EXISTS))
    {
      *accounts = g_steal_pointer (&loaded);
      *active_id = NULL;
      return TRUE;
    }

  if (!g_file_get_contents (path, &contents, &len, &local_error))
    {
      g_propagate_error (error, wrap_secret_error (g_steal_pointer (&local_error)));
      return FALSE;
    }

  if (len == 0)
    {
      *accounts = g_steal_pointer (&loaded);
      *active_id = NULL;
      return TRUE;
    }

  parser = json_parser_new ();
  if (!json_parser_load_from_data (parser, contents, (gssize) len, &local_error))
    {
      g_propagate_error (error, wrap_secret_error (g_steal_pointer (&local_error)));
      return FALSE;
    }

  root = json_parser_get_root (parser);
  if (root != NULL && JSON_NODE_HOLDS_OBJECT (root))
    {
      obj = json_node_get_object (root);
      JsonNode *sv = json_object_get_member (obj, "schema_version");
      if (sv != NULL &&
          (!JSON_NODE_HOLDS_VALUE (sv) ||
           json_node_get_value_type (sv) != G_TYPE_INT64 ||
           json_node_get_int (sv) != 1))
        {
          *accounts = g_steal_pointer (&loaded);
          *active_id = NULL;
          return TRUE;
        }
      if (json_object_has_member (obj, "active"))
        {
          JsonNode *active_node = json_object_get_member (obj, "active");
          if (active_node != NULL && JSON_NODE_HOLDS_VALUE (active_node) &&
              json_node_get_value_type (active_node) == G_TYPE_STRING)
            active = json_node_dup_string (active_node);
        }

      if (json_object_has_member (obj, "accounts"))
        {
          JsonNode *arr_node = json_object_get_member (obj, "accounts");
          JsonArray *arr = arr_node != NULL && JSON_NODE_HOLDS_ARRAY (arr_node)
                             ? json_node_get_array (arr_node) : NULL;
          guint n = arr != NULL ? json_array_get_length (arr) : 0;

          for (guint i = 0; i < n; i++)
            {
              JsonNode *elem = json_array_get_element (arr, i);
              JsonObject *item = elem != NULL && JSON_NODE_HOLDS_OBJECT (elem)
                                   ? json_node_get_object (elem) : NULL;
              g_autoptr (NuvashaLauncherAccount) acc =
                item != NULL ? account_from_json (item) : NULL;

              if (acc != NULL)
                g_ptr_array_add (loaded, g_steal_pointer (&acc));
            }
        }
    }

  *accounts = g_steal_pointer (&loaded);
  *active_id = g_steal_pointer (&active);
  return TRUE;
}

static gboolean
file_store_write (const char *path,
                  GPtrArray  *accounts,
                  const char *active_id,
                  GError    **error)
{
  g_autoptr (JsonBuilder) builder = json_builder_new ();
  g_autoptr (JsonGenerator) generator = json_generator_new ();
  g_autoptr (JsonNode) root = NULL;
  g_autofree char *data = NULL;
  g_autofree char *dir = g_path_get_dirname (path);
  g_autoptr (GError) local_error = NULL;

  g_mkdir_with_parents (dir, 0700);

  json_builder_begin_object (builder);
  json_builder_set_member_name (builder, "schema_version");
  json_builder_add_int_value (builder, 1);
  if (active_id != NULL && *active_id != '\0')
    {
      json_builder_set_member_name (builder, "active");
      json_builder_add_string_value (builder, active_id);
    }

  json_builder_set_member_name (builder, "accounts");
  json_builder_begin_array (builder);
  for (guint i = 0; i < accounts->len; i++)
    account_to_json (builder, g_ptr_array_index (accounts, i));
  json_builder_end_array (builder);
  json_builder_end_object (builder);

  root = json_builder_get_root (builder);
  json_generator_set_pretty (generator, TRUE);
  json_generator_set_indent (generator, 2);
  json_generator_set_root (generator, root);
  data = json_generator_to_data (generator, NULL);

  if (!g_file_set_contents_full (path, data, -1,
                                 G_FILE_SET_CONTENTS_CONSISTENT, 0600, &local_error))
    {
      g_propagate_error (error, wrap_secret_error (g_steal_pointer (&local_error)));
      return FALSE;
    }

  return TRUE;
}

typedef enum {
  FILE_OP_LOAD,
  FILE_OP_SAVE_ACCOUNT,
  FILE_OP_SAVE_ACTIVE,
  FILE_OP_REMOVE_ACCOUNT,
  FILE_OP_CLEAR_ACTIVE
} FileOpKind;

typedef struct {
  FileOpKind              kind;
  char                   *path;
  NuvashaLauncherAccount *account;
  char                   *account_id;
} FileOpData;

static void
file_op_data_free (gpointer data)
{
  FileOpData *op = data;
  if (op == NULL)
    return;
  g_free (op->path);
  g_clear_pointer (&op->account, nuvashalauncher_account_free);
  g_free (op->account_id);
  g_free (op);
}

static void
file_op_thread (GTask        *task,
                gpointer      source_object G_GNUC_UNUSED,
                gpointer      task_data,
                GCancellable *cancellable G_GNUC_UNUSED)
{
  FileOpData *op = task_data;
  g_autoptr (GError) error = NULL;

  g_mutex_lock (&file_store_mutex);

  if (op->kind == FILE_OP_LOAD)
    {
      LoadResult *res = g_new0 (LoadResult, 1);
      if (file_store_read (op->path, &res->accounts, &res->active_id, &error))
        {
          g_mutex_unlock (&file_store_mutex);
          g_task_return_pointer (task, res, load_result_free);
        }
      else
        {
          g_mutex_unlock (&file_store_mutex);
          load_result_free (res);
          g_task_return_error (task, g_steal_pointer (&error));
        }
      return;
    }

  g_autoptr (GPtrArray) accounts = NULL;
  g_autofree char *active_id = NULL;
  gboolean ok = file_store_read (op->path, &accounts, &active_id, &error);

  if (ok)
    {
      switch (op->kind)
        {
        case FILE_OP_SAVE_ACCOUNT:
          {
            gboolean replaced = FALSE;
            for (guint i = 0; i < accounts->len; i++)
              {
                NuvashaLauncherAccount *cur = g_ptr_array_index (accounts, i);
                if (g_strcmp0 (cur->id, op->account->id) == 0)
                  {
                    g_ptr_array_remove_index (accounts, i);
                    g_ptr_array_insert (accounts, (gint) i,
                                        nuvashalauncher_account_copy (op->account));
                    replaced = TRUE;
                    break;
                  }
              }
            if (!replaced)
              g_ptr_array_add (accounts, nuvashalauncher_account_copy (op->account));
            ok = file_store_write (op->path, accounts, active_id, &error);
            break;
          }
        case FILE_OP_SAVE_ACTIVE:
          ok = file_store_write (op->path, accounts, op->account_id, &error);
          break;
        case FILE_OP_REMOVE_ACCOUNT:
          for (guint i = 0; i < accounts->len; i++)
            {
              NuvashaLauncherAccount *cur = g_ptr_array_index (accounts, i);
              if (g_strcmp0 (cur->id, op->account_id) == 0)
                {
                  g_ptr_array_remove_index (accounts, i);
                  break;
                }
            }
          ok = file_store_write (op->path, accounts, active_id, &error);
          break;
        case FILE_OP_CLEAR_ACTIVE:
          ok = file_store_write (op->path, accounts, NULL, &error);
          break;
        case FILE_OP_LOAD:
          g_assert_not_reached ();
        }
    }

  g_mutex_unlock (&file_store_mutex);

  if (ok)
    g_task_return_boolean (task, TRUE);
  else
    g_task_return_error (task, g_steal_pointer (&error));
}

#endif

/* ---------------------------------------------------------- *
 * libsecret async load
 * ---------------------------------------------------------- */

typedef struct {
  GTask              *task;
  GPtrArray          *loaded;
  const SecretSchema *active_schema;
  guint               pending_retrieves;
} SecretLoadState;

static void
secret_load_state_free (SecretLoadState *state)
{
  if (state == NULL)
    return;
  g_clear_object (&state->task);
  g_clear_pointer (&state->loaded, g_ptr_array_unref);
  g_free (state);
}

static void
on_active_lookup_ready (GObject      *source G_GNUC_UNUSED,
                        GAsyncResult *result,
                        gpointer      user_data)
{
  SecretLoadState *state = user_data;
  g_autoptr (GError) local_error = NULL;
  char *active = secret_password_lookup_finish (result, &local_error);

  if (local_error != NULL)
    {
      if (active != NULL)
        secret_password_free (active);
      g_task_return_error (state->task, wrap_secret_error (g_steal_pointer (&local_error)));
      secret_load_state_free (state);
      return;
    }

  LoadResult *res = g_new0 (LoadResult, 1);
  res->accounts = g_steal_pointer (&state->loaded);
  if (active != NULL)
    {
      res->active_id = g_strdup (active);
      secret_password_free (active);
    }

  g_task_return_pointer (state->task, res, load_result_free);
  secret_load_state_free (state);
}

static void
start_active_lookup (SecretLoadState *state)
{
  secret_password_lookup (state->active_schema,
                          g_task_get_cancellable (state->task),
                          on_active_lookup_ready, state,
                          "kind", "active-account", NULL);
}

static void
on_retrieve_secret_ready (GObject      *source,
                          GAsyncResult *result,
                          gpointer      user_data)
{
  SecretLoadState *state = user_data;
  SecretRetrievable *retrievable = SECRET_RETRIEVABLE (source);
  g_autoptr (GError) retrieve_error = NULL;
  SecretValue *value =
    secret_retrievable_retrieve_secret_finish (retrievable, result, &retrieve_error);

  if (value != NULL)
    {
      g_autoptr (NuvashaLauncherAccount) account =
        account_from_payload (secret_value_get_text (value));
      secret_value_unref (value);
      if (account != NULL)
        g_ptr_array_add (state->loaded, g_steal_pointer (&account));
      else
        g_warning ("Ignoring unreadable account payload in Secret Service");
    }
  else if (retrieve_error != NULL &&
           !nuvashalauncher_error_is_cancelled (retrieve_error))
    {
      g_warning ("Failed to retrieve account secret: %s", retrieve_error->message);
    }

  state->pending_retrieves--;
  if (state->pending_retrieves == 0)
    {
      if (g_cancellable_is_cancelled (g_task_get_cancellable (state->task)))
        {
          g_task_return_new_error (state->task, G_IO_ERROR, G_IO_ERROR_CANCELLED,
                                   "account loading was cancelled");
          secret_load_state_free (state);
          return;
        }
      start_active_lookup (state);
    }
}

static void
on_search_ready (GObject      *source G_GNUC_UNUSED,
                 GAsyncResult *result,
                 gpointer      user_data)
{
  SecretLoadState *state = user_data;
  g_autoptr (GError) local_error = NULL;
  GList *items = secret_password_search_finish (result, &local_error);

  if (local_error != NULL)
    {
      g_list_free_full (items, g_object_unref);
      g_task_return_error (state->task, wrap_secret_error (g_steal_pointer (&local_error)));
      secret_load_state_free (state);
      return;
    }

  GPtrArray *to_retrieve = g_ptr_array_new_with_free_func (g_object_unref);
  for (GList *item = items; item != NULL; item = item->next)
    {
      SecretRetrievable *retrievable = SECRET_RETRIEVABLE (item->data);
      g_autoptr (GHashTable) item_attrs = secret_retrievable_get_attributes (retrievable);

      if (item_attrs == NULL || !g_hash_table_contains (item_attrs, "account-id"))
        continue;

      /* SECRET_SEARCH_LOAD_SECRETS already attaches SecretValue on SecretItem;
       * only fall back to retrieve_secret() if it was not populated. */
      if (SECRET_IS_ITEM (retrievable))
        {
          SecretValue *val = secret_item_get_secret (SECRET_ITEM (retrievable));
          if (val != NULL)
            {
              g_autoptr (NuvashaLauncherAccount) acc =
                account_from_payload (secret_value_get_text (val));
              secret_value_unref (val);
              if (acc != NULL)
                g_ptr_array_add (state->loaded, g_steal_pointer (&acc));
              continue;
            }
        }

      g_ptr_array_add (to_retrieve, g_object_ref (retrievable));
    }
  g_list_free_full (items, g_object_unref);

  if (to_retrieve->len == 0)
    {
      g_ptr_array_unref (to_retrieve);
      start_active_lookup (state);
      return;
    }

  state->pending_retrieves = to_retrieve->len;
  GCancellable *cancellable = g_task_get_cancellable (state->task);
  for (guint i = 0; i < to_retrieve->len; i++)
    {
      SecretRetrievable *retrievable = g_ptr_array_index (to_retrieve, i);
      secret_retrievable_retrieve_secret (retrievable, cancellable,
                                          on_retrieve_secret_ready, state);
    }
  g_ptr_array_unref (to_retrieve);
}

void
nuvashalauncher_secret_store_load_async (GCancellable        *cancellable,
                                         GAsyncReadyCallback  callback,
                                         gpointer             user_data)
{
  GTask *task = g_task_new (NULL, cancellable, callback, user_data);

#ifdef NUVASHALAUNCHER_TEST_BUILD
  const char *store_file = test_secret_store_file ();
  if (store_file != NULL)
    {
      FileOpData *op = g_new0 (FileOpData, 1);
      op->kind = FILE_OP_LOAD;
      op->path = g_strdup (store_file);
      g_task_set_task_data (task, op, file_op_data_free);
      g_task_run_in_thread (task, file_op_thread);
      g_object_unref (task);
      return;
    }

#endif
  SecretLoadState *state = g_new0 (SecretLoadState, 1);
  state->task = task;
  state->loaded = g_ptr_array_new_with_free_func ((GDestroyNotify) nuvashalauncher_account_free);
  state->active_schema = active_schema_for_store ();

  secret_password_search (account_schema_for_store (),
                          SECRET_SEARCH_ALL | SECRET_SEARCH_UNLOCK | SECRET_SEARCH_LOAD_SECRETS,
                          cancellable, on_search_ready, state,
                          NULL);
}

gboolean
nuvashalauncher_secret_store_load_finish (GAsyncResult  *result,
                                          GPtrArray    **accounts,
                                          char         **active_id,
                                          GError       **error)
{
  g_return_val_if_fail (G_IS_TASK (result), FALSE);
  g_return_val_if_fail (accounts != NULL, FALSE);
  g_return_val_if_fail (active_id != NULL, FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  LoadResult *res = g_task_propagate_pointer (G_TASK (result), error);
  if (res == NULL)
    return FALSE;

  *accounts = g_steal_pointer (&res->accounts);
  *active_id = g_steal_pointer (&res->active_id);
  load_result_free (res);
  return TRUE;
}

/* ---------------------------------------------------------- *
 * libsecret async store / clear
 * ---------------------------------------------------------- */

static void
on_store_ready (GObject      *source G_GNUC_UNUSED,
                GAsyncResult *result,
                gpointer      user_data)
{
  g_autoptr (GTask) task = G_TASK (user_data);
  g_autoptr (GError) local_error = NULL;

  if (!secret_password_store_finish (result, &local_error))
    g_task_return_error (task, wrap_secret_error (g_steal_pointer (&local_error)));
  else
    g_task_return_boolean (task, TRUE);
}

static void
on_clear_ready (GObject      *source G_GNUC_UNUSED,
                GAsyncResult *result,
                gpointer      user_data)
{
  g_autoptr (GTask) task = G_TASK (user_data);
  g_autoptr (GError) local_error = NULL;

  secret_password_clear_finish (result, &local_error);
  if (local_error != NULL)
    g_task_return_error (task, wrap_secret_error (g_steal_pointer (&local_error)));
  else
    g_task_return_boolean (task, TRUE);
}

void
nuvashalauncher_secret_store_save_account_async (const NuvashaLauncherAccount *account,
                                                 GCancellable                 *cancellable,
                                                 GAsyncReadyCallback           callback,
                                                 gpointer                      user_data)
{
  g_return_if_fail (account != NULL);

  GTask *task = g_task_new (NULL, cancellable, callback, user_data);

#ifdef NUVASHALAUNCHER_TEST_BUILD
  const char *store_file = test_secret_store_file ();
  if (store_file != NULL)
    {
      FileOpData *op = g_new0 (FileOpData, 1);
      op->kind = FILE_OP_SAVE_ACCOUNT;
      op->path = g_strdup (store_file);
      op->account = nuvashalauncher_account_copy (account);
      g_task_set_task_data (task, op, file_op_data_free);
      g_task_run_in_thread (task, file_op_thread);
      g_object_unref (task);
      return;
    }

#endif
  char *payload = account_payload (account);
  secret_password_store (account_schema_for_store (), SECRET_COLLECTION_DEFAULT,
                         "Nuvasha Launcher account", payload, cancellable,
                         on_store_ready, task,
                         "account-id", account->id, NULL);
  nuvashalauncher_secure_clear_string (&payload);
}

gboolean
nuvashalauncher_secret_store_save_account_finish (GAsyncResult  *result,
                                                  GError       **error)
{
  g_return_val_if_fail (G_IS_TASK (result), FALSE);
  return g_task_propagate_boolean (G_TASK (result), error);
}

void
nuvashalauncher_secret_store_save_active_async (const char          *account_id,
                                                GCancellable        *cancellable,
                                                GAsyncReadyCallback  callback,
                                                gpointer             user_data)
{
  g_return_if_fail (account_id != NULL);

  GTask *task = g_task_new (NULL, cancellable, callback, user_data);

#ifdef NUVASHALAUNCHER_TEST_BUILD
  const char *store_file = test_secret_store_file ();
  if (store_file != NULL)
    {
      FileOpData *op = g_new0 (FileOpData, 1);
      op->kind = FILE_OP_SAVE_ACTIVE;
      op->path = g_strdup (store_file);
      op->account_id = g_strdup (account_id);
      g_task_set_task_data (task, op, file_op_data_free);
      g_task_run_in_thread (task, file_op_thread);
      g_object_unref (task);
      return;
    }

#endif
  secret_password_store (active_schema_for_store (), SECRET_COLLECTION_DEFAULT,
                         "Nuvasha Launcher active account", account_id, cancellable,
                         on_store_ready, task,
                         "kind", "active-account", NULL);
}

gboolean
nuvashalauncher_secret_store_save_active_finish (GAsyncResult  *result,
                                                 GError       **error)
{
  g_return_val_if_fail (G_IS_TASK (result), FALSE);
  return g_task_propagate_boolean (G_TASK (result), error);
}

void
nuvashalauncher_secret_store_remove_account_async (const char          *account_id,
                                                   GCancellable        *cancellable,
                                                   GAsyncReadyCallback  callback,
                                                   gpointer             user_data)
{
  g_return_if_fail (account_id != NULL);

  GTask *task = g_task_new (NULL, cancellable, callback, user_data);

#ifdef NUVASHALAUNCHER_TEST_BUILD
  const char *store_file = test_secret_store_file ();
  if (store_file != NULL)
    {
      FileOpData *op = g_new0 (FileOpData, 1);
      op->kind = FILE_OP_REMOVE_ACCOUNT;
      op->path = g_strdup (store_file);
      op->account_id = g_strdup (account_id);
      g_task_set_task_data (task, op, file_op_data_free);
      g_task_run_in_thread (task, file_op_thread);
      g_object_unref (task);
      return;
    }

#endif
  secret_password_clear (account_schema_for_store (), cancellable,
                         on_clear_ready, task,
                         "account-id", account_id, NULL);
}

gboolean
nuvashalauncher_secret_store_remove_account_finish (GAsyncResult  *result,
                                                    GError       **error)
{
  g_return_val_if_fail (G_IS_TASK (result), FALSE);
  return g_task_propagate_boolean (G_TASK (result), error);
}

void
nuvashalauncher_secret_store_clear_active_async (GCancellable        *cancellable,
                                                 GAsyncReadyCallback  callback,
                                                 gpointer             user_data)
{
  GTask *task = g_task_new (NULL, cancellable, callback, user_data);

#ifdef NUVASHALAUNCHER_TEST_BUILD
  const char *store_file = test_secret_store_file ();
  if (store_file != NULL)
    {
      FileOpData *op = g_new0 (FileOpData, 1);
      op->kind = FILE_OP_CLEAR_ACTIVE;
      op->path = g_strdup (store_file);
      g_task_set_task_data (task, op, file_op_data_free);
      g_task_run_in_thread (task, file_op_thread);
      g_object_unref (task);
      return;
    }

#endif
  secret_password_clear (active_schema_for_store (), cancellable,
                         on_clear_ready, task,
                         "kind", "active-account", NULL);
}

gboolean
nuvashalauncher_secret_store_clear_active_finish (GAsyncResult  *result,
                                                  GError       **error)
{
  g_return_val_if_fail (G_IS_TASK (result), FALSE);
  return g_task_propagate_boolean (G_TASK (result), error);
}

static void
on_api_key_lookup_ready (GObject      *source G_GNUC_UNUSED,
                         GAsyncResult *result,
                         gpointer      user_data)
{
  g_autoptr (GTask) task = G_TASK (user_data);
  g_autoptr (GError) local_error = NULL;
  char *secret = secret_password_lookup_finish (result, &local_error);

  if (local_error != NULL)
    {
      if (secret != NULL)
        secret_password_free (secret);
      g_task_return_error (task, wrap_secret_error (g_steal_pointer (&local_error)));
      return;
    }

  char *copy = secret != NULL ? g_strdup (secret) : NULL;
  if (secret != NULL)
    secret_password_free (secret);
  g_task_return_pointer (task, copy, g_free);
}

void
nuvashalauncher_secret_store_load_api_key_async (const char          *service,
                                                 GCancellable        *cancellable,
                                                 GAsyncReadyCallback  callback,
                                                 gpointer             user_data)
{
  g_return_if_fail (service != NULL && *service != '\0');

  GTask *task = g_task_new (NULL, cancellable, callback, user_data);

#ifdef NUVASHALAUNCHER_TEST_BUILD
  if (test_secret_store_file () != NULL)
    {
      g_task_return_pointer (task, NULL, g_free);
      g_object_unref (task);
      return;
    }
#endif
  secret_password_lookup (api_key_schema_for_store (), cancellable,
                          on_api_key_lookup_ready, task,
                          "service", service, NULL);
}

char *
nuvashalauncher_secret_store_load_api_key_finish (GAsyncResult  *result,
                                                  GError       **error)
{
  g_return_val_if_fail (G_IS_TASK (result), NULL);
  return g_task_propagate_pointer (G_TASK (result), error);
}

void
nuvashalauncher_secret_store_save_api_key_async (const char          *service,
                                                 const char          *api_key,
                                                 GCancellable        *cancellable,
                                                 GAsyncReadyCallback  callback,
                                                 gpointer             user_data)
{
  g_return_if_fail (service != NULL && *service != '\0');

  GTask *task = g_task_new (NULL, cancellable, callback, user_data);

#ifdef NUVASHALAUNCHER_TEST_BUILD
  if (test_secret_store_file () != NULL)
    {
      g_task_return_boolean (task, TRUE);
      g_object_unref (task);
      return;
    }
#endif
  if (api_key == NULL || *api_key == '\0')
    {
      secret_password_clear (api_key_schema_for_store (), cancellable,
                             on_clear_ready, task,
                             "service", service, NULL);
      return;
    }

  secret_password_store (api_key_schema_for_store (), SECRET_COLLECTION_DEFAULT,
                         "Nuvasha Launcher API key", api_key, cancellable,
                         on_store_ready, task,
                         "service", service, NULL);
}

gboolean
nuvashalauncher_secret_store_save_api_key_finish (GAsyncResult  *result,
                                                  GError       **error)
{
  g_return_val_if_fail (G_IS_TASK (result), FALSE);
  return g_task_propagate_boolean (G_TASK (result), error);
}
