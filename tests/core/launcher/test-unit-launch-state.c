/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "launcher/launcher.h"

#include <glib.h>

static void
test_launch_state_names (void)
{
  g_assert_cmpstr (nuvashalauncher_launch_state_to_string (NUVASHALAUNCHER_LAUNCH_PREPARING), ==,
                   "Preparing");
  g_assert_cmpstr (nuvashalauncher_launch_state_to_string (NUVASHALAUNCHER_LAUNCH_DOWNLOADING), ==,
                   "Downloading");
  g_assert_cmpstr (nuvashalauncher_launch_state_to_string (NUVASHALAUNCHER_LAUNCH_LAUNCHING), ==,
                   "Launching");
  g_assert_cmpstr (nuvashalauncher_launch_state_to_string (NUVASHALAUNCHER_LAUNCH_RUNNING), ==,
                   "Running");
  g_assert_cmpstr (nuvashalauncher_launch_state_to_string (NUVASHALAUNCHER_LAUNCH_STOPPING), ==,
                   "Stopping");
  g_assert_cmpstr (nuvashalauncher_launch_state_to_string (NUVASHALAUNCHER_LAUNCH_STOPPED), ==,
                   "Stopped");
  g_assert_cmpstr (nuvashalauncher_launch_state_to_string (NUVASHALAUNCHER_LAUNCH_CRASHED), ==,
                   "Crashed");
  g_assert_cmpstr (nuvashalauncher_launch_state_to_string (NUVASHALAUNCHER_LAUNCH_FAILED), ==,
                   "Failed");
  g_assert_cmpstr (nuvashalauncher_launch_state_to_string (NUVASHALAUNCHER_LAUNCH_NEEDS_SIGN_IN), ==,
                   "Needs sign-in");
}

static void
test_launch_state_busy (void)
{
  g_assert_true (nuvashalauncher_launch_state_is_busy (NUVASHALAUNCHER_LAUNCH_PREPARING));
  g_assert_true (nuvashalauncher_launch_state_is_busy (NUVASHALAUNCHER_LAUNCH_DOWNLOADING));
  g_assert_true (nuvashalauncher_launch_state_is_busy (NUVASHALAUNCHER_LAUNCH_LAUNCHING));
  g_assert_true (nuvashalauncher_launch_state_is_busy (NUVASHALAUNCHER_LAUNCH_RUNNING));
  g_assert_true (nuvashalauncher_launch_state_is_busy (NUVASHALAUNCHER_LAUNCH_STOPPING));
  g_assert_false (nuvashalauncher_launch_state_is_busy (NUVASHALAUNCHER_LAUNCH_STOPPED));
  g_assert_false (nuvashalauncher_launch_state_is_busy (NUVASHALAUNCHER_LAUNCH_CRASHED));
  g_assert_false (nuvashalauncher_launch_state_is_busy (NUVASHALAUNCHER_LAUNCH_FAILED));
  g_assert_false (nuvashalauncher_launch_state_is_busy (NUVASHALAUNCHER_LAUNCH_NEEDS_SIGN_IN));
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/unit/launch-state/names", test_launch_state_names);
  g_test_add_func ("/unit/launch-state/busy", test_launch_state_busy);
  return g_test_run ();
}
