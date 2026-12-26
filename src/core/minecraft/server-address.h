/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#pragma once

#include <gio/gio.h>

#define SLP_DEFAULT_PORT 25565

G_BEGIN_DECLS

gboolean nuvashalauncher_server_parse_address (const char *address,
                                               char **out_host,
                                               guint16 *out_port,
                                               gboolean *out_explicit_port);

/* Performs a blocking SRV lookup only for names without an explicit port. */
char *nuvashalauncher_server_resolve_host (const char *host,
                                         guint16 port,
                                         gboolean explicit_port,
                                         GCancellable *cancellable,
                                         guint16 *out_port);

G_END_DECLS
