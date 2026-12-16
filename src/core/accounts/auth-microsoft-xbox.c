/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "auth-microsoft-private.h"
#include "accounts/accounts-private.h"
#include "util/i18n.h"

#include <json-glib/json-glib.h>
#include <string.h>

static void ask_xsts (AuthRequest *self);
static void ask_minecraft (AuthRequest *self);
static void ask_entitlements (AuthRequest *self);
static void ask_profile (AuthRequest *self);

/* ---------------------------------------------------------- *
 * Step 3: Xbox Live authentication
 * ---------------------------------------------------------- */

void
auth_xbox_ask_xbl (AuthRequest *self, const char *access_token)
{
  g_autoptr (JsonBuilder) builder = json_builder_new ();
  g_autoptr (JsonGenerator) generator = json_generator_new ();
  g_autoptr (JsonNode) root = NULL;
  g_autofree char *body = NULL;
  g_autofree char *rps_ticket = NULL;
  const char *headers[] = { "x-xbl-contract-version",
                            NUVASHALAUNCHER_XBOX_CONTRACT_VERSION, "Accept",
                            "application/json", NULL };

  json_builder_begin_object (builder);
  json_builder_set_member_name (builder, "Properties");
  json_builder_begin_object (builder);
  json_builder_set_member_name (builder, "AuthMethod");
  json_builder_add_string_value (builder, "RPS");
  json_builder_set_member_name (builder, "SiteName");
  json_builder_add_string_value (builder, "user.auth.xboxlive.com");
  rps_ticket = g_strdup_printf ("d=%s", access_token);

  json_builder_set_member_name (builder, "RpsTicket");
  json_builder_add_string_value (builder, rps_ticket);
  json_builder_end_object (builder);
  json_builder_set_member_name (builder, "RelyingParty");
  json_builder_add_string_value (builder, "http://auth.xboxlive.com");
  json_builder_set_member_name (builder, "TokenType");
  json_builder_add_string_value (builder, "JWT");
  json_builder_end_object (builder);

  root = json_builder_get_root (builder);
  json_generator_set_root (generator, root);
  body = json_generator_to_data (generator, NULL);
  auth_request_send (self, NUVASHALAUNCHER_XBOX_USER_URL, SOUP_METHOD_POST, body,
             "application/json", headers, STEP_XBL);
  nuvashalauncher_secure_clear_string (&rps_ticket);
  nuvashalauncher_secure_clear_string (&body);
}

void
auth_xbox_xbl_answered (AuthRequest *self)
{
  g_autoptr (NuvashaLauncherXboxToken) token = NULL;
  g_autoptr (GError) error = NULL;

  if (!SOUP_STATUS_IS_SUCCESSFUL (self->status))
    {
      auth_request_fail (self, auth_request_refusal (self->body, self->status, NUVASHALAUNCHER_AUTH_ERROR_XBOX,
                           "Xbox Live refused the sign-in"));
      return;
    }

  token = nuvashalauncher_auth_xbox_token_from_json (self->body, -1, &error);

  if (token == NULL)
    {
      auth_request_fail (self, g_steal_pointer (&error));
      return;
    }

  g_free (self->xbl_token);
  self->xbl_token = g_steal_pointer (&token->token);
  g_free (self->xbl_user_hash);
  self->xbl_user_hash = g_steal_pointer (&token->user_hash);

  ask_xsts (self);
}

/* ---------------------------------------------------------- *
 * Step 4: XSTS authorization
 * ---------------------------------------------------------- */

static void
ask_xsts (AuthRequest *self)
{
  g_autoptr (JsonBuilder) builder = json_builder_new ();
  g_autoptr (JsonGenerator) generator = json_generator_new ();
  g_autoptr (JsonNode) root = NULL;
  g_autofree char *body = NULL;
  const char *headers[] = { "x-xbl-contract-version",
                            NUVASHALAUNCHER_XBOX_CONTRACT_VERSION, "Accept",
                            "application/json", NULL };

  /* The relying party is what says which services the token is for, and
     the ones being asked for are the Minecraft services. */
  json_builder_begin_object (builder);
  json_builder_set_member_name (builder, "Properties");
  json_builder_begin_object (builder);
  json_builder_set_member_name (builder, "SandboxId");
  json_builder_add_string_value (builder, "RETAIL");
  json_builder_set_member_name (builder, "UserTokens");
  json_builder_begin_array (builder);
  json_builder_add_string_value (builder, self->xbl_token);
  json_builder_end_array (builder);
  json_builder_end_object (builder);
  json_builder_set_member_name (builder, "RelyingParty");
  json_builder_add_string_value (builder, NUVASHALAUNCHER_MINECRAFT_RELYING_PARTY);
  json_builder_set_member_name (builder, "TokenType");
  json_builder_add_string_value (builder, "JWT");
  json_builder_end_object (builder);

  root = json_builder_get_root (builder);
  json_generator_set_root (generator, root);
  body = json_generator_to_data (generator, NULL);

  auth_request_send (self, NUVASHALAUNCHER_XBOX_XSTS_URL, SOUP_METHOD_POST, body, "application/json",
             headers, STEP_XSTS);
}

void
auth_xbox_xsts_answered (AuthRequest *self)
{
  g_autoptr (NuvashaLauncherXboxToken) token = NULL;
  g_autoptr (GError) error = NULL;

  token = nuvashalauncher_auth_xbox_token_from_json (self->body, -1, &error);

  if (token == NULL)
    {
      if (error != NULL)
        auth_request_fail (self, g_steal_pointer (&error));
      else if (!SOUP_STATUS_IS_SUCCESSFUL (self->status))
        auth_request_fail (self, auth_request_refusal (self->body, self->status, NUVASHALAUNCHER_AUTH_ERROR_XBOX,
                             "XSTS refused the token request"));
      else
        auth_request_fail (self, g_error_new_literal (NUVASHALAUNCHER_AUTH_ERROR,
                                         NUVASHALAUNCHER_AUTH_ERROR_PARSE,
                                         "XSTS answered with no token"));
      return;
    }

  if (!SOUP_STATUS_IS_SUCCESSFUL (self->status))
    {
      auth_request_fail (self, auth_request_refusal (self->body, self->status, NUVASHALAUNCHER_AUTH_ERROR_XBOX,
                           "Xbox services refused the sign-in"));
      return;
    }

  g_free (self->xsts_token);
  self->xsts_token = g_steal_pointer (&token->token);

  /* The services are told who the player is by the hash the user token
     came with, and without it there is nobody to sign in as. */
  if (self->xbl_user_hash == NULL)
    {
      auth_request_fail (self, g_error_new_literal (NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_PARSE,
                                       "Xbox services answered with a token "
                                       "and no user"));
      return;
    }

  ask_minecraft (self);
}

/* ---------------------------------------------------------- *
 * Step 5: Minecraft services login
 * ---------------------------------------------------------- */

static void
ask_minecraft (AuthRequest *self)
{
  g_autoptr (JsonBuilder) builder = json_builder_new ();
  g_autoptr (JsonGenerator) generator = json_generator_new ();
  g_autoptr (JsonNode) root = NULL;
  g_autofree char *xtoken = NULL;
  g_autofree char *body = NULL;
  const char *headers[] = { "Accept", "application/json", NULL };

  /* Current Minecraft services use the launcher login contract. The request
   * sends the XBL3 token and explicitly identifies the PC launcher;
   * the older login_with_xbox identityToken endpoint can return a token that
   * is not accepted by the entitlement/profile services. */
  xtoken = g_strdup_printf ("XBL3.0 x=%s;%s", self->xbl_user_hash,
                            self->xsts_token);

  json_builder_begin_object (builder);
  json_builder_set_member_name (builder, "xtoken");
  json_builder_add_string_value (builder, xtoken);
  json_builder_set_member_name (builder, "platform");
  json_builder_add_string_value (builder, "PC_LAUNCHER");
  json_builder_end_object (builder);

  root = json_builder_get_root (builder);
  json_generator_set_root (generator, root);
  body = json_generator_to_data (generator, NULL);

  auth_request_send (self, NUVASHALAUNCHER_MINECRAFT_SERVICES_URL "/launcher/login",
             SOUP_METHOD_POST, body, "application/json", headers, STEP_MINECRAFT);
}

void
auth_xbox_minecraft_answered (AuthRequest *self)
{
  g_autoptr (NuvashaLauncherOAuthToken) token = NULL;
  g_autoptr (GError) error = NULL;

  if (!SOUP_STATUS_IS_SUCCESSFUL (self->status))
    {
      /* "Invalid app registration" is what the services answer an Azure
         application that is not registered for Minecraft with, and it
         comes through in the sentence they give. */
      auth_request_fail (self, auth_request_refusal (self->body, self->status, NUVASHALAUNCHER_AUTH_ERROR_XBOX,
                           "the Minecraft services refused the sign-in"));
      return;
    }

  token = nuvashalauncher_auth_minecraft_token_from_json (self->body, -1,
                                                          g_get_real_time () / 1000000,
                                                          &error);

  if (token == NULL)
    {
      auth_request_fail (self, g_steal_pointer (&error));
      return;
    }

  nuvashalauncher_secure_clear_string (&self->mc_access_token);
  self->mc_access_token = g_steal_pointer (&token->access_token);
  self->mc_expires_at = token->expires_at;

  ask_entitlements (self);
}

/* ---------------------------------------------------------- *
 * Step 6: Entitlements check
 * ---------------------------------------------------------- */

static void
ask_entitlements (AuthRequest *self)
{
  g_autofree char *authorization = NULL;
  g_autofree char *url = NULL;
  g_autofree char *request_id = g_uuid_string_random ();
  const char *headers[] = { "Authorization", NULL, "Accept",
                            "application/json", NULL };

  authorization = g_strconcat ("Bearer ", self->mc_access_token, NULL);
  headers[1] = authorization;

  /* Current Minecraft services use the license endpoint with a request id.
     The older mcstore endpoint can return a legacy-shaped
     response or reject otherwise valid accounts. */
  url = g_strdup_printf (NUVASHALAUNCHER_MINECRAFT_SERVICES_URL
                         "/entitlements/license?requestId=%s", request_id);
  auth_request_send (self, url, SOUP_METHOD_GET, NULL, NULL, headers, STEP_ENTITLEMENTS);
}

void
auth_xbox_entitlements_answered (AuthRequest *self)
{
  g_autoptr (GError) error = NULL;

  if (!SOUP_STATUS_IS_SUCCESSFUL (self->status))
    {
      auth_request_fail (self, auth_request_refusal (self->body, self->status, NUVASHALAUNCHER_AUTH_ERROR_XBOX,
                           "the Minecraft services did not answer with what "
                           "this account owns"));
      return;
    }

  if (!nuvashalauncher_auth_owns_minecraft_from_json (self->body, -1, &error))
    auth_request_fail (self, g_steal_pointer (&error));
  else
    ask_profile (self);
}

/* ---------------------------------------------------------- *
 * Step 7: Minecraft profile
 * ---------------------------------------------------------- */

static void
ask_profile (AuthRequest *self)
{
  g_autofree char *authorization = NULL;
  const char *headers[] = { "Authorization", NULL, "Accept",
                            "application/json", NULL };

  authorization = g_strconcat ("Bearer ", self->mc_access_token, NULL);
  headers[1] = authorization;

  auth_request_send (self, NUVASHALAUNCHER_MINECRAFT_SERVICES_URL "/minecraft/profile",
             SOUP_METHOD_GET, NULL, NULL, headers, STEP_PROFILE);
}

void
auth_xbox_profile_answered (AuthRequest *self)
{
  g_autoptr (NuvashaLauncherMinecraftProfile) profile = NULL;
  g_autoptr (GError) error = NULL;
  g_autofree char *uuid = NULL;
  NuvashaLauncherAccount *account = NULL;

  if (!SOUP_STATUS_IS_SUCCESSFUL (self->status))
    {
      if (self->status == SOUP_STATUS_NOT_FOUND)
        auth_request_fail (self, auth_request_refusal (self->body, self->status, NUVASHALAUNCHER_AUTH_ERROR_NO_PROFILE,
                             "this account has never played Minecraft: Java Edition"));
      else if (self->status == SOUP_STATUS_UNAUTHORIZED)
        auth_request_fail (self, auth_request_refusal (self->body, self->status, NUVASHALAUNCHER_AUTH_ERROR_REAUTH,
                             "the Minecraft profile service rejected the session"));
      else
        auth_request_fail (self, auth_request_refusal (self->body, self->status, NUVASHALAUNCHER_AUTH_ERROR_SERVICE,
                             "the Minecraft profile service refused the request"));
      return;
    }

  profile = nuvashalauncher_auth_profile_from_json (self->body, -1, &error);

  if (profile == NULL)
    {
      auth_request_fail (self, g_steal_pointer (&error));
      return;
    }

  uuid = nuvashalauncher_auth_profile_uuid (profile->id);

  if (uuid == NULL)
    {
      auth_request_fail (self,
            g_error_new (NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_PARSE,
                         "the Minecraft services answered with a profile id "
                         "that is not a uuid"));
      return;
    }

  /* What the launcher is handed: who the player is, and the token it is
     run with. Nothing else of the chain is kept. */
  account = g_new0 (NuvashaLauncherAccount, 1);
  account->type = NUVASHALAUNCHER_ACCOUNT_MICROSOFT;
  account->id = g_strdup (profile->id);
  account->name = g_strdup (profile->name);
  account->uuid = g_steal_pointer (&uuid);
  account->access_token = g_strdup (self->mc_access_token);
  account->expires_at = self->mc_expires_at;
  account->refresh_token = g_strdup (self->microsoft_refresh_token);
  account->avatar_url = g_strdup (profile->avatar_url);
  account->skin_model = g_strdup (profile->skin_model);
  account->cape_id = g_strdup (profile->cape_id);

  auth_request_succeed (self, account, (GDestroyNotify) nuvashalauncher_account_free);
}
