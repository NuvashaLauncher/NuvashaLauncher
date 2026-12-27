/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#pragma once

#include "minecraft/minecraft-versions.h"

#ifndef NUVASHALAUNCHER_TEST_FIXTURES
#define NUVASHALAUNCHER_TEST_FIXTURES "tests/fixtures"
#endif

static inline char *
fixture_text (const char *name)
{
  g_autofree char *path = g_build_filename (NUVASHALAUNCHER_TEST_FIXTURES, "minecraft", name, NULL);
  g_autoptr (GError) error = NULL;
  char *contents = NULL;

  if (!g_file_get_contents (path, &contents, NULL, &error))
    g_error ("the fixture \"%s\" cannot be read: %s", name, error->message);

  return contents;
}

static inline NuvashaLauncherVersionDescription *
version_from_json (const char *json)
{
  g_autoptr (GError) error = NULL;
  NuvashaLauncherVersionDescription *description =
    nuvashalauncher_version_description_new_from_json (json, -1, &error);

  g_assert_no_error (error);
  g_assert_nonnull (description);

  return description;
}

static inline NuvashaLauncherVersionDescription *
fixture_version (const char *name)
{
  g_autofree char *text = fixture_text (name);

  return version_from_json (text);
}

static inline NuvashaLauncherLibrary *
find_library (NuvashaLauncherVersionDescription *description, const char *name)
{
  for (guint i = 0; i < description->libraries->len; i++)
    {
      NuvashaLauncherLibrary *library = g_ptr_array_index (description->libraries, i);

      if (g_str_equal (library->name, name))
        return library;
    }

  g_error ("there is no library named \"%s\"", name);
  return NULL;
}
