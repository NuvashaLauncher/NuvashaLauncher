/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#pragma once

#include <libsoup/soup.h>
#include <string.h>

/* Test paths start with '/', so the caller-owned base URL omits it. */
static inline SoupServer *
test_http_server_start (SoupServerCallback handler, gpointer data, char **base)
{
  g_autoptr (GError) error = NULL;
  SoupServer *server = soup_server_new ("server-header", "nuvashalauncher-test", NULL);
  if (!soup_server_listen_local (server, 0, 0, &error))
    g_error ("the test server cannot listen: %s", error->message);

  soup_server_add_handler (server, "/", handler, data, NULL);
  GSList *uris = soup_server_get_uris (server);
  if (uris == NULL)
    g_error ("the test server has no address");

  *base = g_uri_to_string (uris->data);
  g_slist_free_full (uris, (GDestroyNotify) g_uri_unref);
  if (g_str_has_suffix (*base, "/"))
    (*base)[strlen (*base) - 1] = '\0';
  return server;
}
