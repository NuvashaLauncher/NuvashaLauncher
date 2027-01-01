/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "pages/logs-page-private.h"
#include "launcher/launcher-private.h"

static void
assert_level (NuvashaLauncherLogsPage *page, int line, NuvashaLauncherLogLevel level)
{
  GtkTextIter iter;
  g_assert_true (gtk_text_buffer_get_iter_at_line (page->buffer, &iter, line));
  g_assert_nonnull (page->level_tags[level]);
  g_assert_true (gtk_text_iter_has_tag (&iter, page->level_tags[level]));
}

static void
assert_color (GtkTextTag *tag, const char *hex)
{
  gboolean set = FALSE;
  g_object_get (tag, "foreground-set", &set, NULL);
  g_assert_cmpint (set, ==, hex != NULL);
  if (hex)
    {
      GdkRGBA expected;
      g_autoptr (GdkRGBA) actual = NULL;
      g_assert_true (gdk_rgba_parse (&expected, hex));
      g_object_get (tag, "foreground-rgba", &actual, NULL);
      g_assert_true (gdk_rgba_equal (&expected, actual));
    }
}

int
main (void)
{
  if (!gtk_init_check ())
    return 77;
  adw_init ();
  g_autoptr (NuvashaLauncherInstance) instance = nuvashalauncher_instance_new (
    NULL, "Logs", g_get_tmp_dir (), "1.20.1", NUVASHALAUNCHER_LOADER_VANILLA, NULL);
  g_autoptr (NuvashaLauncher) launcher = nuvashalauncher_launcher_new (instance, NULL, NULL);

  log_line_raw (launcher, TAG_STATE, "Nuvasha Launcher");
  log_section (launcher, "Mods");
  log_line_raw (launcher, TAG_STATE, "  [✔] example.jar");
  g_autoptr (NuvashaLauncherLogsPage) page =
    g_object_ref_sink (nuvashalauncher_logs_page_new (launcher));

  GtkTextIter start, end;
  gtk_text_buffer_get_bounds (page->buffer, &start, &end);
  g_autofree char *text = gtk_text_buffer_get_text (page->buffer, &start, &end, FALSE);
  g_assert_cmpstr (text, ==, "Nuvasha Launcher\n\nMods:\n  [✔] example.jar");
  assert_level (page, 2, NUVASHA_LOG_LAUNCHER);

  log_line_raw (launcher, TAG_STDOUT, "[TRACE] trace");
  log_line_raw (launcher, TAG_STDOUT, "[DEBUG] debug");
  log_line_raw (launcher, TAG_STDERR, "[main/INFO] ready");
  log_line_raw (launcher, TAG_STDOUT, "[INFO] second");
  log_line_raw (launcher, TAG_STDERR, "WARNING: warning");
  log_line_raw (launcher, TAG_STDOUT, "[ERROR] error");
  log_line_raw (launcher, TAG_STDERR, "[FATAL] fatal");
  flush_log_batch (launcher);
  assert_level (page, 4, NUVASHA_LOG_TRACE);
  assert_level (page, 5, NUVASHA_LOG_DEBUG);
  assert_level (page, 6, NUVASHA_LOG_INFO);
  assert_level (page, 7, NUVASHA_LOG_INFO);
  assert_level (page, 8, NUVASHA_LOG_WARNING);
  assert_level (page, 9, NUVASHA_LOG_ERROR);
  assert_level (page, 10, NUVASHA_LOG_FATAL);
  log_line_raw (launcher, TAG_STATE, "  [✘] other.jar (disabled)");
  flush_log_batch (launcher);
  GtkTextIter iter;
  gtk_text_buffer_get_iter_at_line (page->buffer, &iter, 2);
  g_assert_true (gtk_text_iter_has_tag (&iter, page->heading_tag));
  gtk_text_buffer_get_iter_at_line_offset (page->buffer, &iter, 3, 3);
  g_assert_true (gtk_text_iter_has_tag (&iter, page->enabled_tag));
  gtk_text_iter_forward_char (&iter);
  g_assert_false (gtk_text_iter_has_tag (&iter, page->enabled_tag));
  gtk_text_buffer_get_iter_at_line_offset (page->buffer, &iter, 11, 3);
  g_assert_true (gtk_text_iter_has_tag (&iter, page->disabled_tag));

  AdwStyleManager *style = adw_style_manager_get_default ();
  adw_style_manager_set_color_scheme (style, ADW_COLOR_SCHEME_FORCE_DARK);
  assert_color (page->level_tags[NUVASHA_LOG_DEBUG], "#9a9996");
  assert_color (page->level_tags[NUVASHA_LOG_INFO], NULL);
  assert_color (page->level_tags[NUVASHA_LOG_TRACE], NULL);
  assert_color (page->level_tags[NUVASHA_LOG_WARNING], "#ffbe6f");
  assert_color (page->disabled_tag, "#ffffff");
  adw_style_manager_set_color_scheme (style, ADW_COLOR_SCHEME_FORCE_LIGHT);
  assert_color (page->level_tags[NUVASHA_LOG_DEBUG], "#5e5c64");
  assert_color (page->level_tags[NUVASHA_LOG_WARNING], "#c64600");
  assert_color (page->disabled_tag, NULL);

  gtk_text_buffer_set_text (page->buffer, "one MATCH\nprivate\ntwo match\n", -1);
  gtk_editable_set_text (GTK_EDITABLE (page->search_entry), "match");
  g_autofree char *filtered = logs_page_visible_text (page, TRUE);
  g_assert_cmpstr (filtered, ==, "one MATCH\ntwo match");
  gtk_text_buffer_get_iter_at_line_offset (page->buffer, &start, 0, 4);
  gtk_text_buffer_get_iter_at_line_offset (page->buffer, &end, 2, 3);
  gtk_text_buffer_select_range (page->buffer, &start, &end);
  g_autofree char *selection = logs_page_visible_text (page, TRUE);
  g_assert_cmpstr (selection, ==, "MATCH\ntwo");
  gtk_editable_set_text (GTK_EDITABLE (page->search_entry), "absent");
  g_autofree char *empty = logs_page_visible_text (page, TRUE);
  g_assert_cmpstr (empty, ==, "");
  return 0;
}
