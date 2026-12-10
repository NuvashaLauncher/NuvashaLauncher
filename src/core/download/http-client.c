/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Shared HTTP client configuration for libsoup 3 sessions. */
#include "http-client.h"

#ifndef NUVASHALAUNCHER_VERSION
#define NUVASHALAUNCHER_VERSION "dev"
#endif

const char *
nuvashalauncher_http_user_agent (void)
{
  return "NuvashaLauncher/" NUVASHALAUNCHER_VERSION
         " (https://github.com/nuvashalauncher/nuvashalauncher)";
}

SoupSession *
nuvashalauncher_http_session_new (guint timeout_seconds,
                                  gint  max_conns,
                                  gint  max_conns_per_host)
{
  guint effective_timeout = timeout_seconds > 0 ? timeout_seconds : 30u;

  if (max_conns > 0)
    {
      gint per_host = max_conns_per_host > 0 ? max_conns_per_host : max_conns;
      return soup_session_new_with_options (
        "user-agent", nuvashalauncher_http_user_agent (),
        "timeout", effective_timeout,
        "max-conns", max_conns,
        "max-conns-per-host", per_host,
        NULL);
    }

  return soup_session_new_with_options (
    "user-agent", nuvashalauncher_http_user_agent (),
    "timeout", effective_timeout,
    NULL);
}
