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
  { "en", "English" },
  { "az", "Azərbaycanca" },
  { "be", "Беларуская" },
  { "bg", "Български" },
  { "ca", "Català" },
  { "cs", "Čeština" },
  { "da", "Dansk" },
  { "de", "Deutsch" },
  { "el", "Ελληνικά" },
  { "eo", "Esperanto" },
  { "es", "Español" },
  { "eu", "Euskara" },
  { "fa", "فارسی" },
  { "fi", "Suomi" },
  { "fr", "Français" },
  { "fur", "Furlan" },
  { "gl", "Galego" },
  { "he", "עברית" },
  { "hu", "Magyar" },
  { "id", "Bahasa Indonesia" },
  { "it", "Italiano" },
  { "ja", "日本語" },
  { "kk", "Қазақша" },
  { "ko", "한국어" },
  { "lt", "Lietuvių" },
  { "lv", "Latviešu" },
  { "nb", "Norsk (bokmål)" },
  { "ne", "नेपाली" },
  { "nl", "Nederlands" },
  { "oc", "Occitan" },
  { "pa", "ਪੰਜਾਬੀ" },
  { "pl", "Polski" },
  { "pt", "Português" },
  { "ro", "Română" },
  { "ru", "Русский" },
  { "sk", "Slovenčina" },
  { "sl", "Slovenščina" },
  { "sr", "Српски" },
  { "sv", "Svenska" },
  { "th", "ไทย" },
  { "tr", "Türkçe" },
  { "ug", "ئۇيغۇرچە" },
  { "uk", "Українська" },
  { "uz", "Oʻzbekcha" },
  { "zh_CN", "简体中文" },
  { "zh_TW", "繁體中文" },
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
      g_autofree char *compound = g_strdup_printf ("%s:C", override_code);
      g_setenv ("LANGUAGE", compound, TRUE);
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
