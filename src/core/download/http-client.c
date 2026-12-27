/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Shared HTTP client configuration for libsoup 3 sessions. */
#include "config.h"
#include "http-client.h"
#include <errno.h>

#define DEFAULT_HTTP_TIMEOUT_SECONDS 30u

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
  guint effective_timeout = timeout_seconds > 0 ? timeout_seconds : DEFAULT_HTTP_TIMEOUT_SECONDS;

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

gint64
nuvashalauncher_http_parse_retry_after_ms (SoupMessage *message)
{
  SoupMessageHeaders *headers;
  const char *value;
  char *end = NULL;
  guint64 seconds;
  g_autoptr (GDateTime) deadline = NULL;
  g_autoptr (GDateTime) now = NULL;
  GTimeSpan diff_usec;

  if (message == NULL)
    return -1;

  headers = soup_message_get_response_headers (message);
  if (headers == NULL)
    return -1;

  value = soup_message_headers_get_one (headers, "Retry-After");
  if (value == NULL || *value == '\0')
    value = soup_message_headers_get_one (headers, "X-Ratelimit-Reset");

  if (value == NULL || *value == '\0')
    return -1;

  errno = 0;
  seconds = g_ascii_strtoull (value, &end, 10);
  if (errno == 0 && end != value && *end == '\0')
    {
      guint64 capped = MIN (seconds, (guint64) (G_MAXINT64 / 1000));
      return (gint64) (capped * 1000);
    }

  deadline = soup_date_time_new_from_http_string (value);
  if (deadline == NULL)
    return -1;

  now = g_date_time_new_now_utc ();
  diff_usec = g_date_time_difference (deadline, now);
  return diff_usec > 0 ? (gint64) (diff_usec / 1000) : 0;
}
