/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "test-modpack-common.h"
#include "dialogs/modpack/download-modpack-dialog.h"
#include <gtk/gtk.h>
#include "test-common.h"

static void
test_dialog_imports_and_installs (void)
{
  g_autofree char *dir = make_tmp_dir ();
  g_autofree char *data_dir = g_build_filename (dir, "data", NULL);
  g_autofree char *zip_path = g_build_filename (dir, "pack.mrpack", NULL);
  g_autofree char *index_json =
    pack_index ("Dialog Pack", "", "\"minecraft\":\"1.20.1\"");
  g_autoptr (NuvashaLauncherInstanceManager) manager = NULL;
  g_autoptr (NuvashaLauncherDownloadModpackDialog) dialog = NULL;
  g_autoptr (GtkWindow) window = NULL;
  GtkButton *anchor;
  ZipEntry entries[] = {
    { "modrinth.index.json", index_json, strlen (index_json), AE_IFREG,
      NULL },
    ZIP_FILE ("overrides/config/options.txt", "from overrides"),
    ZIP_FILE ("overrides/icon.png", "icon bytes"),
  };
  gboolean finished = FALSE;
  gint64 deadline = 0;

  zip_write (zip_path, entries, G_N_ELEMENTS (entries));
  manager = manager_new (data_dir);

  dialog = nuvashalauncher_download_modpack_dialog_new_for_file (manager, zip_path);
  g_assert_nonnull (dialog);
  /* The constructor returns a floating dialog, as GTK widget constructors
   * do. Keep the reference owned by this test rather than relying on an
   * unrelated in-flight browser request to keep the dialog alive. */
  g_object_ref_sink (dialog);
  window = GTK_WINDOW (g_object_ref_sink (gtk_window_new ()));
  anchor = GTK_BUTTON (gtk_button_new ());
  gtk_window_set_child (window, GTK_WIDGET (anchor));
  gtk_widget_set_opacity (GTK_WIDGET (window), 0.0);
  gtk_widget_set_focusable (GTK_WIDGET (window), FALSE);
  gtk_window_present (window);
  while (g_main_context_pending (NULL))
    g_main_context_iteration (NULL, FALSE);
  adw_dialog_present (ADW_DIALOG (dialog), GTK_WIDGET (anchor));

  /* The import runs on the main loop: the pack is read, the install goes
     on, and both release the operations they started. */
  deadline = g_get_monotonic_time () + 30 * G_TIME_SPAN_SECOND;

  while (!finished && g_get_monotonic_time () < deadline)
    {
      if (manager_count (manager) > 0)
        finished = TRUE;

      g_main_context_iteration (NULL, FALSE);
    }

  g_assert_true (finished);
  g_assert_cmpuint (manager_count (manager), ==, 1);

  g_assert_true (adw_dialog_close (ADW_DIALOG (dialog)));
  while (g_main_context_pending (NULL))
    g_main_context_iteration (NULL, FALSE);
  gtk_window_destroy (window);
  while (g_main_context_pending (NULL))
    g_main_context_iteration (NULL, FALSE);
  remove_recursive (dir);
  g_print ("ok - the dialog reads a pack and installs it in one go\n");
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  test_install_broadway_log_filter ();
  if (gtk_init_check ())
    g_test_add_func ("/modpack/dialog-import", test_dialog_imports_and_installs);
  return g_test_run ();
}
