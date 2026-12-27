/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_AUTH_MICROSOFT_PRIVATE_H
#define NUVASHALAUNCHER_AUTH_MICROSOFT_PRIVATE_H

#include "auth-microsoft.h"
#include "util/task.h"

#include <libsoup/soup.h>

#define DEVICE_POLL_DEFAULT_SECONDS 5

typedef enum {
  STEP_DEVICE_CODE,
  STEP_TOKEN,
  STEP_XBL,
  STEP_XSTS,
  STEP_MINECRAFT,
  STEP_ENTITLEMENTS,
  STEP_PROFILE
} AuthStep;

typedef struct _AuthRequest {
  GTask *task;
  SoupMessage *message;
  guint poll_source;
  guint poll_cancel_source;
  NuvashaLauncherTaskScope *scope;
  AuthStep step;
  gint status;
  char *body;
  GInputStream *response_stream;
  GByteArray *response_bytes;
  char *device_code;
  char *refresh_token;
  guint interval;
  gint64 deadline;
  gint64 now;
  char *microsoft_refresh_token;
  char *xbl_token;
  char *xbl_user_hash;
  char *xsts_token;
  char *mc_access_token;
  gint64 mc_expires_at;
  NuvashaLauncherAuthTransportFunc transport;
  gpointer transport_data;
  char *client_id;
  SoupSession *session;
} AuthRequest;

/* auth-microsoft.c */
void auth_request_fail (AuthRequest *self, GError *error);
void auth_request_succeed (AuthRequest *self, gpointer value, GDestroyNotify destroy);
GError *auth_request_refusal (const char *body, gint status,
                              NuvashaLauncherAuthError code,
                              const char *fallback);
void auth_request_send (AuthRequest *self, const char *url, const char *method,
                        const char *body, const char *content_type,
                        const char **headers, AuthStep step);

/* auth-microsoft-xbox.c */
void auth_xbox_ask_xbl (AuthRequest *self, const char *access_token);
void auth_xbox_xbl_answered (AuthRequest *self);
void auth_xbox_xsts_answered (AuthRequest *self);
void auth_xbox_minecraft_answered (AuthRequest *self);
void auth_xbox_entitlements_answered (AuthRequest *self);
void auth_xbox_profile_answered (AuthRequest *self);

#endif /* NUVASHALAUNCHER_AUTH_MICROSOFT_PRIVATE_H */
