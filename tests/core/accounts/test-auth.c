/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Tests for nuvashalauncher-auth-microsoft: what nuvashalauncher reads out of what each service
 * of the sign-in answered.
 *
 * The chain is seven requests in a row, and every one of them answers
 * either with something to go on with or with a refusal. What has to be
 * right is reading the code, tokens, user, account ownership, player profile,
 * and useful error messages rather than raw service status codes.
 *
 * The answers come from the fixtures in tests/fixtures, in the shape the
 * services document, so nothing here needs the network and nothing waits
 * for a browser. */

#include "accounts/auth-microsoft.h"

#include <glib.h>
#include <libsoup/soup.h>
#include <stdlib.h>
#include <string.h>

typedef struct
{
  GMainLoop *loop;
  NuvashaLauncherTaskScope *scope;
  GError *error;
} AuthWait;

typedef struct
{
  GMainLoop *loop;
  NuvashaLauncherTaskScope *scope;
  NuvashaLauncherAccount *account;
  GError *error;
  gboolean refresh;
} AuthSuccessWait;

typedef struct
{
  const char *target_url_prefix;
  gint status;
  const char *fixture_name;
  const char *raw_body;
} AuthTransportOverride;

static char *fixture (const char *name);

static void
auth_success_finished (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                       gpointer user_data)
{
  AuthSuccessWait *wait = user_data;

  if (wait->refresh)
    wait->account = nuvashalauncher_auth_refresh_finish (result, &wait->error);
  else
    wait->account = nuvashalauncher_auth_sign_in_finish (result, &wait->error);

  nuvashalauncher_task_scope_unref (wait->scope);
  wait->scope = NULL;
  g_main_loop_quit (wait->loop);
}

static gboolean
auth_fixture_transport (const char *url, const char *method,
                        const char *body, const char **headers,
                        gint *out_status, char **out_body,
                        gpointer user_data, GError **error G_GNUC_UNUSED)
{
  const AuthTransportOverride *override = user_data;
  const char *name = NULL;

  if (g_strcmp0 (url, NUVASHALAUNCHER_MICROSOFT_TOKEN_URL) == 0)
    {
      g_assert_cmpstr (method, ==, SOUP_METHOD_POST);
      g_assert_nonnull (body);
      name = "auth-token-ok.json";
    }
  else if (g_strcmp0 (url, NUVASHALAUNCHER_XBOX_USER_URL) == 0)
    {
      g_assert_cmpstr (method, ==, SOUP_METHOD_POST);
      g_assert_nonnull (body);
      g_assert_nonnull (headers);
      name = "auth-xbl-user.json";
    }
  else if (g_strcmp0 (url, NUVASHALAUNCHER_XBOX_XSTS_URL) == 0)
    {
      g_assert_cmpstr (method, ==, SOUP_METHOD_POST);
      g_assert_nonnull (body);
      g_assert_nonnull (headers);
      name = "auth-xsts-ok.json";
    }
  else if (g_strcmp0 (url, NUVASHALAUNCHER_MINECRAFT_SERVICES_URL "/launcher/login") == 0)
    {
      g_assert_cmpstr (method, ==, SOUP_METHOD_POST);
      g_assert_nonnull (body);
      g_assert_nonnull (headers);
      name = "auth-minecraft-token.json";
    }
  else if (g_str_has_prefix (url, NUVASHALAUNCHER_MINECRAFT_SERVICES_URL
                            "/entitlements/license?requestId="))
    {
      g_assert_cmpstr (method, ==, SOUP_METHOD_GET);
      g_assert_nonnull (headers);
      name = "auth-entitlements-owned.json";
    }
  else if (g_strcmp0 (url, NUVASHALAUNCHER_MINECRAFT_SERVICES_URL "/minecraft/profile") == 0)
    {
      g_assert_cmpstr (method, ==, SOUP_METHOD_GET);
      g_assert_nonnull (headers);
      name = "auth-profile.json";
    }
  else
    {
      g_assert_not_reached ();
    }

  if (override != NULL && g_str_has_prefix (url, override->target_url_prefix))
    {
      *out_status = override->status;
      *out_body = override->raw_body != NULL
                    ? g_strdup (override->raw_body)
                    : fixture (override->fixture_name);
      return TRUE;
    }

  *out_status = 200;
  *out_body = fixture (name);
  return TRUE;
}

static void
auth_error_finished (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                     gpointer user_data)
{
  AuthWait *wait = user_data;

  g_assert_false (g_task_propagate_boolean (G_TASK (result), &wait->error));
  nuvashalauncher_task_scope_unref (wait->scope);
  wait->scope = NULL;
  g_main_loop_quit (wait->loop);
}

static void
run_auth_error_step (const char *target_url_prefix, gint status,
                     const char *fixture_name, const char *raw_body,
                     guint expires_in, NuvashaLauncherAuthError code,
                     const char *message)
{
  AuthTransportOverride override = {
    .target_url_prefix = target_url_prefix,
    .status = status,
    .fixture_name = fixture_name,
    .raw_body = raw_body,
  };
  NuvashaLauncherDeviceCode device_code = { 0 };
  NuvashaLauncherAuthOptions options = {
    .transport = auth_fixture_transport,
    .transport_data = &override,
  };
  AuthWait wait = { 0 };

  device_code.device_code = (char *) "device-code-for-test";
  device_code.interval = 1;
  device_code.expires_in = expires_in;

  wait.loop = g_main_loop_new (NULL, FALSE);
  wait.scope = nuvashalauncher_auth_sign_in_async_with_options (&device_code,
                                                                &options,
                                                                auth_error_finished,
                                                                &wait);
  g_main_loop_run (wait.loop);

  g_assert_null (wait.scope);
  g_assert_error (wait.error, NUVASHALAUNCHER_AUTH_ERROR, code);
  if (message != NULL)
    g_assert_nonnull (strstr (wait.error->message, message));
  g_clear_error (&wait.error);
  g_main_loop_unref (wait.loop);
}

#ifndef NUVASHALAUNCHER_TEST_FIXTURES
#define NUVASHALAUNCHER_TEST_FIXTURES "tests/fixtures"
#endif

/* The document of a fixture, which is what every answer of the chain is
   read out of. (transfer full) */
static char *
fixture (const char *name)
{
  g_autofree char *path = g_build_filename (NUVASHALAUNCHER_TEST_FIXTURES, "accounts", name, NULL);
  g_autofree char *json = NULL;
  g_autoptr (GError) error = NULL;

  if (!g_file_get_contents (path, &json, NULL, &error))
    g_error ("the fixture \"%s\" cannot be read: %s", name, error->message);

  return g_steal_pointer (&json);
}

/* ---------------------------------------------------------- *
 * The code a user is asked to type
 * ---------------------------------------------------------- */

static void
test_device_code (void)
{
  g_autofree char *json = fixture ("auth-device-code.json");
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherDeviceCode) code = NULL;

  code = nuvashalauncher_auth_device_code_from_json (json, -1, &error);

  g_assert_no_error (error);
  g_assert_nonnull (code);

  g_assert_cmpstr (code->user_code, ==, "ABCDE-FGHIJ");
  g_assert_cmpstr (code->verification_uri, ==,
                   "https://microsoft.com/devicelogin");

  /* What the chain polls with is there as well: the dialog shows the code
     the user types and the chain needs the other half of the pair. */
  g_assert_cmpstr (code->device_code, ==,
                   "AQCTZn0h9aJ3nM4Kd8pQ2r7tUvWxYz");

  /* How long it is good for and how often it may be asked about. */
  g_assert_cmpuint (code->expires_in, ==, 900);
  g_assert_cmpuint (code->interval, ==, 5);

  /* What Microsoft says about it is what a user is shown: it is written
     for this exact moment and names the code. */
  g_assert_nonnull (code->message);
  g_assert_nonnull (strstr (code->message, "ABCDE-FGHIJ"));
}

/* A service that refuses says what is wrong in the document, and a
   document that is not one is not a sign-in anybody can do. */
static void
test_device_code_errors (void)
{
  g_autofree char *error_json = fixture ("auth-device-code-error.json");
  g_autofree char *not_a_document = g_strdup ("this is not a document");
  g_autofree char *no_place =
    g_strdup ("{\"user_code\":\"ABCDE-FGHIJ\",\"device_code\":\"x\"}");
  g_autofree char *bare = g_strdup ("{\"user_code\":\"ABC\",\"device_code\":\"d\","
                                    "\"verification_uri\":"
                                    "\"https://microsoft.com/x\"}");
  g_autoptr (GError) error = NULL;

  /* A refusal is not a code: there is nothing for a user to type. */
  g_assert_null (
      nuvashalauncher_auth_device_code_from_json (error_json, -1, &error));
  g_assert_error (error, NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_DEVICE_CODE);
  g_assert_nonnull (strstr (error->message, "code to sign in with"));
  g_clear_error (&error);

  /* Neither is a document that is not one. */
  g_assert_null (nuvashalauncher_auth_device_code_from_json (not_a_document, -1, &error));
  g_assert_error (error, NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_PARSE);
  g_clear_error (&error);

  /* A code without a place to type it would be nothing a user could do
     with, so it is refused rather than shown empty. */
  g_assert_null (nuvashalauncher_auth_device_code_from_json (no_place, -1, &error));
  g_assert_error (error, NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_DEVICE_CODE);
  g_clear_error (&error);

  /* The interval a service does not give is one Nuvasha Launcher asks about every five
     seconds, which is what the device code flow documents. */
  {
    g_autoptr (NuvashaLauncherDeviceCode) code =
      nuvashalauncher_auth_device_code_from_json (bare, -1, &error);

    g_assert_no_error (error);
    g_assert_nonnull (code);
    g_assert_cmpuint (code->interval, ==, 5);
    g_assert_cmpuint (code->expires_in, >, 0);
  }

  const guint intervals[] = { 0, 1, 3600, 3601 };
  const guint expected[] = { 5, 1, 3600, 5 };
  for (guint i = 0; i < G_N_ELEMENTS (intervals); i++)
    {
      g_autofree char *json = g_strdup_printf (
        "{\"user_code\":\"ABC\",\"device_code\":\"d\",\"verification_uri\":"
        "\"https://microsoft.com/x\",\"interval\":%u}", intervals[i]);
      g_autoptr (NuvashaLauncherDeviceCode) code =
        nuvashalauncher_auth_device_code_from_json (json, -1, &error);
      g_assert_no_error (error);
      g_assert_nonnull (code);
      g_assert_cmpuint (code->interval, ==, expected[i]);
    }

  g_print ("ok - the code a user types, and the refusals that are not one\n");
}

static void
test_token_expiry_limits (void)
{
  static const struct {
    gint64 lifetime;
    gint64 expected;
  } cases[] = { { -1, 0 }, { 0, 0 }, { 1, G_MAXINT64 - 1 }, { 3, G_MAXINT64 } };
  for (guint i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      g_autofree char *json = g_strdup_printf (
        "{\"access_token\":\"sample\",\"expires_in\":%" G_GINT64_FORMAT "}", cases[i].lifetime);
      g_autoptr (NuvashaLauncherOAuthToken) oauth =
        nuvashalauncher_auth_oauth_token_from_json (json, -1, G_MAXINT64 - 2, NULL);
      g_autoptr (NuvashaLauncherOAuthToken) game =
        nuvashalauncher_auth_minecraft_token_from_json (json, -1, G_MAXINT64 - 2, NULL);
      g_assert_nonnull (oauth);
      g_assert_nonnull (game);
      g_assert_cmpint (oauth->expires_at, ==, cases[i].expected);
      g_assert_cmpint (game->expires_at, ==, cases[i].expected);
    }
}

static void
test_token (void)
{
  g_autofree char *json = fixture ("auth-token-ok.json");
  const gint64 now = 1800000000;
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherOAuthToken) token = NULL;

  token = nuvashalauncher_auth_oauth_token_from_json (json, -1, now, &error);

  g_assert_no_error (error);
  g_assert_nonnull (token);
  g_assert_cmpstr (token->access_token, ==,
                   "eyJ0eXAiOiJKV1QiLCJhbGciOiJSUzI1NiJ9.microsoft.access.token");

  /* The refresh token is what the account keeps, so the sign-in outlives
     the token it starts with. */
  g_assert_cmpstr (token->refresh_token, ==, "M.R3_BAY.the-refresh-token");

  /* The moment the token stops being good is counted from the moment the
     chain started, not from whenever a test happens to run. */
  g_assert_cmpint (token->expires_at, ==, now + 3599);

  g_print ("ok - the token endpoint answers a token with its expiry\n");
}

/* Every poll answers that the user has not signed in yet until they have,
   and that is the wait and not a failure. What ends the wait is a
   refusal, and each of those says what it is. */
static void
test_polling (void)
{
  g_autofree char *pending = fixture ("auth-token-pending.json");
  g_autofree char *slow_down = fixture ("auth-token-slow-down.json");
  g_autofree char *declined = fixture ("auth-token-declined.json");
  g_autofree char *expired = fixture ("auth-token-expired.json");
  g_autoptr (GError) error = NULL;
  gboolean slow = TRUE;

  /* The user is in the browser: the answer is that they have not signed
     in yet, and there is no error in it. */
  g_assert_false (nuvashalauncher_auth_polling_error (pending, -1, &slow, &error));
  g_assert_no_error (error);
  g_assert_false (slow);

  /* A service that says the client is asking too fast is to be asked
     slower, and that is the whole of what it says. */
  g_assert_false (nuvashalauncher_auth_polling_error (slow_down, -1, &slow, &error));
  g_assert_no_error (error);
  g_assert_true (slow);

  g_assert_true (nuvashalauncher_auth_polling_error (declined, -1, &slow, &error));
  g_assert_error (error, NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_DECLINED);
  g_assert_nonnull (strstr (error->message, "declined"));
  g_clear_error (&error);

  /* A code that ran out ends it too, and says to ask for a new one. */
  g_assert_true (nuvashalauncher_auth_polling_error (expired, -1, &slow, &error));
  g_assert_error (error, NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_EXPIRED);
  g_assert_nonnull (strstr (error->message, "ran out"));
  g_clear_error (&error);

  /* A refusal nobody can explain is still a refusal, and not a document
     that was never one. */
  {
    g_autofree char *unknown = g_strdup ("{\"error\":\"something_new\"}");

    g_assert_true (nuvashalauncher_auth_polling_error (unknown, -1, &slow, &error));
    g_assert_error (error, NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_SERVICE);
    g_assert_nonnull (strstr (error->message, "something_new"));
    g_clear_error (&error);
  }

  g_print ("ok - every poll of the token endpoint is read for what it is\n");
}

/* ---------------------------------------------------------- *
 * Xbox Live and XSTS
 * ---------------------------------------------------------- */

static void
test_xbox_token (void)
{
  g_autofree char *user = fixture ("auth-xbl-user.json");
  g_autofree char *xsts = fixture ("auth-xsts-ok.json");
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherXboxToken) from_user = NULL;
  g_autoptr (NuvashaLauncherXboxToken) from_xsts = NULL;
  g_autofree char *identity = NULL;

  from_user = nuvashalauncher_auth_xbox_token_from_json (user, &error);
  g_assert_no_error (error);
  g_assert_nonnull (from_user);
  g_assert_cmpstr (from_user->token, ==,
                   "eyJ0eXAiOiJKV1QiLCJhbGciOiJIUzI1NiJ9.xbl.user.token");
  g_assert_cmpstr (from_user->user_hash, ==,
                   "8535f6e5f7c14b9dbd6d1c48a4c1b8a3");

  from_xsts = nuvashalauncher_auth_xbox_token_from_json (xsts, &error);
  g_assert_no_error (error);
  g_assert_nonnull (from_xsts);
  g_assert_cmpstr (from_xsts->token, ==,
                   "eyJ0eXAiOiJKV1QiLCJhbGciOiJIUzI1NiJ9.xsts.token");
  g_assert_cmpstr (from_xsts->user_hash, ==, from_user->user_hash);

  /* What the services are given is the hash and the token in the form
     they document. */
  identity = nuvashalauncher_auth_identity_token (from_xsts->user_hash, from_xsts->token);
  g_assert_cmpstr (identity, ==,
                   "XBL3.0 x=8535f6e5f7c14b9dbd6d1c48a4c1b8a3;"
                   "eyJ0eXAiOiJKV1QiLCJhbGciOiJIUzI1NiJ9.xsts.token");

  g_print ("ok - Xbox Live and XSTS answer a token and the user it is for\n");
}

static void
test_xsts_refusals (void)
{
  g_autofree char *no_profile = fixture ("auth-xsts-no-xbox-profile.json");
  g_autofree char *child = fixture ("auth-xsts-child-account.json");
  g_autofree char *country = fixture ("auth-xsts-country.json");
  g_autofree char *unknown =
    g_strdup ("{\"XErr\":2148916222,\"Message\":\"South Korea\"}");
  g_autoptr (GError) error = NULL;

  /* A Microsoft account that has never been an Xbox one: what a user can
     do about it is sign in to xbox.com once. */
  g_assert_null (nuvashalauncher_auth_xbox_token_from_json (no_profile, &error));
  g_assert_error (error, NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_XBOX_PROFILE);
  g_assert_nonnull (strstr (error->message, "xbox.com"));
  g_assert_nonnull (strstr (error->message, "2148916233"));
  g_clear_error (&error);

  /* A child account has to be added to a family before it can play. */
  g_assert_null (nuvashalauncher_auth_xbox_token_from_json (child, &error));
  g_assert_error (error, NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_XBOX_FAMILY);
  g_assert_nonnull (strstr (error->message, "family"));
  g_assert_nonnull (strstr (error->message, "2148916238"));
  g_clear_error (&error);

  /* An account from a country the services do not serve says so. */
  g_assert_null (nuvashalauncher_auth_xbox_token_from_json (country, &error));
  g_assert_error (error, NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_XBOX_COUNTRY);
  g_assert_nonnull (strstr (error->message, "country"));
  g_clear_error (&error);

  /* A number Nuvasha Launcher does not know is still said as a number, with what the
     service said about it: a launcher must not invent a reason. */
  g_assert_null (nuvashalauncher_auth_xbox_token_from_json (unknown, &error));
  g_assert_error (error, NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_XBOX_AGE);
  g_assert_nonnull (strstr (error->message, "2148916222"));
  g_assert_nonnull (strstr (error->message, "South Korea"));
  g_clear_error (&error);

  /* A document with no token and no number is a service that could not be
     read, which is not a refusal with a reason in it. */
  {
    g_autofree char *nothing = g_strdup ("{\"Token\":\"\"}");

    g_assert_null (nuvashalauncher_auth_xbox_token_from_json (nothing, &error));
    g_assert_error (error, NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_XBOX);
    g_clear_error (&error);
  }

  g_print ("ok - a refusal of XSTS is said in words and not in numbers\n");
}

/* ---------------------------------------------------------- *
 * The Minecraft services
 * ---------------------------------------------------------- */

static void
test_minecraft_token (void)
{
  g_autofree char *json = fixture ("auth-minecraft-token.json");
  g_autofree char *refused = fixture ("auth-minecraft-app-not-registered.json");
  const gint64 now = 1800000000;
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherOAuthToken) token = NULL;

  token = nuvashalauncher_auth_minecraft_token_from_json (json, -1, now, &error);
  g_assert_no_error (error);
  g_assert_nonnull (token);
  g_assert_cmpstr (token->access_token, ==,
                   "eyJhbGciOiJIUzI1NiJ9.minecraft.services.token");
  g_assert_cmpint (token->expires_at, ==, now + 86400);

  /* The services have no refresh token of their own: what the account
     keeps is the one Microsoft gave. */
  g_assert_null (token->refresh_token);

  /* "Invalid app registration" is what the services answer an Azure
     application that is not registered for Minecraft with, and it comes
     through in their own words rather than as a status code. */
  g_assert_null (nuvashalauncher_auth_minecraft_token_from_json (refused, -1, now, &error));
  g_assert_error (error, NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_XBOX);
  g_assert_nonnull (strstr (error->message, "Invalid app registration"));
  g_clear_error (&error);

  g_print ("ok - the services answer the token the game is run with\n");
}

/* What the account owns is asked before the profile is: an account that
   does not own the game cannot play it, and that is worth saying rather
   than showing a sign-in that appeared to work. */
static void
test_entitlements (void)
{
  g_autofree char *owned = fixture ("auth-entitlements-owned.json");
  g_autofree char *not_owned = fixture ("auth-entitlements-not-owned.json");
  g_autofree char *refused = fixture ("auth-entitlements-error.json");
  g_autoptr (GError) error = NULL;

  /* Owning it, under the name the store gives it now or the names it gave
     it before, is what a launch is allowed to start. */
  g_assert_true (nuvashalauncher_auth_owns_minecraft_from_json (owned, -1, &error));
  g_assert_no_error (error);

  /* Current Minecraft services responses use entitlements/name rather
   * than the older items/entitlementName shape. */
  {
    const char *current =
      "{\"entitlements\":[{\"name\":\"product_minecraft\"}]}";

    g_assert_true (nuvashalauncher_auth_owns_minecraft_from_json (current, -1, &error));
    g_assert_no_error (error);
  }

  /* Owning something else is not owning the game: an account of a family
     that only bought the game says what is missing. */
  g_assert_false (nuvashalauncher_auth_owns_minecraft_from_json (not_owned, -1, &error));
  g_assert_error (error, NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_NO_GAME);
  g_assert_nonnull (strstr (error->message, "Minecraft: Java"));
  g_clear_error (&error);

  /* A document with no list in it is a refusal rather than a list of
     nothing, and the two say different things. */
  g_assert_false (nuvashalauncher_auth_owns_minecraft_from_json (refused, -1, &error));
  g_assert_error (error, NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_XBOX);
  g_assert_nonnull (strstr (error->message, "The user token is invalid"));
  g_clear_error (&error);

  /* A list of nothing at all is still not owning it. */
  {
    g_autofree char *empty = g_strdup ("{\"items\":[]}");

    g_assert_false (nuvashalauncher_auth_owns_minecraft_from_json (empty, -1, &error));
    g_assert_error (error, NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_NO_GAME);
    g_clear_error (&error);
  }

  g_print ("ok - what the account owns says whether a launch can happen\n");
}

static void
test_profile (void)
{
  g_autofree char *json = fixture ("auth-profile.json");
  g_autofree char *bare = fixture ("auth-profile-no-skin.json");
  g_autofree char *not_found = fixture ("auth-profile-not-found.json");
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherMinecraftProfile) profile = NULL;
  g_autofree char *uuid = NULL;

  profile = nuvashalauncher_auth_profile_from_json (json, -1, &error);
  g_assert_no_error (error);
  g_assert_nonnull (profile);
  g_assert_cmpstr (profile->id, ==, "069a79f444e94726a5befca90e38aaf5");
  g_assert_cmpstr (profile->name, ==, "Notch");

  /* The skin that is worn is the one to show for the account. */
  g_assert_cmpstr (profile->avatar_url, ==,
                   "https://textures.minecraft.net/texture/"
                   "0f0d5a2b1c4d6e8f0a2b4c6d8e0f1a3b5c7d9e0f2a4b6c8");

  /* The game is given the id dashed, which is the form every account
     carries and the one the offline UUID is in as well. */
  uuid = nuvashalauncher_auth_profile_uuid (profile->id);
  g_assert_cmpstr (uuid, ==, "069a79f4-44e9-4726-a5be-fca90e38aaf5");

  /* An id that is already dashed is taken as it is, in lower case. */
  {
    g_autofree char *dashed = nuvashalauncher_auth_profile_uuid ("069A79F4-44E9-4726-A5BE-FCA90E38AAF5");

    g_assert_cmpstr (dashed, ==, "069a79f4-44e9-4726-a5be-fca90e38aaf5");
  }

  /* An id that is not a uuid is not one, and Nuvasha Launcher does not turn it into
     one by guessing. */
  g_assert_null (nuvashalauncher_auth_profile_uuid ("not-a-uuid"));
  g_assert_null (nuvashalauncher_auth_profile_uuid ("069a79f444e94726a5befca90e38aaf"));

  /* An account that owns the game and has never played it has no profile
     yet, which is not the same as not owning it. */
  g_assert_null (nuvashalauncher_auth_profile_from_json (not_found, -1, &error));
  g_assert_error (error, NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_NO_PROFILE);
  g_assert_nonnull (strstr (error->message, "never played"));
  g_clear_error (&error);

  /* A profile without a skin is a profile: it simply has no avatar. */
  {
    g_autoptr (NuvashaLauncherMinecraftProfile) none =
      nuvashalauncher_auth_profile_from_json (bare, -1, &error);

    g_assert_no_error (error);
    g_assert_nonnull (none);
    g_assert_cmpstr (none->name, ==, "Notch");
    g_assert_null (none->avatar_url);
  }

  g_print ("ok - the profile says who the player is and what they wear\n");
}

/* Exercise the real token-step transition, rather than only its JSON parser.
 * An expired device code must complete the asynchronous sign-in with a
 * declined error and release the request state; it must not leave a polling
 * source behind. */
static void
test_expired_token_completes_sign_in (void)
{
  /* expires_in = 0 places deadline at now, so a pending/expired poll finishes
   * immediately without arming a retry timer. */
  run_auth_error_step (NUVASHALAUNCHER_MICROSOFT_TOKEN_URL, 400,
                       "auth-token-expired.json", NULL, 0,
                       NUVASHALAUNCHER_AUTH_ERROR_EXPIRED, "code ran out");

  g_print ("ok - an expired token response completes sign-in as expired\n");
}

static void
test_cancel_pending_poll (void)
{
  AuthTransportOverride override = {
    .target_url_prefix = NUVASHALAUNCHER_MICROSOFT_TOKEN_URL,
    .status = 400,
    .fixture_name = "auth-token-pending.json",
  };
  NuvashaLauncherAuthOptions options = {
    .transport = auth_fixture_transport,
    .transport_data = &override,
  };
  NuvashaLauncherDeviceCode code = {
    .device_code = (char *) "device-code-for-test",
    .interval = 60,
    .expires_in = 600,
  };
  g_autoptr (GMainLoop) loop = g_main_loop_new (NULL, FALSE);
  AuthWait wait = { .loop = loop };

  wait.scope = nuvashalauncher_auth_sign_in_async_with_options (
    &code, &options, auth_error_finished, &wait);
  nuvashalauncher_task_scope_cancel (wait.scope);
  while (wait.scope != NULL && g_main_context_iteration (NULL, FALSE))
    ;

  g_assert_null (wait.scope);
  g_assert_error (wait.error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
  g_clear_error (&wait.error);
}

static void
test_empty_error_response_completes_sign_in (void)
{
  run_auth_error_step (NUVASHALAUNCHER_MICROSOFT_TOKEN_URL, 500,
                       NULL, "", 600,
                       NUVASHALAUNCHER_AUTH_ERROR_PARSE, NULL);

  g_print ("ok - an empty error response body completes sign-in safely\n");
}

static void
test_service_state_refusals_complete_sign_in (void)
{
  /* Every refusal is driven end-to-end through the public sign-in entry point
   * and transport seam so each state finishes the same request once. */
  run_auth_error_step (NUVASHALAUNCHER_XBOX_XSTS_URL, 401,
                       "auth-xsts-child-account.json", NULL, 600,
                       NUVASHALAUNCHER_AUTH_ERROR_XBOX_FAMILY, "child account");
  run_auth_error_step (NUVASHALAUNCHER_MINECRAFT_SERVICES_URL "/launcher/login", 403,
                       "auth-minecraft-app-not-registered.json", NULL, 600,
                       NUVASHALAUNCHER_AUTH_ERROR_XBOX, "Invalid app registration");
  run_auth_error_step (NUVASHALAUNCHER_MINECRAFT_SERVICES_URL "/entitlements/license?requestId=", 200,
                       "auth-entitlements-not-owned.json", NULL, 600,
                       NUVASHALAUNCHER_AUTH_ERROR_NO_GAME, "Minecraft: Java");
  run_auth_error_step (NUVASHALAUNCHER_MINECRAFT_SERVICES_URL "/minecraft/profile", 404,
                       "auth-profile-not-found.json", NULL, 600,
                       NUVASHALAUNCHER_AUTH_ERROR_NO_PROFILE, "never played");

  g_print ("ok - service refusals complete each authentication state\n");
}

static void
test_successful_sign_in_refresh_and_persistence (void)
{
  NuvashaLauncherDeviceCode code = { 0 };
  AuthSuccessWait wait = { 0 };
  g_autoptr (NuvashaLauncherAccount) account = NULL;
  g_autoptr (NuvashaLauncherAccounts) accounts = NULL;
  g_autoptr (NuvashaLauncherAccounts) reopened = NULL;
  g_autoptr (GError) error = NULL;

  NuvashaLauncherAuthOptions options = {
    .transport = auth_fixture_transport,
  };

  code.device_code = (char *) "device-code-for-test";
  code.interval = 1;
  code.expires_in = 600;
  wait.loop = g_main_loop_new (NULL, FALSE);

  wait.scope = nuvashalauncher_auth_sign_in_async_with_options (&code, &options,
                                                                auth_success_finished,
                                                                &wait);
  g_main_loop_run (wait.loop);
  g_assert_null (wait.scope);
  g_assert_no_error (wait.error);
  g_assert_nonnull (wait.account);
  account = g_steal_pointer (&wait.account);
  g_assert_cmpint (account->type, ==, NUVASHALAUNCHER_ACCOUNT_MICROSOFT);
  g_assert_cmpstr (account->name, ==, "Notch");
  g_assert_cmpstr (account->uuid, ==, "069a79f4-44e9-4726-a5be-fca90e38aaf5");
  g_assert_cmpstr (account->access_token, ==,
                   "eyJhbGciOiJIUzI1NiJ9.minecraft.services.token");
  g_assert_cmpstr (account->refresh_token, ==, "M.R3_BAY.the-refresh-token");

  /* The refresh path starts with the stored Microsoft refresh token and the
   * same production service chain replaces the access token/profile state. */
  wait.refresh = TRUE;
  wait.scope = nuvashalauncher_auth_refresh_async_with_options (account, &options,
                                                                auth_success_finished,
                                                                &wait);
  g_main_loop_run (wait.loop);
  g_assert_null (wait.scope);
  g_assert_no_error (wait.error);
  g_assert_nonnull (wait.account);
  g_assert_cmpstr (wait.account->refresh_token, ==, account->refresh_token);
  g_assert_cmpstr (wait.account->uuid, ==, account->uuid);
  g_clear_pointer (&wait.account, nuvashalauncher_account_free);

  accounts = nuvashalauncher_accounts_new ();
  nuvashalauncher_accounts_load_sync (accounts, NULL);
  g_assert_true (nuvashalauncher_accounts_add (accounts, account, &error));
  g_assert_no_error (error);
  nuvashalauncher_accounts_flush_sync (accounts, NULL);
  reopened = nuvashalauncher_accounts_new ();
  nuvashalauncher_accounts_load_sync (reopened, NULL);
  g_assert_cmpuint (nuvashalauncher_accounts_count (reopened), ==, 1);
  g_assert_cmpstr (nuvashalauncher_accounts_get_active (reopened)->access_token, ==,
                   account->access_token);
  g_assert_cmpstr (nuvashalauncher_accounts_get_active (reopened)->refresh_token, ==,
                   account->refresh_token);

  g_clear_error (&wait.error);
  g_main_loop_unref (wait.loop);
  g_assert_true (nuvashalauncher_accounts_remove (
    accounts, account->id, &error));
  g_assert_no_error (error);

  g_print ("ok - successful sign-in, refresh and persistence preserve identity\n");
}

/* ---------------------------------------------------------- *
 * The client id
 * ---------------------------------------------------------- */

static void
test_the_endpoints_are_the_documented_ones (void)
{
  g_assert_cmpstr (NUVASHALAUNCHER_MICROSOFT_TENANT, ==, "consumers");
  g_assert_cmpstr (NUVASHALAUNCHER_MICROSOFT_SCOPE, ==, "XboxLive.signin offline_access");
  g_assert_cmpstr (NUVASHALAUNCHER_MINECRAFT_RELYING_PARTY, ==,
                   "rp://api.minecraftservices.com/");
  g_assert_cmpstr (NUVASHALAUNCHER_XBOX_CONTRACT_VERSION, ==, "1");

  g_assert_cmpstr (NUVASHALAUNCHER_MICROSOFT_DEVICE_CODE_URL, ==,
                   "https://login.microsoftonline.com/consumers/oauth2/v2.0/"
                   "devicecode");
  g_assert_cmpstr (NUVASHALAUNCHER_MICROSOFT_TOKEN_URL, ==,
                   "https://login.microsoftonline.com/consumers/oauth2/v2.0/"
                   "token");
  g_assert_cmpstr (NUVASHALAUNCHER_XBOX_USER_URL, ==,
                   "https://user.auth.xboxlive.com/user/authenticate");
  g_assert_cmpstr (NUVASHALAUNCHER_XBOX_XSTS_URL, ==,
                   "https://xsts.auth.xboxlive.com/xsts/authorize");

  /* The token is never a password and never a secret of the build: what
     is configured is the application id, which Microsoft publishes for
     every application it has. */
  g_assert_cmpuint (strlen (NUVASHALAUNCHER_MICROSOFT_CLIENT_ID), >, 0);

  g_print ("ok - the chain asks the addresses the services document\n");
}

static void
device_code_error_finished (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                            gpointer user_data)
{
  AuthWait *wait = user_data;

  g_assert_null (nuvashalauncher_auth_device_code_finish (result, &wait->error));
  nuvashalauncher_task_scope_unref (wait->scope);
  wait->scope = NULL;
  g_main_loop_quit (wait->loop);
}

static void
test_no_client_id_error_diagnostic (void)
{
  NuvashaLauncherAuthOptions options = {
    .client_id = "",
  };
  AuthWait wait = { 0 };

  wait.loop = g_main_loop_new (NULL, FALSE);
  wait.scope = nuvashalauncher_auth_device_code_async_with_options (&options,
                                                                    device_code_error_finished,
                                                                    &wait);
  g_main_loop_run (wait.loop);

  g_assert_null (wait.scope);
  g_assert_nonnull (wait.error);
  g_assert_error (wait.error, NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_NO_CLIENT_ID);
  g_assert_nonnull (strstr (wait.error->message, "signing in is not set up"));
  g_clear_error (&wait.error);
  g_main_loop_unref (wait.loop);
}

int
main (void)
{
  g_setenv ("NUVASHALAUNCHER_TEST_SECRET_STORE", "1", TRUE);
  g_print ("# Microsoft sign-in tests\n");

  test_device_code ();
  test_device_code_errors ();
  test_polling ();
  test_token ();
  test_token_expiry_limits ();
  test_xbox_token ();
  test_xsts_refusals ();
  test_minecraft_token ();
  test_entitlements ();
  test_profile ();
  test_expired_token_completes_sign_in ();
  test_cancel_pending_poll ();
  test_empty_error_response_completes_sign_in ();
  test_service_state_refusals_complete_sign_in ();
  test_successful_sign_in_refresh_and_persistence ();
  test_the_endpoints_are_the_documented_ones ();
  test_no_client_id_error_diagnostic ();

  return EXIT_SUCCESS;
}
