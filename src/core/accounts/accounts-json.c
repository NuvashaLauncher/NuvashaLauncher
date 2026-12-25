/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Account JSON serialization and parsing. */

#include "accounts-private.h"
#include "util/json.h"

static void
add_opt_string (JsonBuilder *builder, const char *name, const char *value)
{
  if (value == NULL || *value == '\0')
    return;
  json_builder_set_member_name (builder, name);
  json_builder_add_string_value (builder, value);
}

void
account_to_json (JsonBuilder *builder, const NuvashaLauncherAccount *account)
{
  json_builder_begin_object (builder);
  json_builder_set_member_name (builder, "type");
  json_builder_add_string_value (builder, account->type == NUVASHALAUNCHER_ACCOUNT_MICROSOFT ? "microsoft" : "offline");
  json_builder_set_member_name (builder, "id");
  json_builder_add_string_value (builder, account->id);
  json_builder_set_member_name (builder, "name");
  json_builder_add_string_value (builder, account->name);
  json_builder_set_member_name (builder, "uuid");
  json_builder_add_string_value (builder, account->uuid);

  if (account->type == NUVASHALAUNCHER_ACCOUNT_MICROSOFT)
    {
      add_opt_string (builder, "access_token", account->access_token);
      add_opt_string (builder, "refresh_token", account->refresh_token);
      if (account->expires_at > 0)
        {
          g_autoptr (GDateTime) dt = g_date_time_new_from_unix_utc (account->expires_at);
          if (dt != NULL)
            {
              g_autofree char *iso = g_date_time_format_iso8601 (dt);
              add_opt_string (builder, "expires_at", iso);
            }
        }
    }

  add_opt_string (builder, "avatar_url", account->avatar_url);
  add_opt_string (builder, "skin_model", account->skin_model);
  add_opt_string (builder, "cape_id", account->cape_id);
  add_opt_string (builder, "cape_alias", account->cape_alias);
  add_opt_string (builder, "cape_url", account->cape_url);
  json_builder_end_object (builder);
}

NuvashaLauncherAccount *
account_from_json (JsonObject *object)
{
  g_autofree char *type = nuvashalauncher_json_object_dup_string (object, "type");
  g_autofree char *id = nuvashalauncher_json_object_dup_string (object, "id");
  g_autofree char *name = nuvashalauncher_json_object_dup_string (object, "name");
  g_autofree char *uuid = nuvashalauncher_json_object_dup_string (object, "uuid");
  NuvashaLauncherAccount *account;

  if (type == NULL || id == NULL || *id == '\0' || name == NULL ||
      *name == '\0' || uuid == NULL || *uuid == '\0')
    return NULL;
  if (!g_str_equal (type, "microsoft") && !g_str_equal (type, "offline"))
    return NULL;

  account = g_new0 (NuvashaLauncherAccount, 1);
  account->type = g_str_equal (type, "microsoft") ? NUVASHALAUNCHER_ACCOUNT_MICROSOFT
                                                  : NUVASHALAUNCHER_ACCOUNT_OFFLINE;
  account->id = g_steal_pointer (&id);
  account->name = g_steal_pointer (&name);
  account->uuid = g_steal_pointer (&uuid);
  if (account->type == NUVASHALAUNCHER_ACCOUNT_MICROSOFT)
    {
      account->access_token = nuvashalauncher_json_object_dup_string (object, "access_token");
      account->refresh_token = nuvashalauncher_json_object_dup_string (object, "refresh_token");
      JsonNode *node = json_object_get_member (object, "expires_at");
      if (node != NULL && JSON_NODE_HOLDS_VALUE (node))
        {
          GType vt = json_node_get_value_type (node);
          if (vt == G_TYPE_STRING)
            {
              const char *s = json_node_get_string (node);
              if (s != NULL && *s != '\0')
                {
                  g_autoptr (GDateTime) dt = g_date_time_new_from_iso8601 (s, NULL);
                  if (dt != NULL)
                    account->expires_at = g_date_time_to_unix (dt);
                }
            }
          else if (vt == G_TYPE_INT64)
            account->expires_at = json_node_get_int (node);
        }
    }
  account->avatar_url = nuvashalauncher_json_object_dup_string (object, "avatar_url");
  account->skin_model = nuvashalauncher_json_object_dup_string (object, "skin_model");
  account->cape_id = nuvashalauncher_json_object_dup_string (object, "cape_id");
  account->cape_alias = nuvashalauncher_json_object_dup_string (object, "cape_alias");
  account->cape_url = nuvashalauncher_json_object_dup_string (object, "cape_url");
  return account;
}
