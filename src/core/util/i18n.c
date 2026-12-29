/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "config.h"
#include "i18n.h"
#include <locale.h>

#ifndef NUVASHALAUNCHER_LOCALE_DIR
#define NUVASHALAUNCHER_LOCALE_DIR "/usr/local/share/locale"
#endif

void
nuvashalauncher_i18n_init (void)
{
  g_autofree char *executable = NULL;
  g_autofree char *executable_dir = NULL;
  g_autofree char *executable_locale_dir = NULL;
  g_autofree char *development_locale_dir = NULL;
  const char *locale_dir = NUVASHALAUNCHER_LOCALE_DIR;

  setlocale (LC_ALL, "");

  const char * const *langs = g_get_language_names ();
  if (langs != NULL && langs[0] != NULL)
    {
      g_autofree char *lang_list = g_strjoinv (":", (char **) langs);
      g_setenv ("LANGUAGE", lang_list, TRUE);
    }

  const char *env_locale_dir = g_getenv ("NUVASHALAUNCHER_LOCALE_DIR");
  if (env_locale_dir != NULL && *env_locale_dir != '\0' &&
      g_file_test (env_locale_dir, G_FILE_TEST_IS_DIR))
    {
      locale_dir = env_locale_dir;
    }
  else
    {
      executable = g_file_read_link ("/proc/self/exe", NULL);
      if (executable != NULL)
        {
          executable_dir = g_path_get_dirname (executable);
          executable_locale_dir = g_build_filename (executable_dir, "..", "share",
                                                    "locale", NULL);

          if (g_file_test (executable_locale_dir, G_FILE_TEST_IS_DIR))
            locale_dir = executable_locale_dir;

          /* A Meson build binary lives in build/src/ and compiled catalogs in build/po/. */
          development_locale_dir = g_build_filename (executable_dir, "..", "po", NULL);
          if (g_file_test (development_locale_dir, G_FILE_TEST_IS_DIR))
            locale_dir = development_locale_dir;
        }
    }

  bindtextdomain ("nuvashalauncher", locale_dir);
  bind_textdomain_codeset ("nuvashalauncher", "UTF-8");
  textdomain ("nuvashalauncher");
}
