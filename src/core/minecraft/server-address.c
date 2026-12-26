/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "server-address.h"

#include <stdlib.h>
#include <string.h>

gboolean
nuvashalauncher_server_parse_address (const char *address,
                      char **out_host,
                      guint16 *out_port,
                      gboolean *out_explicit_port)
{
  g_autofree char *trimmed = NULL;
  const char *colon;

  *out_host = NULL;
  *out_port = SLP_DEFAULT_PORT;
  *out_explicit_port = FALSE;

  if (address == NULL)
    return FALSE;

  trimmed = g_strstrip (g_strdup (address));
  if (*trimmed == '\0')
    return FALSE;

  if (trimmed[0] == '[')
    {
      const char *close = strchr (trimmed, ']');
      if (close == NULL || close == trimmed + 1)
        return FALSE;
      if (close[1] == ':')
        {
          char *end = NULL;
          unsigned long p;

          if (close[2] == '\0')
            return FALSE;
          p = strtoul (close + 2, &end, 10);
          if (end == close + 2 || *end != '\0' || p == 0 || p > 65535)
            return FALSE;
          *out_port = (guint16) p;
          *out_explicit_port = TRUE;
        }
      else if (close[1] != '\0')
        {
          return FALSE;
        }
      *out_host = g_strndup (trimmed + 1, (gsize) (close - (trimmed + 1)));
      return TRUE;
    }

  colon = strrchr (trimmed, ':');
  if (colon != NULL && strchr (trimmed, ':') == colon)
    {
      char *end = NULL;
      unsigned long p = strtoul (colon + 1, &end, 10);
      if (colon == trimmed || end == colon + 1 || *end != '\0' || p == 0 || p > 65535)
        return FALSE;
      *out_host = g_strndup (trimmed, (gsize) (colon - trimmed));
      *out_port = (guint16) p;
      *out_explicit_port = TRUE;
      return TRUE;
    }

  *out_host = g_strdup (trimmed);
  return TRUE;
}

char *
nuvashalauncher_server_resolve_host (const char *host,
                                   guint16 port,
                                   gboolean explicit_port,
                                   GCancellable *cancellable,
                                   guint16 *out_port)
{
  char *connect_host;
  guint16 connect_port;

  connect_host = g_strdup (host);
  connect_port = port;

  /* Resolve Minecraft SRV record when no explicit port was supplied and host is not an IP literal. */
  if (!explicit_port && !g_hostname_is_ip_address (host))
    {
      g_autoptr (GResolver) resolver = g_resolver_get_default ();
      GList *targets = g_resolver_lookup_service (resolver, "minecraft", "tcp",
                                                  host, cancellable, NULL);
      if (targets != NULL)
        {
          targets = g_srv_target_list_sort (targets);
          GSrvTarget *srv = targets->data;
          const char *srv_host = g_srv_target_get_hostname (srv);
          guint16 srv_port = g_srv_target_get_port (srv);
          if (srv_host != NULL && *srv_host != '\0' &&
              !g_str_equal (srv_host, ".") && srv_port > 0)
            {
              g_free (connect_host);
              connect_host = g_strdup (srv_host);
              connect_port = srv_port;
            }
          g_resolver_free_targets (targets);
        }
    }

  *out_port = connect_port;
  return connect_host;
}
