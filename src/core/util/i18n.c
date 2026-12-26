/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "config.h"
#include "i18n.h"
#include <locale.h>

#ifndef NUVASHALAUNCHER_LOCALE_DIR
#define NUVASHALAUNCHER_LOCALE_DIR "/usr/local/share/locale"
#endif

static const NuvashaLauncherLanguage languages[] = {
  { "system", N_("System default") },
  { "en", N_("English") },
  { "es", N_("Español") },
  { "es_AR", N_("Español (Argentina)") },
  { "es_ES", N_("Español (España)") },
  { "pt", N_("Português") },
  { "pt_BR", N_("Português (Brasil)") },
  { "pt_PT", N_("Português (Portugal)") },
  { "fr", N_("Français") },
  { "de", N_("Deutsch") },
  { "it", N_("Italiano") },
  { "ja", N_("日本語") },
  { "ko", N_("한국어") },
  { "zh_CN", N_("简体中文") },
  { "zh_TW", N_("繁體中文") },
  { "ru", N_("Русский") },
  { "pl", N_("Polski") },
  { "cs", N_("Čeština") },
  { "hu", N_("Magyar") },
  { "uk", N_("Українська") },
  { "tr", N_("Türkçe") },
  { "nl", N_("Nederlands") },
  { "sv", N_("Svenska") },
  { "da", N_("Dansk") },
  { "fi", N_("Suomi") },
  { "nb", N_("Norsk (bokmål)") },
  { "ro", N_("Română") },
  { "vi", N_("Tiếng Việt") },
  { "id", N_("Bahasa Indonesia") },
  { "ar", N_("العربية") },
};

const NuvashaLauncherLanguage *
nuvashalauncher_i18n_languages (gsize *length)
{
  if (length != NULL)
    *length = G_N_ELEMENTS (languages);

  return languages;
}

static gboolean
language_code_is_known (const char *code)
{
  if (code == NULL || *code == '\0')
    return FALSE;
  for (gsize i = 0; i < G_N_ELEMENTS (languages); i++)
    if (g_strcmp0 (languages[i].code, code) == 0)
      return TRUE;
  return FALSE;
}

void
nuvashalauncher_i18n_init (const char *override_code)
{
  g_autofree char *executable = NULL;
  g_autofree char *executable_dir = NULL;
  g_autofree char *executable_locale_dir = NULL;
  g_autofree char *development_locale_dir = NULL;
  const char *locale_dir = NUVASHALAUNCHER_LOCALE_DIR;

  setlocale (LC_ALL, "");

  if (override_code != NULL &&
      *override_code != '\0' &&
      g_strcmp0 (override_code, "system") != 0 &&
      language_code_is_known (override_code))
    {
      /* Use GNU gettext's LANGUAGE list (terminated with ":C" so English
       * never falls back to the system locale) without mutating LC_MESSAGES,
       * which would make GTK's setlocale(LC_ALL, "") warn when the selected
       * language has no installed glibc locale. */
      if (g_str_has_prefix (override_code, "es_"))
        {
          g_autofree char *compound = g_strdup_printf ("%s:es:C", override_code);
          g_setenv ("LANGUAGE", compound, TRUE);
        }
      else if (g_str_has_prefix (override_code, "pt_"))
        {
          g_autofree char *compound = g_strdup_printf ("%s:pt:C", override_code);
          g_setenv ("LANGUAGE", compound, TRUE);
        }
      else
        {
          g_autofree char *compound = g_strdup_printf ("%s:C", override_code);
          g_setenv ("LANGUAGE", compound, TRUE);
        }
    }
  else
    {
      const char * const *langs = g_get_language_names ();
      if (langs != NULL && langs[0] != NULL)
        {
          g_autofree char *lang_list = g_strjoinv (":", (char **) langs);
          g_setenv ("LANGUAGE", lang_list, TRUE);
        }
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
