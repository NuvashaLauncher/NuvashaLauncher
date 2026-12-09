/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "util/json.h"

#include <glib.h>

static void
test_json_int_range (void)
{
  g_autoptr (JsonParser) parser = json_parser_new ();
  JsonNode *root = NULL;

  g_assert_true (json_parser_load_from_data (
    parser, "{\"integer\":7,\"fraction\":2.5,\"huge\":1e300}", -1, NULL));
  root = json_parser_get_root (parser);
  g_assert_cmpint (nuvashalauncher_json_int (root, "integer", -1), ==, 7);
  g_assert_cmpint (nuvashalauncher_json_int (root, "fraction", -1), ==, 2);
  g_assert_cmpint (nuvashalauncher_json_int (root, "huge", 99), ==, 99);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/unit/json/int-range", test_json_int_range);
  return g_test_run ();
}
