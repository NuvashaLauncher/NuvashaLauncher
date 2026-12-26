/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Process entry point: configures relocated schema/i18n, runs headless CLI
 * commands when requested, and otherwise delegates to NuvashaLauncherApplication. */

#include "config.h"

#include <adwaita.h>
#include <gtk/gtk.h>

#include "app/application.h"
#include "cli.h"
#include "util/i18n.h"
#include "util/settings.h"

static void
use_development_schema (void)
{
  /* Plain g_settings_new() calls use the process-wide default schema source.
   * Make relocated installs see their bundled schema without overriding an
   * explicitly configured GSETTINGS_SCHEMA_DIR (e.g. from meson devenv). */
  if (g_getenv ("GSETTINGS_SCHEMA_DIR") != NULL)
    return;

  const char *candidates[] = {
    NUVASHALAUNCHER_DATA_DIR "/../glib-2.0/schemas",
  };

  for (gsize i = 0; i < G_N_ELEMENTS (candidates); i++)
    {
      if (candidates[i] != NULL && g_file_test (candidates[i], G_FILE_TEST_IS_DIR))
        {
          g_autofree char *compiled = g_build_filename (candidates[i], "gschemas.compiled", NULL);
          if (g_file_test (compiled, G_FILE_TEST_EXISTS))
            {
              g_setenv ("GSETTINGS_SCHEMA_DIR", candidates[i], FALSE);
              return;
            }
        }
    }
}

int
main (int argc, char **argv)
{
  g_autoptr (NuvashaLauncherApplication) app = NULL;
  g_autofree char *program_name = g_path_get_basename (argv[0]);

  g_set_prgname (program_name);
  use_development_schema ();
  {
    g_autoptr (NuvashaLauncherSettings) settings = nuvashalauncher_settings_new ();
    nuvashalauncher_i18n_init (nuvashalauncher_settings_get_language (settings));
  }

  int cli_exit = 0;
  if (nuvashalauncher_cli_try_run (&argc, &argv, &cli_exit))
    return cli_exit;

  if (!gtk_init_check ())
    {
      g_printerr ("Nuvasha Launcher could not open a display.\n");
      return 1;
    }

  app = nuvashalauncher_application_new ();
  return g_application_run (G_APPLICATION (app), argc, argv);
}
