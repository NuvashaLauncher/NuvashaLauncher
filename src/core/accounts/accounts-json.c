/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Account JSON serialization and parsing. */

#include "accounts-private.h"
#include "util/json.h"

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
      json_builder_set_member_name (builder, "access-token");
      if (account->access_token != NULL)
        json_builder_add_string_value (builder, account->access_token);
      else
        json_builder_add_null_value (builder);
      json_builder_set_member_name (builder, "refresh-token");
      if (account->refresh_token != NULL)
        json_builder_add_string_value (builder, account->refresh_token);
      else
        json_builder_add_null_value (builder);
      json_builder_set_member_name (builder, "expires-at");
      json_builder_add_int_value (builder, account->expires_at);
    }

  json_builder_set_member_name (builder, "avatar");
  account->avatar_url != NULL ? json_builder_add_string_value (builder, account->avatar_url)
                              : json_builder_add_null_value (builder);
  json_builder_set_member_name (builder, "skin-model");
  account->skin_model != NULL ? json_builder_add_string_value (builder, account->skin_model)
                              : json_builder_add_null_value (builder);
  json_builder_set_member_name (builder, "cape-id");
  account->cape_id != NULL ? json_builder_add_string_value (builder, account->cape_id)
                           : json_builder_add_null_value (builder);
  json_builder_set_member_name (builder, "cape-alias");
  account->cape_alias != NULL ? json_builder_add_string_value (builder, account->cape_alias)
                              : json_builder_add_null_value (builder);
  json_builder_set_member_name (builder, "cape-url");
  account->cape_url != NULL ? json_builder_add_string_value (builder, account->cape_url)
                            : json_builder_add_null_value (builder);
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
      account->access_token = nuvashalauncher_json_object_dup_string (object, "access-token");
      account->refresh_token = nuvashalauncher_json_object_dup_string (object, "refresh-token");
    }
  account->avatar_url = nuvashalauncher_json_object_dup_string (object, "avatar");
  account->skin_model = nuvashalauncher_json_object_dup_string (object, "skin-model");
  account->cape_id = nuvashalauncher_json_object_dup_string (object, "cape-id");
  account->cape_alias = nuvashalauncher_json_object_dup_string (object, "cape-alias");
  account->cape_url = nuvashalauncher_json_object_dup_string (object, "cape-url");
  {
    JsonNode *node = json_object_get_member (object, "expires-at");
    if (node != NULL && JSON_NODE_HOLDS_VALUE (node) &&
        json_node_get_value_type (node) == G_TYPE_INT64)
      account->expires_at = json_node_get_int (node);
  }
  return account;
}
