/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_MINECRAFT_SERVICES_H
#define NUVASHALAUNCHER_MINECRAFT_SERVICES_H

#include <libsoup/soup.h>
#include "util/task.h"

G_BEGIN_DECLS

#define NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR (nuvashalauncher_minecraft_services_error_quark ())

typedef enum {
  NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR_NETWORK,
  NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR_HTTP,
  NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR_RESPONSE,
  NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR_RATE_LIMITED
} NuvashaLauncherMinecraftServicesError;

GQuark nuvashalauncher_minecraft_services_error_quark (void);

SoupSession *nuvashalauncher_minecraft_services_session (void);
SoupMessage *nuvashalauncher_minecraft_services_message (const char *method,
                                                 const char *path,
                                                 const char *access_token);

/* Returns the server delay in seconds, honoring Retry-After when present. */
guint nuvashalauncher_minecraft_services_retry_delay (SoupMessage *message,
                                              guint attempt);

GError *nuvashalauncher_minecraft_services_response_error (SoupMessage *message,
                                                   GBytes *body);

GBytes *nuvashalauncher_minecraft_services_skin_multipart (GBytes *skin,
                                                   const char *variant,
                                                   char **content_type);

NuvashaLauncherTaskScope *nuvashalauncher_minecraft_services_send_async (SoupMessage *message,
                                                         GCancellable *cancellable,
                                                         GAsyncReadyCallback callback,
                                                         gpointer user_data);
GBytes *nuvashalauncher_minecraft_services_send_finish (GAsyncResult *result,
                                                        GError      **error);

/* FALSE for invalid URLs. Otherwise consume the result with send_finish(). */
gboolean nuvashalauncher_minecraft_services_load_texture (const char *url, gboolean retry,
                                                        GCancellable *cancellable,
                                                        GAsyncReadyCallback callback, gpointer user_data);

G_END_DECLS

#endif /* NUVASHALAUNCHER_MINECRAFT_SERVICES_H */
