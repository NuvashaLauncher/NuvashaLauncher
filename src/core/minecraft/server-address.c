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
  *out_host = NULL;
  *out_port = SLP_DEFAULT_PORT;
  *out_explicit_port = FALSE;

  if (address == NULL)
    return FALSE;

  g_autofree char *trimmed = g_strstrip (g_strdup (address));
  if (*trimmed == '\0')
    return FALSE;

  const char *host = trimmed;
  const char *end = trimmed + strlen (trimmed);
  const char *port = NULL;
  if (*host == '[')
    {
      host++;
      end = strchr (host, ']');
      if (end == NULL || end == host)
        return FALSE;
      if (end[1] == ':')
        port = end + 2;
      else if (end[1] != '\0')
        return FALSE;
    }
  else
    {
      /* Multiple colons indicate an unbracketed IPv6 address without a port. */
      const char *colon = strchr (host, ':');
      if (colon != NULL && strchr (colon + 1, ':') == NULL)
        {
          if (colon == host)
            return FALSE;
          end = colon;
          port = colon + 1;
        }
    }

  if (port != NULL)
    {
      char *tail = NULL;
      unsigned long value = strtoul (port, &tail, 10);
      if (tail == port || *tail != '\0' || value == 0 || value > G_MAXUINT16)
        return FALSE;
      *out_port = (guint16) value;
      *out_explicit_port = TRUE;
    }

  *out_host = g_strndup (host, (gsize) (end - host));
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
