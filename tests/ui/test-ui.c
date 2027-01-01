/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* The small pieces of the browser UI that have broken before.
 *
 * Rows take their title and subtitle as plain text: Modrinth titles and
 * descriptions, file names and paths hold "&" and "<", and Pango reads
 * them as markup unless the row is told not to. A row a user is meant to
 * click is made activatable, because an AdwActionRow is not by default.
 * An icon the toolkit cannot decode keeps the placeholder instead of an
 * empty square. And a request that finishes after the page it belongs to
 * is gone must not touch it.
 *
 * Everything here is local. No display means the widget part is skipped,
 * never faked. */

#include <gtk/gtk.h>
#include <glib/gi18n.h>
#include <libsoup/soup.h>
#include "widgets/modrinth-project.h"
#include "curseforge/curseforge.h"
#include "dialogs/modpack/download-modpack-dialog-private.h"
#include "pages/servers-page-private.h"
#include "pages/worlds-page-private.h"
#include <libadwaita-1/adwaita.h>

#include <glib/gstdio.h>

#include "pages/content/content-page-install-private.h"
#include "widgets/icons.h"
#include "instance/instance-manager.h"
#include "modrinth/modrinth.h"
#include "widgets/ui-feedback.h"

/* The titles the browser has to survive: an ampersand, a tag-like word
 * and a name that reads like markup. */
static const char *const markup_titles[] = {
  "Fresh & Smooth",
  "Guns&Fun",
  "Ben 10 | Omnicraft - Alien Evolution & Omnitrix RPG",
  "<b>x</b>",
};

static guint markup_warnings = 0;

static void
test_feedback_ignores_unattached_pages (void)
{
  GtkWidget *page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *overlay = adw_toast_overlay_new ();

  nuvashalauncher_ui_show_toast (NULL, NULL, "message");
  nuvashalauncher_ui_show_toast (page, overlay, "message");
  g_assert_null (gtk_widget_get_root (page));
  g_assert_nonnull (overlay);
  g_object_ref_sink (page);
  g_object_unref (page);
  g_object_ref_sink (overlay);
  g_object_unref (overlay);
}

/* GTK logs through the structured writer, so the count is taken there
 * and the message is still handed to the default writer to be printed
 * like any other. */
static GLogWriterOutput
count_markup_warning (GLogLevelFlags   log_level,
                      const GLogField *fields,
                      gsize            n_fields,
                      gpointer         user_data)
{
  const char *message = NULL;

  (void) user_data;

  for (gsize i = 0; i < n_fields; i++)
    {
      if (g_strcmp0 (fields[i].key, "MESSAGE") == 0)
        message = fields[i].value;
    }

  if ((log_level & G_LOG_LEVEL_WARNING) != 0 &&
      message != NULL && g_strstr_len (message, -1, "markup") != NULL)
    markup_warnings++;

  return g_log_writer_default (log_level, fields, n_fields, NULL);
}

static void
test_markup (void)
{
  GtkWidget *group = adw_preferences_group_new ();

  markup_warnings = 0;

  for (guint i = 0; i < G_N_ELEMENTS (markup_titles); i++)
    {
      GtkWidget *row = adw_action_row_new ();

      /* The order is the whole point: markup off first, then the text. */
      adw_preferences_row_set_use_markup (ADW_PREFERENCES_ROW (row), FALSE);
      adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row),
                                     markup_titles[i]);
      adw_action_row_set_subtitle (ADW_ACTION_ROW (row),
                                   markup_titles[i]);
      adw_preferences_group_add (ADW_PREFERENCES_GROUP (group), row);
    }

  g_object_ref_sink (group);
  g_object_unref (group);

  g_assert_cmpuint (markup_warnings, ==, 0);
  g_print ("ok - titles and descriptions with markup characters are plain\n");
}

static gboolean activated = FALSE;

static void
on_activated (AdwActionRow *row G_GNUC_UNUSED, gpointer user_data G_GNUC_UNUSED)
{
  activated = TRUE;
}

static void
test_row_activation (void)
{
  GtkWidget *group = adw_preferences_group_new ();
  GtkWidget *row = adw_action_row_new ();

  adw_preferences_row_set_use_markup (ADW_PREFERENCES_ROW (row), FALSE);
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row), "Clickable");
  adw_preferences_group_add (ADW_PREFERENCES_GROUP (group), row);

  /* An AdwActionRow is unactivatable until it is told otherwise; a click
   * on a row that is not does nothing at all. */
  g_assert_false (gtk_list_box_row_get_activatable (GTK_LIST_BOX_ROW (row)));

  g_signal_connect (row, "activated", G_CALLBACK (on_activated), NULL);
  gtk_list_box_row_set_activatable (GTK_LIST_BOX_ROW (row), TRUE);
  g_assert_true (gtk_list_box_row_get_activatable (GTK_LIST_BOX_ROW (row)));

  adw_action_row_activate (ADW_ACTION_ROW (row));
  g_assert_true (activated);

  g_object_ref_sink (group);
  g_object_unref (group);
  g_print ("ok - a result row is activatable and its click is delivered\n");
}

/* A one pixel PNG, so the decode path has something that really is an
 * image without a file to carry around. */
static const char *const one_pixel_png_base64 =
  "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGP4"
  "z8DwHwAFAAH/iZk9HQAAAABJRU5ErkJggg==";

/* A two-frame 1x1 animated GIF89a, stored under a .png filename to match
 * the external icon cache path naming. */
static const unsigned char animated_gif_bytes[] = {
  'G', 'I', 'F', '8', '9', 'a', 0x01, 0x00, 0x01, 0x00, 0x80, 0x00, 0x00,
  0xff, 0xff, 0xff, 0x00, 0x00, 0x00,
  0x21, 0xff, 0x0b, 'N', 'E', 'T', 'S', 'C', 'A', 'P', 'E', '2', '.', '0',
  0x03, 0x01, 0x00, 0x00, 0x00,
  0x21, 0xf9, 0x04, 0x04, 0x0a, 0x00, 0x00, 0x00,
  0x2c, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00,
  0x02, 0x02, 0x44, 0x01, 0x00,
  0x21, 0xf9, 0x04, 0x04, 0x0a, 0x00, 0x00, 0x00,
  0x2c, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00,
  0x02, 0x02, 0x4c, 0x01, 0x00, 0x3b
};

static void
test_icon_decode (void)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *tmp = g_dir_make_tmp ("nuvashalauncher-ui-icon-XXXXXX", &error);
  g_autofree char *bad_path = NULL;
  g_autofree char *good_path = NULL;
  g_autofree char *gif_path = NULL;
  g_autofree guchar *png = NULL;
  gsize png_len = 0;
  GtkWidget *icon = NULL;

  g_assert_no_error (error);
  g_assert_nonnull (tmp);

  bad_path = g_build_filename (tmp, "not-an-image.webp", NULL);
  good_path = g_build_filename (tmp, "one-pixel.png", NULL);
  gif_path = g_build_filename (tmp, "animated-gif-cached-as.png", NULL);

  g_assert_true (g_file_set_contents (bad_path, "this is not an image", -1,
                                      &error));
  g_assert_no_error (error);

  png = g_base64_decode (one_pixel_png_base64, &png_len);
  g_assert_true (g_file_set_contents (good_path, (const char *) png,
                                      png_len, &error));
  g_assert_no_error (error);

  g_assert_true (g_file_set_contents (gif_path, (const char *) animated_gif_bytes,
                                      sizeof animated_gif_bytes, &error));
  g_assert_no_error (error);

  icon = nuvashalauncher_icon_widget_new ("image-x-generic-symbolic");
  g_object_ref_sink (icon);

  /* A file that cannot be decoded leaves the placeholder in place. */
  nuvashalauncher_icon_widget_bind_file (icon, bad_path, NULL);
  for (int i = 0; i < 40; i++)
    {
      g_main_context_iteration (NULL, FALSE);
      g_usleep (5000);
    }
  g_assert_cmpstr (gtk_stack_get_visible_child_name (GTK_STACK (icon)), ==,
                   "placeholder");

  /* A file that is an image is shown. */
  nuvashalauncher_icon_widget_bind_file (icon, good_path, NULL);
  for (int i = 0; i < 100 &&
       g_strcmp0 (gtk_stack_get_visible_child_name (GTK_STACK (icon)), "icon") != 0; i++)
    {
      g_main_context_iteration (NULL, FALSE);
      g_usleep (5000);
    }
  g_assert_cmpstr (gtk_stack_get_visible_child_name (GTK_STACK (icon)), ==,
                   "icon");

  /* What is shown is tied to the square: an icon whose source is larger
     than the square must not make its row taller, which is what the
     pixel size is for. */
  {
    GtkWidget *shown = gtk_stack_get_visible_child (GTK_STACK (icon));

    g_assert_true (GTK_IS_IMAGE (shown));
    g_assert_cmpint (gtk_image_get_pixel_size (GTK_IMAGE (shown)), ==,
                     NUVASHALAUNCHER_ICON_SIZE);
  }

  /* An animated GIF (even stored with a .png cache extension) decodes
     to its first frame and is shown. */
  nuvashalauncher_icon_widget_clear (icon);
  g_assert_cmpstr (gtk_stack_get_visible_child_name (GTK_STACK (icon)), ==,
                   "placeholder");
  nuvashalauncher_icon_widget_bind_file (icon, gif_path, NULL);
  for (int i = 0; i < 100 &&
       g_strcmp0 (gtk_stack_get_visible_child_name (GTK_STACK (icon)), "icon") != 0; i++)
    {
      g_main_context_iteration (NULL, FALSE);
      g_usleep (5000);
    }
  g_assert_cmpstr (gtk_stack_get_visible_child_name (GTK_STACK (icon)), ==,
                   "icon");

  nuvashalauncher_icon_widget_bind_file (icon, NULL, NULL);
  g_assert_cmpstr (gtk_stack_get_visible_child_name (GTK_STACK (icon)), ==,
                   "placeholder");

  g_object_unref (icon);

  g_unlink (bad_path);
  g_unlink (good_path);
  g_unlink (gif_path);
  g_rmdir (tmp);

  g_print ("ok - an undecodable icon keeps the placeholder\n");
}

/* The first widget of @type under @w, or NULL. */
static GtkWidget *
find_by_type (GtkWidget *w, GType type)
{
  if (w == NULL)
    return NULL;

  if (G_TYPE_CHECK_INSTANCE_TYPE (w, type))
    return w;

  for (GtkWidget *c = gtk_widget_get_first_child (w); c != NULL;
       c = gtk_widget_get_next_sibling (c))
    {
      GtkWidget *found = find_by_type (c, type);

      if (found != NULL)
        return found;
    }

  return NULL;
}

/* How many widgets of @type are under @w. */
static guint
count_by_type (GtkWidget *w, GType type)
{
  guint n = 0;

  if (w == NULL)
    return 0;

  if (G_TYPE_CHECK_INSTANCE_TYPE (w, type))
    n++;

  for (GtkWidget *c = gtk_widget_get_first_child (w); c != NULL;
       c = gtk_widget_get_next_sibling (c))
    n += count_by_type (c, type);

  return n;
}

typedef struct {
  guint changelog_requests;
  guint details_attempts;
  guint page_attempts;
  guint empty_pages;
} CatalogFixture;

static char *
catalog_search_result (GHashTable *query)
{
  gboolean packs = g_strcmp0 (g_hash_table_lookup (query, "classId"), "4471") == 0;
  const char *categories = g_hash_table_lookup (query, "categoryIds");
  if (categories != NULL)
    {
      g_assert_cmpstr (categories, ==, packs ? "[43]" : "[42]");
      g_assert_cmpstr (g_hash_table_lookup (query, "sortField"), ==, "11");
    }
  return g_strdup_printf (
    "{\"data\":[{\"id\":12345,\"slug\":\"tools\",\"name\":\"%s\",\"summary\":\"Example\"}],"
    "\"pagination\":{\"index\":0,\"pageSize\":20,\"totalCount\":1}}",
    packs ? (categories ? "Filtered pack" : "CF pack")
          : (categories ? "Filtered result" : "CF result"));
}

static char *
catalog_version_files (SoupServerMessage *msg, gboolean update)
{
  int number = update ? 2 : 1;
  SoupMessageBody *body = soup_server_message_get_request_body (msg);
  g_assert_cmpstr (soup_server_message_get_method (msg), ==, "POST");
  g_assert_nonnull (g_strstr_len (body->data, body->length, "\"installed\""));
  g_assert_null (g_strstr_len (body->data, body->length, "\"locked\""));
  return g_strdup_printf (
    "{\"installed\":{\"id\":\"v%d\",\"project_id\":\"example\",\"version_type\":\"release\","
    "\"date_published\":\"2026-01-0%dT00:00:00Z\",\"loaders\":[\"fabric\"],"
    "\"game_versions\":[\"1.21.1\"],\"files\":[{\"filename\":\"mod.jar\","
    "\"url\":\"https://example.invalid/mod.jar\",\"hashes\":{\"sha1\":\"%s\"}}]}}",
    number, number, update ? "new" : "installed");
}

static const char *
catalog_page (CatalogFixture *fixture, SoupServerMessage *msg, GHashTable *query)
{
  const char *offset = g_hash_table_lookup (query, "offset");
  if (offset == NULL || g_str_equal (offset, "0"))
    return "{\"hits\":[{\"slug\":\"first\",\"project_id\":\"first\",\"title\":\"Page one\","
           "\"project_type\":\"mod\"}],\"total_hits\":3}";
  if (g_str_equal (offset, "2"))
    {
      fixture->empty_pages++;
      return "{\"hits\":[],\"total_hits\":3}";
    }

  g_assert_cmpstr (offset, ==, "1");
  if (++fixture->page_attempts == 1)
    {
      soup_server_message_set_status (msg, SOUP_STATUS_BAD_REQUEST, NULL);
      return NULL;
    }
  return "{\"hits\":[{\"slug\":\"second\",\"project_id\":\"second\",\"title\":\"Page two\","
         "\"project_type\":\"mod\"}],\"total_hits\":3}";
}

static void
serve_catalog (SoupServer *server G_GNUC_UNUSED, SoupServerMessage *msg,
               const char *path, GHashTable *query, gpointer data)
{
  if (g_str_has_suffix (path, "/payload"))
    {
      soup_server_message_set_status (msg, SOUP_STATUS_OK, NULL);
      soup_server_message_set_response (msg, "application/octet-stream", SOUP_MEMORY_STATIC,
                                        "new bytes", 9);
      return;
    }
  CatalogFixture *fixture = data;
  const char *json;
  g_autofree char *version = NULL;
  if (g_str_has_suffix (path, "/categories"))
    json = "{\"data\":[{\"id\":42,\"name\":\"CF tools\",\"classId\":6},"
           "{\"id\":43,\"name\":\"Pack quests\",\"classId\":4471}]}";
  else if (g_str_has_suffix (path, "/mods/search"))
    {
      version = catalog_search_result (query);
      json = version;
    }
  else if (g_str_has_suffix (path, "/mods/123/files/456/changelog"))
    {
      fixture->changelog_requests++;
      json = "{\"data\":\"<h3>CF notes</h3><script>Ignore this</script><ul><li>A &amp; B</li></ul>\"}";
    }
  else if (g_str_has_suffix (path, "/mods/123/description"))
    json =
        "{\"data\":\"<p align='center'>Centered &amp; readable</p>"
        "<script>Hidden text</script><style>Hidden rules</style>"
        "<details><summary>Details</summary><p>More info</p></details>"
        "<blockquote>Quoted</blockquote><table><tr><td>A</td><td>B</td></tr></table>"
        "<iframe src='https://example.invalid/embed/ignored'></iframe>"
        "<img src='https://example.invalid/preview.png' width='80' height='40' alt='Preview'/>"
        "<p style='text-align: right'>Last paragraph</p>\"}";
  else if (g_str_has_suffix (path, "/mods"))
    json = "{\"data\":[{\"id\":123,\"name\":\"Local\",\"slug\":\"local\","
           "\"links\":{\"sourceUrl\":\"https://example.invalid/source\","
           "\"issuesUrl\":\"file:///invalid\",\"wikiUrl\":\"https://user@example.invalid/\"}}]}";
  else if (g_str_has_suffix (path, "/version_files") ||
      g_str_has_suffix (path, "/version_files/update"))
    {
      version = catalog_version_files (msg, g_str_has_suffix (path, "/update"));
      json = version;
    }
  else if (strstr (path, "/version_file/") != NULL)
    {
      soup_server_message_set_status (msg, SOUP_STATUS_NOT_FOUND, NULL);
      return;
    }
  else if (g_str_has_suffix (path, "/category"))
    json = "[{\"name\":\"adventure\",\"project_type\":\"mod\",\"header\":\"categories\"},"
           "{\"name\":\"adventure\",\"project_type\":\"modpack\",\"header\":\"categories\"}]";
  else if (g_str_has_suffix (path, "/project/pack/version"))
    json = "[{\"id\":\"pack2\",\"project_id\":\"pack\",\"name\":\"Pack release\","
           "\"version_number\":\"2.0\",\"version_type\":\"release\","
           "\"game_versions\":[\"1.21.1\"],\"loaders\":[\"fabric\"],"
           "\"files\":[{\"url\":\"https://example.invalid/p.mrpack\","
           "\"filename\":\"p.mrpack\",\"primary\":true,\"hashes\":{\"sha1\":\"abc\"}}]}]";
  else if (g_str_has_suffix (path, "/project/12345678/version"))
    json = "[{\"id\":\"v2\",\"project_id\":\"12345678\",\"name\":\"Stable & ready\","
           "\"version_number\":\"2.0\",\"version_type\":\"release\","
           "\"date_published\":\"2026-01-01T01:00:00Z\",\"game_versions\":[\"1.21.1\"],"
           "\"loaders\":[\"fabric\"],\"files\":[{\"url\":\"https://example.invalid/mod.jar\","
           "\"filename\":\"mod.jar\",\"primary\":true,\"hashes\":{\"sha1\":\"abc\"}}]}]";
  else if (g_str_has_suffix (path, "/search") && query != NULL &&
           g_strcmp0 (g_hash_table_lookup (query, "query"), "pagination") == 0)
    {
      json = catalog_page (fixture, msg, query);
      if (json == NULL)
        return;
    }
  else if (g_str_has_suffix (path, "/search"))
    json = "{\"hits\":[{\"slug\":\"local\",\"project_id\":\"12345678\",\"title\":\"A & B\","
           "\"project_type\":\"mod\",\"description\":\"Local\"}],\"total_hits\":1}";
  else
    {
      g_assert_true (g_str_has_suffix (path, "/project/12345678"));
      if (++fixture->details_attempts == 1)
        json = "[]";
      else
        json = "{\"id\":\"12345678\",\"body\":\"# Local heading\\n\\n"
               "**Bold** and *italic* with `code` & [docs](https://example.org)\\n\\n"
               "- one\\n- two\\n\\n> quote\\n\\n---\\n\\n"
               "```text\\nexample\\n```\\n\\nEnd of description\","
               "\"source_url\":\"https://example.org/source\"}";
    }
  soup_server_message_set_status (msg, SOUP_STATUS_OK, NULL);
  soup_server_message_set_response (msg, "application/json", SOUP_MEMORY_COPY, json, strlen (json));
}

static GtkWidget *
find_text (GtkWidget *root, const char *text)
{
  if (GTK_IS_LABEL (root) && g_strcmp0 (gtk_label_get_text (GTK_LABEL (root)), text) == 0)
    return root;
  for (GtkWidget *child = gtk_widget_get_first_child (root); child;
       child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *match = find_text (child, text);
      if (match)
        return match;
    }
  return NULL;
}

static GtkWidget *
wait_for_text (GtkWidget *root, const char *text)
{
  gint64 until = g_get_monotonic_time () + 5 * G_TIME_SPAN_SECOND;
  GtkWidget *match;
  while (!(match = find_text (root, text)) && g_get_monotonic_time () < until)
    {
      g_main_context_iteration (NULL, FALSE);
      g_usleep (1000);
    }
  if (!match)
    g_error ("Missing label %s", text);
  return match;
}

static void
review_result (gboolean accepted, gpointer data)
{
  *(int *) data = accepted;
}

static GtkCheckButton *
review_check (GtkWidget *dialog, const char *title)
{
  GtkWidget *label = wait_for_text (dialog, title);
  GtkWidget *row = gtk_widget_get_ancestor (label, ADW_TYPE_EXPANDER_ROW);
  g_assert_nonnull (row);
  return GTK_CHECK_BUTTON (find_by_type (row, GTK_TYPE_CHECK_BUTTON));
}

static void
test_release_notes (GtkWidget *dialog, GtkCheckButton *first)
{
  AdwExpanderRow *row = ADW_EXPANDER_ROW (gtk_widget_get_ancestor (GTK_WIDGET (first), ADW_TYPE_EXPANDER_ROW));
  g_assert_null (find_text (dialog, "Minecraft 26.3"));
  adw_expander_row_set_expanded (row, TRUE);
  GtkWidget *heading = wait_for_text (dialog, "Minecraft 26.3");
  g_assert_true (gtk_widget_has_css_class (heading, "title-2"));
  g_assert_nonnull (strstr (gtk_label_get_label (GTK_LABEL (heading)), "<i>"));
  g_assert_nonnull (find_text (dialog, "🗒️ Changelog:"));
  g_assert_nonnull (find_text (dialog, "•"));
  GtkWidget *link = wait_for_text (dialog, "Fixed lighting (#145).");
  g_assert_nonnull (strstr (gtk_label_get_label (GTK_LABEL (link)), "href=\"https://example.org/145\""));
  g_assert_null (find_text (dialog, "Changelog"));
  GtkCheckButton *second = review_check (dialog, "Second");
  row = ADW_EXPANDER_ROW (gtk_widget_get_ancestor (GTK_WIDGET (second), ADW_TYPE_EXPANDER_ROW));
  adw_expander_row_set_expanded (row, TRUE);
  wait_for_text (dialog, "CF notes");
  g_assert_nonnull (find_text (GTK_WIDGET (row), "A & B"));
  g_assert_null (find_text (dialog, "Ignore this"));
  adw_expander_row_set_expanded (row, FALSE);
  adw_expander_row_set_expanded (row, TRUE);
  g_assert_nonnull (find_text (GTK_WIDGET (row), "CF notes"));
}

static void
test_selective_update (NuvashaLauncherContentPage *page, AdwWindow *window)
{
  g_autoptr (GPtrArray) files = g_ptr_array_new_with_free_func ((GDestroyNotify) content_install_file_free);
  GPtrArray *updates = g_ptr_array_new_with_free_func (g_free);
  const char *names[] = { "First", "Second", "Library", "Other" };
  for (guint i = 0; i < G_N_ELEMENTS (names); i++)
    {
      InstallFile *file = g_new0 (InstallFile, 1);
      file->project_id = g_strdup (i == 1 ? "123" : names[i]);
      file->is_curseforge = i == 1 || i == 3;
      if (i == 1)
        file->version_id = g_strdup ("456");
      if (i == 0)
        file->changelog = g_strdup ("## *Minecraft 26.3*\n### 🗒️ Changelog:\n"
                                    "- Fixed lighting ([#145](https://example.org/145)).");
      file->project_name = g_strdup (names[i]);
      file->filename = g_strdup_printf ("%s-2.jar", i == 2 ? "Installed" : names[i]);
      file->version_number = g_strdup ("2.0");
      file->dependency = i >= 2;
      if (!file->dependency)
        {
          g_ptr_array_add (updates, g_new0 (ContentUpdateItem, 1));
          file->requirements = g_ptr_array_new_with_free_func (
            (GDestroyNotify) nuvashalauncher_catalog_dependency_free);
          NuvashaLauncherCatalogDependency *dep = g_new0 (NuvashaLauncherCatalogDependency, 1);
          dep->project_id = g_strdup (names[i + 2]);
          g_ptr_array_add (file->requirements, dep);
        }
      g_ptr_array_add (files, file);
    }
  nuvashalauncher_content_install_model_start_updates (page->install_model, updates);
  int result = -1;
  content_review_files (page, files, TRUE, TRUE, review_result, &result);
  GtkWidget *dialog = GTK_WIDGET (adw_window_get_visible_dialog (window));
  GtkCheckButton *first = review_check (dialog, "First");
  GtkCheckButton *library = review_check (dialog, "Library");
  GtkCheckButton *other = review_check (dialog, "Other");
  GtkWidget *apply = gtk_widget_get_ancestor (wait_for_text (dialog, "Update"), GTK_TYPE_BUTTON);
  GtkCheckButton *all = GTK_CHECK_BUTTON (gtk_widget_get_ancestor (
    wait_for_text (dialog, "Select All"), GTK_TYPE_CHECK_BUTTON));
  test_release_notes (dialog, first);
  g_assert_true (gtk_check_button_get_active (first));
  g_assert_false (gtk_check_button_get_active (library));
  g_assert_nonnull (find_text (dialog, "2.0\nMay already be installed\nRequired by First"));
  gtk_check_button_set_active (all, TRUE);
  gtk_check_button_set_active (all, FALSE);
  g_assert_false (gtk_widget_get_sensitive (apply));
  gtk_check_button_set_active (all, TRUE);
  gtk_check_button_set_active (review_check (dialog, "Second"), FALSE);
  g_assert_false (gtk_widget_is_sensitive (GTK_WIDGET (other)));
  g_assert_false (gtk_check_button_get_active (other));
  g_signal_emit_by_name (apply, "clicked");
  gint64 until = g_get_monotonic_time () + 3 * G_TIME_SPAN_SECOND;
  while (result == -1 && g_get_monotonic_time () < until)
    g_main_context_iteration (NULL, FALSE);
  g_assert_cmpint (result, ==, TRUE);
  g_assert_cmpuint (files->len, ==, 2);
  g_assert_cmpstr (((InstallFile *) g_ptr_array_index (files, 0))->project_id, ==, "First");
  g_assert_cmpstr (((InstallFile *) g_ptr_array_index (files, 1))->project_id, ==, "Library");
  g_assert_cmpuint (nuvashalauncher_content_install_model_finish_updates (page->install_model), ==, 1);
}

static void
test_update_confirmation (NuvashaLauncherContentPage *page, AdwWindow *window)
{
  if (!page->installed.files)
    page->installed.files = g_ptr_array_new_with_free_func (
      (GDestroyNotify) nuvashalauncher_content_file_free);
  g_assert_cmpuint (page->installed.files->len, ==, 0);
  g_autofree char *dir = g_dir_make_tmp ("nuvasha-update-XXXXXX", NULL);
  g_assert_nonnull (dir);
  for (guint i = 0; i < 2; i++)
    {
      NuvashaLauncherContentFile *file = g_new0 (NuvashaLauncherContentFile, 1);
      file->filename = g_strdup (i ? "locked.jar" : "installed.jar");
      file->path = g_build_filename (dir, file->filename, NULL);
      g_assert_true (g_file_set_contents (file->path, "jar", -1, NULL));
      file->sha1 = g_strdup (i ? "locked" : "installed");
      file->update_locked = i != 0;
      file->enabled = TRUE;
      g_ptr_array_add (page->installed.files, file);
    }
  nuvashalauncher_content_page_on_update_all_clicked (NULL, page);
  gpointer pending = page->installed.update_run;
  g_assert_nonnull (pending);
  nuvashalauncher_content_page_on_update_all_clicked (NULL, page);
  g_assert_true (pending == page->installed.update_run);
  wait_for_text (GTK_WIDGET (window), "Review Updates");
  AdwDialog *dialog = adw_window_get_visible_dialog (window);
  g_assert_nonnull (find_text (GTK_WIDGET (dialog), "installed.jar"));
  g_assert_null (find_text (GTK_WIDGET (dialog), "locked.jar"));
  adw_dialog_force_close (dialog);
  while (g_main_context_iteration (NULL, FALSE))
    ;
  g_assert_null (page->installed.update_run);
  g_assert_false (page->install_model->updating);
  g_assert_cmpuint (page->installed.files->len, ==, 2);
  test_selective_update (page, window);

  nuvashalauncher_content_page_populate_installed_items (page);
  NuvashaLauncherContentFile *target = g_ptr_array_index (page->installed.files, 0);
  g_autofree char *path = g_strdup (target->path);
  g_assert_true (g_file_test (path, G_FILE_TEST_IS_REGULAR));
  nuvashalauncher_content_page_delete_file (page, target);
  AdwDialog *alert = adw_window_get_visible_dialog (window);
  g_assert_cmpstr (adw_alert_dialog_get_default_response (ADW_ALERT_DIALOG (alert)), ==, "cancel");
  GtkWidget *label = wait_for_text (GTK_WIDGET (alert), "Delete");
  g_signal_emit_by_name (gtk_widget_get_ancestor (label, GTK_TYPE_BUTTON), "clicked");
  gint64 until = g_get_monotonic_time () + 5 * G_TIME_SPAN_SECOND;
  while (page->installed.files->len > 1 && g_get_monotonic_time () < until)
    {
      g_main_context_iteration (NULL, FALSE);
      g_usleep (1000);
    }
  g_assert_false (g_file_test (path, G_FILE_TEST_EXISTS));
  g_assert_cmpuint (page->installed.files->len, ==, 1);
  g_assert_cmpuint (g_list_model_get_n_items (G_LIST_MODEL (page->installed.store)), ==, 1);
  NuvashaLauncherContentFile *remaining = g_ptr_array_index (page->installed.files, 0);
  g_assert_true (remaining->update_locked);
  g_assert_cmpint (g_remove (remaining->path), ==, 0);
  g_assert_cmpint (g_rmdir (dir), ==, 0);
}

typedef struct {
  guint callbacks;
  guint releases;
  gboolean success;
} FetchResult;

static void
record_install (gboolean success, gpointer data)
{
  FetchResult *result = data;
  g_assert_cmpuint (result->releases, ==, 0);
  result->callbacks++;
  result->success = success;
}

static void
release_install (gpointer data)
{
  FetchResult *result = data;
  g_assert_cmpuint (result->callbacks, ==, 1);
  result->releases++;
}

static void
test_file_replacement (NuvashaLauncherContentPage *page, const char *base)
{
  g_autofree char *url = g_strconcat (base, "/payload", NULL);
  g_autofree char *hash = g_compute_checksum_for_string (G_CHECKSUM_SHA1, "new bytes", -1);
  g_autofree char *old = g_build_filename (page->folder, "old.jar.disabled", NULL);
  g_assert_cmpint (g_mkdir_with_parents (page->folder, 0700), ==, 0);
  g_assert_true (g_file_set_contents (old, "old bytes", -1, NULL));
  NuvashaLauncherCatalogFile file = {
    .filename = "replacement.jar", .url = url, .sha1 = hash, .primary = TRUE
  };
  g_autoptr (GPtrArray) artifacts = g_ptr_array_new ();
  g_ptr_array_add (artifacts, &file);
  NuvashaLauncherCatalogVersion version = {
    .files = artifacts, .name = "New version", .version_id = "v2", .project_id = "12345678"
  };
  for (guint pass = 0; pass < 3; pass++)
    {
      g_autoptr (GCancellable) cancel = g_cancellable_new ();
      GPtrArray *files = g_ptr_array_new_with_free_func ((GDestroyNotify) content_install_file_free);
      InstallFile *install = content_install_file_of (&version, pass == 2 ? NULL : old, TRUE, "Test");
      g_assert_nonnull (install);
      g_assert_cmpstr (install->filename, ==, "replacement.jar" NUVASHALAUNCHER_CONTENT_DISABLED_SUFFIX);
      g_autofree char *dest = g_build_filename (page->folder, install->filename, NULL);
      g_ptr_array_add (files, install);
      if (pass == 2)
        {
          InstallFile *blocked = g_new0 (InstallFile, 1);
          blocked->filename = g_strdup ("manual.jar");
          blocked->is_curseforge = TRUE;
          g_ptr_array_add (files, blocked);
        }
      FetchResult result = { 0 };
      if (!pass)
        g_cancellable_cancel (cancel);
      content_install_start_fetch (page, files, FALSE, cancel, record_install, &result, release_install);
      gint64 until = g_get_monotonic_time () + 5 * G_TIME_SPAN_SECOND;
      while (!result.releases && g_get_monotonic_time () < until)
        {
          g_main_context_iteration (NULL, FALSE);
          g_usleep (1000);
        }
      g_assert_cmpuint (result.callbacks, ==, 1);
      g_assert_cmpuint (result.releases, ==, 1);
      g_assert_cmpint (result.success, ==, pass == 1);
      if (pass == 2)
        {
          AdwWindow *window = ADW_WINDOW (gtk_widget_get_root (GTK_WIDGET (page)));
          AdwDialog *alert = adw_window_get_visible_dialog (window);
          g_assert_true (ADW_IS_ALERT_DIALOG (alert));
          adw_dialog_force_close (alert);
        }
      g_assert_false (nuvashalauncher_instance_has_file_changes (page->instance));
      g_assert_false (g_file_test (pass ? old : dest, G_FILE_TEST_EXISTS));
      g_autofree char *contents = NULL;
      g_assert_true (g_file_get_contents (pass ? dest : old, &contents, NULL, NULL));
      g_assert_cmpstr (contents, ==, pass ? "new bytes" : "old bytes");
    }
}

static void
test_curseforge_details (AdwNavigationView *nav, GtkWidget *parent, const char *base)
{
  /* Project images require HTTPS. Seed the isolated cache so the real
   * image decoder and layout run without any external request. */
  g_autofree char *cache = nuvashalauncher_icon_cache_directory ();
  g_assert_cmpint (g_mkdir_with_parents (cache, 0700), ==, 0);
  g_autofree char *hash = g_compute_checksum_for_string (
    G_CHECKSUM_SHA256, "https://example.invalid/preview.png", -1);
  g_autofree char *leaf = g_strconcat (hash, ".image", NULL);
  g_autofree char *path = g_build_filename (cache, leaf, NULL);
  g_autoptr (GdkPixbuf) image = gdk_pixbuf_new (GDK_COLORSPACE_RGB, TRUE, 8, 8, 4);
  gdk_pixbuf_fill (image, 0x2266aaff);
  g_assert_true (gdk_pixbuf_save (image, path, "png", NULL, NULL));
  nuvashalauncher_curseforge_client_set_base_url (
    nuvashalauncher_curseforge_client_get_default (), base);
  nuvashalauncher_curseforge_set_api_key ("test-only");
  NuvashaLauncherCatalogProject project = {
    .project_id = "123", .title = "Local", .provider = NUVASHALAUNCHER_PROVIDER_CURSEFORGE
  };
  nuvashalauncher_modrinth_project_present (parent, &project);
  GtkWidget *details = GTK_WIDGET (adw_navigation_view_get_visible_page (nav));
  GtkWidget *last = wait_for_text (details, "Last paragraph");
  g_assert_cmpfloat (gtk_label_get_xalign (GTK_LABEL (last)), ==, 1.0);
  GtkWidget *center = wait_for_text (details, "Centered & readable");
  g_assert_cmpfloat (gtk_label_get_xalign (GTK_LABEL (center)), ==, 0.5);
  GtkWidget *expander = find_by_type (details, GTK_TYPE_EXPANDER);
  g_assert_nonnull (expander);
  gtk_expander_set_expanded (GTK_EXPANDER (expander), TRUE);
  g_assert_nonnull (find_text (details, "More info"));
  g_assert_null (find_text (details, "Hidden text"));
  g_assert_null (find_text (details, "Hidden rules"));
  GtkWidget *source = wait_for_text (details, "Source");
  GtkWidget *link = gtk_widget_get_ancestor (source, GTK_TYPE_LINK_BUTTON);
  g_assert_cmpstr (gtk_link_button_get_uri (GTK_LINK_BUTTON (link)), ==,
                   "https://example.invalid/source");
  g_assert_null (find_text (details, "Issues"));
  g_assert_null (find_text (details, "Wiki"));
  gint64 until = g_get_monotonic_time () + 5 * G_TIME_SPAN_SECOND;
  GtkWidget *picture;
  while (!(picture = find_by_type (details, GTK_TYPE_PICTURE)) && g_get_monotonic_time () < until)
    {
      g_main_context_iteration (NULL, FALSE);
      g_usleep (1000);
    }
  g_assert_nonnull (picture);
  GdkPaintable *paintable = gtk_picture_get_paintable (GTK_PICTURE (picture));
  g_assert_cmpint (gdk_paintable_get_intrinsic_width (paintable), ==, 8);
  g_assert_cmpint (gdk_paintable_get_intrinsic_height (paintable), ==, 4);
  g_assert_true (adw_navigation_view_pop (nav));
  nuvashalauncher_curseforge_set_api_key (NULL);
  nuvashalauncher_curseforge_client_set_base_url (
    nuvashalauncher_curseforge_client_get_default (), NULL);
}

static void
check_sort_options (GtkDropDown *drop, gboolean automatic)
{
  const char *labels[] = { "Automatic", "Downloads", "Relevance", "Newest", "Recently updated", "Followers" };
  GtkStringList *model = GTK_STRING_LIST (gtk_drop_down_get_model (drop));
  guint start = automatic ? 0 : 1;
  g_assert_cmpuint (g_list_model_get_n_items (G_LIST_MODEL (model)), ==, G_N_ELEMENTS (labels) - start);
  for (guint i = start; i < G_N_ELEMENTS (labels); i++)
    g_assert_cmpstr (gtk_string_list_get_string (model, i - start), ==, _(labels[i]));
}

static void
test_pack_filters (NuvashaLauncherDownloadModpackDialog *packs, const char *base)
{
  nuvashalauncher_curseforge_client_set_base_url (
    nuvashalauncher_curseforge_client_get_default (), base);
  nuvashalauncher_curseforge_set_api_key ("test-only");
  GtkWidget *popup = gtk_widget_get_ancestor (GTK_WIDGET (packs->filter_version_dropdown),
                                              GTK_TYPE_POPOVER);
  modpack_load_categories (packs);
  GtkWidget *category = wait_for_text (popup, "Adventure");
  GtkCheckButton *button = GTK_CHECK_BUTTON (gtk_widget_get_ancestor (category, GTK_TYPE_CHECK_BUTTON));
  gtk_check_button_set_active (button, TRUE);
  g_assert_cmpuint (packs->filter_categories->len, ==, 1);
  gtk_check_button_set_active (button, FALSE);
  g_assert_cmpuint (packs->filter_categories->len, ==, 0);
  GtkWidget *loader = wait_for_text (popup, "Quilt");
  GtkCheckButton *quilt = GTK_CHECK_BUTTON (gtk_widget_get_ancestor (loader, GTK_TYPE_CHECK_BUTTON));
  gtk_check_button_set_active (quilt, TRUE);
  g_assert_cmpstr (g_ptr_array_index (packs->filter_loaders, 0), ==, "quilt");
  gtk_check_button_set_active (quilt, FALSE);
  g_assert_cmpuint (packs->filter_loaders->len, ==, 0);
  GtkWidget *versions = GTK_WIDGET (packs->filter_version_dropdown);
  GtkDropDown *provider = GTK_DROP_DOWN (gtk_widget_get_prev_sibling (versions));
  gtk_drop_down_set_selected (provider, 1);
  modpack_load_categories (packs);
  wait_for_text (GTK_WIDGET (packs), "CF pack");
  category = wait_for_text (popup, "Pack quests");
  g_assert_null (find_text (popup, "CF tools"));
  button = GTK_CHECK_BUTTON (gtk_widget_get_ancestor (category, GTK_TYPE_CHECK_BUTTON));
  gtk_check_button_set_active (button, TRUE);
  GtkDropDown *sort = GTK_DROP_DOWN (gtk_widget_get_next_sibling (versions));
  check_sort_options (sort, TRUE);
  gtk_drop_down_set_selected (sort, 3);
  g_assert_cmpstr (packs->sort, ==, "newest");
  wait_for_text (GTK_WIDGET (packs), "Filtered pack");
  g_assert_cmpuint (g_list_model_get_n_items (G_LIST_MODEL (packs->results_store)), ==, 1);
  gtk_drop_down_set_selected (provider, 0);
  g_assert_cmpuint (packs->filter_categories->len, ==, 0);
  modpack_load_categories (packs);
  wait_for_text (popup, "Adventure");

  nuvashalauncher_curseforge_set_api_key (NULL);
  nuvashalauncher_curseforge_client_set_base_url (
    nuvashalauncher_curseforge_client_get_default (), NULL);
}

static void
test_provider_switch (NuvashaLauncherContentPage *page, const char *base)
{
  nuvashalauncher_curseforge_client_set_base_url (
    nuvashalauncher_curseforge_client_get_default (), base);
  nuvashalauncher_curseforge_set_api_key ("test-only");
  GtkWidget *box = GTK_WIDGET (page->browse.filter_box);
  GtkDropDown *provider = GTK_DROP_DOWN (gtk_widget_get_first_child (box));
  gtk_drop_down_set_selected (provider, 1);
  wait_for_text (GTK_WIDGET (page), "CF result");
  GtkWidget *label = wait_for_text (box, "CF tools");
  g_assert_null (find_text (box, "Pack quests"));
  GtkCheckButton *tools = GTK_CHECK_BUTTON (gtk_widget_get_ancestor (label, GTK_TYPE_CHECK_BUTTON));
  gtk_check_button_set_active (tools, TRUE);
  g_assert_cmpuint (page->browse.model->categories->len, ==, 1);
  g_assert_cmpstr (g_ptr_array_index (page->browse.model->categories, 0), ==, "42");
  provider = GTK_DROP_DOWN (gtk_widget_get_first_child (box));
  GtkDropDown *sort = GTK_DROP_DOWN (gtk_widget_get_next_sibling (GTK_WIDGET (provider)));
  check_sort_options (sort, FALSE);
  gtk_drop_down_set_selected (sort, 2);
  g_assert_cmpstr (page->browse.sort, ==, "newest");
  GtkWidget *forge_label = wait_for_text (box, "Forge");
  GtkCheckButton *forge = GTK_CHECK_BUTTON (gtk_widget_get_ancestor (forge_label, GTK_TYPE_CHECK_BUTTON));
  gboolean initial = gtk_check_button_get_active (forge);
  guint before = page->browse.loaders->len;
  gtk_check_button_set_active (forge, !initial);
  g_assert_cmpuint (page->browse.loaders->len, ==, initial ? before - 1 : before + 1);
  gtk_check_button_set_active (forge, initial);
  g_assert_cmpuint (page->browse.loaders->len, ==, before);
  wait_for_text (GTK_WIDGET (page), "Filtered result");
  gtk_editable_set_text (GTK_EDITABLE (page->browse.search_entry), "local");
  gtk_drop_down_set_selected (provider, 0);
  g_assert_false (page->browse.use_curseforge);
  wait_for_text (GTK_WIDGET (page), "A & B");
  g_assert_cmpstr (page->browse.model->query, ==, "local");
  g_assert_cmpuint (page->browse.model->categories->len, ==, 0);
  wait_for_text (box, "Adventure");
  g_assert_null (find_text (box, "CF tools"));
  nuvashalauncher_curseforge_client_set_base_url (
    nuvashalauncher_curseforge_client_get_default (), NULL);
  nuvashalauncher_curseforge_set_api_key (NULL);
}

static void
test_catalog_navigation (NuvashaLauncherContentPage *page, NuvashaLauncherInstanceManager *manager)
{
  CatalogFixture fixture = { 0 };
  g_autoptr (SoupServer) server = soup_server_new (NULL, NULL);
  soup_server_add_handler (server, NULL, serve_catalog, &fixture, NULL);
  g_assert_true (soup_server_listen_local (server, 0, SOUP_SERVER_LISTEN_IPV4_ONLY, NULL));
  GSList *uris = soup_server_get_uris (server);
  g_autofree char *base = g_strdup_printf ("http://127.0.0.1:%d/v2", g_uri_get_port (uris->data));
  g_slist_free_full (uris, (GDestroyNotify) g_uri_unref);
  nuvashalauncher_modrinth_client_set_base_url (
    nuvashalauncher_modrinth_client_get_default (), base);

  GtkWindow *window = GTK_WINDOW (adw_window_new ());
  AdwNavigationView *nav = ADW_NAVIGATION_VIEW (adw_navigation_view_new ());
  AdwNavigationPage *home = adw_navigation_page_new (GTK_WIDGET (page), "Mods");
  adw_navigation_view_add (nav, home);
  adw_window_set_content (ADW_WINDOW (window), GTK_WIDGET (nav));
  gtk_window_present (window);
  gtk_toggle_button_set_active (page->switcher_browse, TRUE);
  gint64 until = g_get_monotonic_time () + 5 * G_TIME_SPAN_SECOND;
  while (!g_list_model_get_n_items (G_LIST_MODEL (page->browse.store)) && g_get_monotonic_time () < until)
    {
      g_main_context_iteration (NULL, FALSE);
      g_usleep (1000);
    }
  g_assert_cmpuint (g_list_model_get_n_items (G_LIST_MODEL (page->browse.store)), ==, 1);

  NuvashaLauncherCatalogProject project = {
    .project_id = "12345678", .title = "A & B", .description = "Summary <literal>"
  };
  nuvashalauncher_modrinth_project_present (GTK_WIDGET (page), &project);
  GtkWidget *details = GTK_WIDGET (adw_navigation_view_get_visible_page (nav));
  g_assert_nonnull (find_text (details, project.description));
  GtkWidget *retry = gtk_widget_get_ancestor (wait_for_text (details, "Retry"), GTK_TYPE_BUTTON);
  g_signal_emit_by_name (retry, "clicked");
  wait_for_text (details, "End of description");
  g_assert_nonnull (find_text (details, "Local heading"));
  g_assert_null (find_text (details, "Retry"));
  g_assert_cmpuint (fixture.details_attempts, ==, 2);
  g_assert_true (adw_navigation_view_pop (nav));
  g_assert_true (adw_navigation_view_get_visible_page (nav) == home);
  g_assert_true (gtk_toggle_button_get_active (page->switcher_browse));
  nuvashalauncher_content_page_choose_version (page, &project);
  AdwDialog *picker = page->browse.version_picker;
  g_assert_nonnull (picker);
  wait_for_text (GTK_WIDGET (picker), "Stable & ready  ·  2026-01-01");
  g_assert_nonnull (find_text (GTK_WIDGET (picker), "2.0"));
  adw_dialog_force_close (picker);

  GPtrArray *projects = g_ptr_array_new_with_free_func (
    (GDestroyNotify) nuvashalauncher_catalog_project_free);
  g_ptr_array_add (projects, nuvashalauncher_catalog_project_copy (&project));
  nuvashalauncher_content_page_start_batch_plan (page, projects);
  wait_for_text (GTK_WIDGET (window), "Review Installation");
  AdwDialog *confirm = adw_window_get_visible_dialog (ADW_WINDOW (window));
  g_assert_nonnull (find_text (GTK_WIDGET (confirm), project.title));
  adw_dialog_force_close (confirm);

  NuvashaLauncherDownloadModpackDialog *packs =
    nuvashalauncher_download_modpack_dialog_new (manager);
  adw_dialog_present (ADW_DIALOG (packs), GTK_WIDGET (window));
  NuvashaLauncherCatalogProject pack = { .project_id = "pack", .title = "Local Pack" };
  test_pack_filters (packs, base);
  modpack_choose_version (packs, &pack);
  g_assert_nonnull (packs->version_picker);
  wait_for_text (GTK_WIDGET (packs->version_picker), "Pack release");
  adw_dialog_force_close (packs->version_picker);
  adw_dialog_force_close (ADW_DIALOG (packs));
  nuvashalauncher_curseforge_client_set_base_url (
    nuvashalauncher_curseforge_client_get_default (), base);
  nuvashalauncher_curseforge_set_api_key ("test-only");
  test_update_confirmation (page, ADW_WINDOW (window));
  g_assert_cmpuint (fixture.changelog_requests, ==, 1);
  nuvashalauncher_curseforge_set_api_key (NULL);
  nuvashalauncher_curseforge_client_set_base_url (
    nuvashalauncher_curseforge_client_get_default (), NULL);
  nuvashalauncher_content_page_on_filter_clicked (NULL, page);
  GtkWidget *category = wait_for_text (GTK_WIDGET (page->browse.filter_box), "Adventure");
  GtkCheckButton *check = GTK_CHECK_BUTTON (gtk_widget_get_ancestor (category, GTK_TYPE_CHECK_BUTTON));
  gtk_check_button_set_active (check, TRUE);
  g_assert_cmpuint (page->browse.model->categories->len, ==, 1);
  g_assert_cmpstr (g_ptr_array_index (page->browse.model->categories, 0), ==, "adventure");
  gtk_check_button_set_active (check, FALSE);
  g_assert_cmpuint (page->browse.model->categories->len, ==, 0);
  test_curseforge_details (nav, GTK_WIDGET (page), base);
  test_file_replacement (page, base);
  /* Let the pending filter debounce use the same query as the search entry. */
  gtk_editable_set_text (GTK_EDITABLE (page->browse.search_entry), "pagination");
  wait_for_text (GTK_WIDGET (page), "Page one");
  g_assert_cmpuint (page->browse.model->offset, ==, 1);

  g_autoptr (GtkAdjustment) scroll = gtk_adjustment_new (0, 0, 100, 1, 10, 20);
  nuvashalauncher_content_page_on_scroll_changed (scroll, page);
  g_assert_false (page->browse.model->loading_page);
  gtk_adjustment_set_value (scroll, 80);
  nuvashalauncher_content_page_on_scroll_changed (scroll, page);
  until = g_get_monotonic_time () + 5 * G_TIME_SPAN_SECOND;
  while (!gtk_widget_get_visible (GTK_WIDGET (page->browse.retry_row)) &&
         g_get_monotonic_time () < until)
    {
      g_main_context_iteration (NULL, FALSE);
      g_usleep (1000);
    }
  g_assert_true (gtk_widget_get_visible (GTK_WIDGET (page->browse.retry_row)));
  g_assert_cmpuint (page->browse.model->offset, ==, 1);
  g_assert_nonnull (find_text (GTK_WIDGET (page), "Page one"));
  nuvashalauncher_content_page_on_retry_page_clicked (NULL, page);
  wait_for_text (GTK_WIDGET (page), "Page two");
  g_assert_nonnull (find_text (GTK_WIDGET (page), "Page one"));
  g_assert_false (gtk_widget_get_visible (GTK_WIDGET (page->browse.retry_row)));
  g_assert_cmpuint (page->browse.model->offset, ==, 2);
  nuvashalauncher_content_page_on_scroll_changed (scroll, page);
  until = g_get_monotonic_time () + 5 * G_TIME_SPAN_SECOND;
  while (page->browse.model->loading_page && g_get_monotonic_time () < until)
    {
      g_main_context_iteration (NULL, FALSE);
      g_usleep (1000);
    }
  g_assert_false (page->browse.model->loading_page);
  g_assert_nonnull (find_text (GTK_WIDGET (page), "Page two"));
  g_assert_cmpuint (fixture.empty_pages, ==, 1);
  nuvashalauncher_content_page_on_scroll_changed (scroll, page);
  g_assert_false (page->browse.model->loading_page);
  g_assert_cmpuint (fixture.page_attempts, ==, 2);
  test_provider_switch (page, base);

  gtk_window_destroy (window);
  nuvashalauncher_modrinth_client_set_base_url (
    nuvashalauncher_modrinth_client_get_default (), NULL);
}

static gboolean
send_search_key (GtkWidget *page, guint keyval, GdkModifierType state)
{
  g_autoptr (GListModel) controllers = gtk_widget_observe_controllers (page);
  for (guint i = 0; i < g_list_model_get_n_items (controllers); i++)
    {
      g_autoptr (GtkEventController) controller = g_list_model_get_item (controllers, i);
      if (!GTK_IS_EVENT_CONTROLLER_KEY (controller))
        continue;
      gboolean handled = FALSE;
      g_signal_emit_by_name (controller, "key-pressed", keyval, 0u, state, &handled);
      if (handled)
        return TRUE;
    }
  return FALSE;
}

static void
wait_for_server_io (NuvashaLauncherServersPage *page)
{
  gint64 until = g_get_monotonic_time () + 5 * G_TIME_SPAN_SECOND;
  while (page->load_cancellable || page->save_in_flight)
    {
      g_assert_cmpint (g_get_monotonic_time (), <, until);
      g_main_context_iteration (NULL, FALSE);
      g_usleep (1000);
    }
}

static void
test_server_edits (NuvashaLauncherInstance *instance)
{
  AdwWindow *window = ADW_WINDOW (adw_window_new ());
  NuvashaLauncherServersPage *page = nuvashalauncher_servers_page_new (instance, NULL);
  g_assert_true (GTK_IS_BUTTON (page->add_button));
  g_assert_true (gtk_widget_is_ancestor (page->add_button, GTK_WIDGET (page)));
  adw_window_set_content (window, GTK_WIDGET (page));
  gtk_window_present (GTK_WINDOW (window));
  wait_for_server_io (page);
  for (guint i = 0; i < 3; i++)
    {
      servers_page_present_dialog (page, i != 0, 0);
      AdwDialog *dialog = adw_window_get_visible_dialog (window);
      g_assert_nonnull (dialog);
      GtkWidget *save = adw_dialog_get_default_widget (dialog);
      GtkEditable *ip = GTK_EDITABLE (gtk_widget_get_template_child (
        GTK_WIDGET (dialog), G_OBJECT_TYPE (dialog), "ip_row"));
      GtkEditable *name = GTK_EDITABLE (gtk_widget_get_template_child (
        GTK_WIDGET (dialog), G_OBJECT_TYPE (dialog), "name_row"));
      AdwComboRow *policy = ADW_COMBO_ROW (gtk_widget_get_template_child (
        GTK_WIDGET (dialog), G_OBJECT_TYPE (dialog), "policy_row"));
      if (!i)
        {
          gtk_editable_set_text (ip, "   ");
          g_assert_false (gtk_widget_get_sensitive (save));
          gtk_editable_set_text (ip, "  play.example.org  ");
          adw_combo_row_set_selected (policy, 2);
        }
      else
        {
          g_assert_cmpstr (gtk_editable_get_text (ip), ==, "play.example.org");
          g_assert_cmpuint (adw_combo_row_get_selected (policy), ==, 2);
          gtk_editable_set_text (name, "  Friends & family  ");
          if (i == 2)
            gtk_editable_set_text (ip, "new.example.org");
        }
      g_assert_true (gtk_widget_get_sensitive (save));
      g_signal_emit_by_name (save, "clicked");
      wait_for_server_io (page);
      nuvashalauncher_servers_page_reload (page);
      wait_for_server_io (page);
      g_assert_cmpuint (page->servers->len, ==, 1);
      ServerEntry *entry = g_ptr_array_index (page->servers, 0);
      g_assert_cmpstr (entry->name, ==, i ? "Friends & family" : "play.example.org");
      g_assert_cmpstr (entry->ip, ==, i == 2 ? "new.example.org" : "play.example.org");
      g_assert_true (entry->has_accept_textures);
      g_assert_cmpint (entry->accept_textures, ==, 0);
      if (!i)
        entry->icon_b64 = g_strdup ("YWJj");
      else if (i == 1)
        g_assert_cmpstr (entry->icon_b64, ==, "YWJj");
      else
        g_assert_null (entry->icon_b64);
    }
  g_assert_true (send_search_key (GTK_WIDGET (page), GDK_KEY_f, GDK_CONTROL_MASK));
  g_assert_true (nuvashalauncher_servers_page_is_search_visible (page));
  gtk_editable_set_text (GTK_EDITABLE (page->search_bar), "play.example");
  g_assert_cmpuint (g_list_model_get_n_items (G_LIST_MODEL (page->filter_model)), ==, 0);
  gtk_editable_set_text (GTK_EDITABLE (page->search_bar), "FRIENDS");
  g_assert_cmpuint (g_list_model_get_n_items (G_LIST_MODEL (page->filter_model)), ==, 1);
  g_assert_true (send_search_key (GTK_WIDGET (page), GDK_KEY_Escape, 0));
  g_assert_false (nuvashalauncher_servers_page_is_search_visible (page));
  g_assert_cmpstr (gtk_editable_get_text (GTK_EDITABLE (page->search_bar)), ==, "");
  gtk_window_destroy (GTK_WINDOW (window));
}

static WorldEntry *
wait_for_world (NuvashaLauncherWorldsPage *page, const char *name, guint count)
{
  gint64 until = g_get_monotonic_time () + 5 * G_TIME_SPAN_SECOND;
  while (g_get_monotonic_time () < until)
    {
      g_main_context_iteration (NULL, FALSE);
      if (page->worlds->len == count)
        for (guint i = 0; i < count; i++)
          {
            WorldEntry *entry = g_ptr_array_index (page->worlds, i);
            if (g_strcmp0 (entry->name, name) == 0)
              return entry;
          }
      g_usleep (1000);
    }
  g_error ("Missing world %s in list of %u", name, page->worlds->len);
}

static void
confirm_world_action (AdwWindow *window, const char *button, const char *new_name)
{
  AdwAlertDialog *dialog = ADW_ALERT_DIALOG (adw_window_get_visible_dialog (window));
  g_assert_nonnull (dialog);
  if (new_name)
    gtk_editable_set_text (GTK_EDITABLE (adw_alert_dialog_get_extra_child (dialog)), new_name);
  else
    g_assert_cmpstr (adw_alert_dialog_get_default_response (dialog), ==, "cancel");
  GtkWidget *label = wait_for_text (GTK_WIDGET (dialog), button);
  g_signal_emit_by_name (gtk_widget_get_ancestor (label, GTK_TYPE_BUTTON), "clicked");
}

static void
test_world_lifecycle (NuvashaLauncherInstance *instance)
{
  AdwWindow *window = ADW_WINDOW (adw_window_new ());
  NuvashaLauncherWorldsPage *page = nuvashalauncher_worlds_page_new (instance, NULL);
  g_autofree char *region = g_build_filename (page->saves_dir, "base", "region", NULL);
  g_autofree char *chunk = g_build_filename (region, "r.0.0.mca", NULL);
  g_autofree char *lock = g_build_filename (page->saves_dir, "base", "session.lock", NULL);
  g_autofree char *level = g_build_filename (page->saves_dir, "base", "level.dat", NULL);
  g_autofree char *reserved = g_build_filename (page->saves_dir, "base Copy", NULL);
  g_assert_cmpint (g_mkdir_with_parents (region, 0700), ==, 0);
  g_assert_cmpint (g_mkdir (reserved, 0700), ==, 0);
  g_assert_true (g_file_set_contents (chunk, "terrain", -1, NULL));
  g_assert_true (g_file_set_contents (lock, "locked", -1, NULL));
  g_autoptr (NuvashaLauncherNbtTag) root =
    nuvashalauncher_nbt_tag_new (NUVASHALAUNCHER_NBT_COMPOUND, "");
  NuvashaLauncherNbtTag *data = nuvashalauncher_nbt_tag_new (NUVASHALAUNCHER_NBT_COMPOUND, "Data");
  NuvashaLauncherNbtTag *gen =
    nuvashalauncher_nbt_tag_new (NUVASHALAUNCHER_NBT_COMPOUND, "WorldGenSettings");
  nuvashalauncher_nbt_compound_set (root, data);
  nuvashalauncher_nbt_compound_set (data, gen);
  nuvashalauncher_nbt_compound_set (gen, nuvashalauncher_nbt_new_long ("seed", -12345));
  nuvashalauncher_nbt_compound_set (data, nuvashalauncher_nbt_new_long ("RandomSeed", 77));
  nuvashalauncher_nbt_compound_set (data, nuvashalauncher_nbt_new_string ("LevelName", "A & B"));
  nuvashalauncher_nbt_compound_set (data, nuvashalauncher_nbt_new_int ("GameType", 1));
  g_assert_true (nuvashalauncher_nbt_write_file (root, level, TRUE, NULL));

  adw_window_set_content (window, GTK_WIDGET (page));
  gtk_window_present (GTK_WINDOW (window));
  WorldEntry *original = wait_for_world (page, "A & B", 1);
  g_assert_true (GTK_IS_BUTTON (page->add_button));
  g_assert_true (gtk_widget_is_ancestor (page->add_button, GTK_WIDGET (page)));
  g_assert_true (original->has_seed);
  g_assert_cmpint (original->seed, ==, -12345);
  g_assert_cmpstr (worlds_page_game_type_label (original->game_type), ==, "Creative");
  worlds_page_duplicate_world (page, original);
  WorldEntry *copy = wait_for_world (page, "A & B (Copy)", 2);
  g_assert_cmpstr (copy->folder_name, ==, "base Copy (1)");
  g_assert_true (send_search_key (GTK_WIDGET (page), GDK_KEY_f, GDK_CONTROL_MASK));
  g_assert_true (nuvashalauncher_worlds_page_is_search_visible (page));
  gtk_editable_set_text (GTK_EDITABLE (page->search_bar), "BASE COPY (1)");
  g_assert_cmpuint (g_list_model_get_n_items (G_LIST_MODEL (page->filter_model)), ==, 1);
  g_assert_true (send_search_key (GTK_WIDGET (page), GDK_KEY_Escape, 0));
  g_assert_false (nuvashalauncher_worlds_page_is_search_visible (page));
  g_assert_cmpuint (g_list_model_get_n_items (G_LIST_MODEL (page->filter_model)), ==, 2);

  g_autofree char *copy_lock = g_build_filename (copy->path, "session.lock", NULL);
  g_autofree char *copy_chunk = g_build_filename (copy->path, "region", "r.0.0.mca", NULL);
  g_assert_false (g_file_test (copy_lock, G_FILE_TEST_EXISTS));
  g_autofree char *contents = NULL;
  g_assert_true (g_file_get_contents (copy_chunk, &contents, NULL, NULL));
  g_assert_cmpstr (contents, ==, "terrain");
  worlds_page_rename_world (page, copy);
  confirm_world_action (window, "Rename", "New <world>");
  copy = wait_for_world (page, "New <world>", 2);
  g_assert_cmpint (copy->seed, ==, -12345);
  worlds_page_delete_world (page, copy);
  confirm_world_action (window, "Delete", NULL);
  wait_for_world (page, "A & B", 1);
  g_assert_false (g_file_test (copy_chunk, G_FILE_TEST_EXISTS));
  g_assert_true (g_file_test (chunk, G_FILE_TEST_IS_REGULAR));
  g_assert_true (g_file_test (lock, G_FILE_TEST_IS_REGULAR));
  gtk_window_destroy (GTK_WINDOW (window));
}

static void
test_content_page_starts_installed (void)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *tmp = g_dir_make_tmp ("nuvashalauncher-ui-split-XXXXXX", &error);
  g_autofree char *data_dir = NULL;
  g_autoptr (NuvashaLauncherInstanceManager) manager = NULL;
  NuvashaLauncherInstance *instance = NULL;
  NuvashaLauncherContentPage *page = NULL;
  GtkWidget *installed = NULL;

  g_assert_no_error (error);
  g_assert_nonnull (tmp);

  data_dir = g_build_filename (tmp, "data", NULL);
  manager = nuvashalauncher_instance_manager_new (data_dir);
  instance = nuvashalauncher_instance_manager_create (manager, "Split", NULL, "1.21.1",
                                          NUVASHALAUNCHER_LOADER_FABRIC, "0.15.0",
                                          &error);
  g_assert_no_error (error);
  g_assert_nonnull (instance);

  page = nuvashalauncher_content_page_new (instance, NUVASHALAUNCHER_CONTENT_MOD);
  g_assert_nonnull (page);

  /* The two views have visible labels, with Installed selected. */
  installed = GTK_WIDGET (page->switcher_installed);
  g_assert_nonnull (installed);
  g_assert_cmpuint (count_by_type (GTK_WIDGET (page->switcher), GTK_TYPE_TOGGLE_BUTTON),
                    ==, 2);
  g_assert_cmpstr (gtk_button_get_label (GTK_BUTTON (installed)), ==, "Installed");
  GtkWidget *browse = gtk_widget_get_next_sibling (installed);
  g_assert_true (GTK_IS_TOGGLE_BUTTON (browse));
  g_assert_cmpstr (gtk_button_get_label (GTK_BUTTON (browse)), ==, "Browse");
  g_assert_false (gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (browse)));
  g_assert_true (gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (installed)));

  test_catalog_navigation (page, manager);
  test_server_edits (instance);
  test_world_lifecycle (instance);
  g_object_unref (instance);
  g_print ("ok - a content page opens on Installed\n");
}

/* A page whose folder scan is still running when the page goes away must
 * not be touched by the answer. Local only: the scan reads a directory,
 * it never asks the network. */
static void
test_page_disposed_while_scanning (void)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *tmp = g_dir_make_tmp ("nuvashalauncher-ui-page-XXXXXX", &error);
  g_autofree char *data_dir = NULL;
  g_autoptr (NuvashaLauncherInstanceManager) manager = NULL;
  NuvashaLauncherInstance *instance = NULL;
  NuvashaLauncherContentPage *page = NULL;
  gint64 deadline = 0;

  g_assert_no_error (error);
  g_assert_nonnull (tmp);

  data_dir = g_build_filename (tmp, "data", NULL);
  manager = nuvashalauncher_instance_manager_new (data_dir);
  instance = nuvashalauncher_instance_manager_create (manager, "Dispose", NULL, "1.21.1",
                                          NUVASHALAUNCHER_LOADER_FABRIC, "0.15.0",
                                          &error);
  g_assert_no_error (error);
  g_assert_nonnull (instance);

  /* Start the lazy scan before the page is dropped. */
  page = nuvashalauncher_content_page_new (instance, NUVASHALAUNCHER_CONTENT_MOD);
  nuvashalauncher_content_page_reset_for_tab_switch (page);
  g_object_ref_sink (page);
  g_object_unref (page);

  /* Let the cancelled scan answer to a page that is no longer there. */
  deadline = g_get_monotonic_time () + 300 * G_TIME_SPAN_MILLISECOND;

  while (g_get_monotonic_time () < deadline)
    g_main_context_iteration (NULL, FALSE);

  g_object_unref (instance);
  g_print ("ok - a page disposed while scanning is not touched afterwards\n");
}

int
main (int argc, char **argv)
{
  (void) argc;
  (void) argv;

  g_print ("# Browser UI\n");

  if (!gtk_init_check ())
    {
      g_print ("skipped - no display, cannot build the widgets\n");
      return 77;
    }

  /* The markup audit counts through the structured log writer. */
  g_log_set_writer_func (count_markup_warning, NULL, NULL);

  adw_init ();
  test_markup ();
  test_row_activation ();
  test_icon_decode ();
  test_feedback_ignores_unattached_pages ();
  test_content_page_starts_installed ();
  test_page_disposed_while_scanning ();

  return EXIT_SUCCESS;
}
