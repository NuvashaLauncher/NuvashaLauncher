/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "download/http-client.h"
#include <string.h>

static void
test_http_session_defaults_and_limits (void)
{
  const char *ua = nuvashalauncher_http_user_agent ();
  g_assert_nonnull (ua);
  g_assert_true (g_str_has_prefix (ua, "NuvashaLauncher/"));

  g_autoptr (SoupSession) s1 = nuvashalauncher_http_session_new (0, 0, 0);
  g_assert_nonnull (s1);
  g_assert_cmpuint (soup_session_get_timeout (s1), ==, 30);
  g_assert_cmpstr (soup_session_get_user_agent (s1), ==, ua);

  g_autoptr (SoupSession) s2 = nuvashalauncher_http_session_new (45, 8, 4);
  g_assert_nonnull (s2);
  g_assert_cmpuint (soup_session_get_timeout (s2), ==, 45);
  g_assert_cmpstr (soup_session_get_user_agent (s2), ==, ua);
  gint max_conns = 0;
  gint max_per_host = 0;
  g_object_get (s2, "max-conns", &max_conns,
                "max-conns-per-host", &max_per_host, NULL);
  g_assert_cmpint (max_conns, ==, 8);
  g_assert_cmpint (max_per_host, ==, 4);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/core/http-client/session-options", test_http_session_defaults_and_limits);
  return g_test_run ();
}
