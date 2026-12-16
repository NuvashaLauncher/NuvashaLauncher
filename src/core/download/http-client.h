/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Shared HTTP client configuration for libsoup 3 sessions. */
#ifndef NUVASHALAUNCHER_HTTP_CLIENT_H
#define NUVASHALAUNCHER_HTTP_CLIENT_H

#include <libsoup/soup.h>

G_BEGIN_DECLS

const char  *nuvashalauncher_http_user_agent  (void);
SoupSession *nuvashalauncher_http_session_new (guint timeout_seconds,
                                               gint  max_conns,
                                               gint  max_conns_per_host);
gint64       nuvashalauncher_http_parse_retry_after_ms (SoupMessage *message);

G_END_DECLS

#endif /* NUVASHALAUNCHER_HTTP_CLIENT_H */
