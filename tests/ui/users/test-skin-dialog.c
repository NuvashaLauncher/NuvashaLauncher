#include "users/skin-view-private.h"
#include "users/users-popover-private.h"
#include "users/users-popover-skin-private.h"
#include "accounts/skin-service.h"
#include "accounts/secret-store.h"
#include "test-common.h"

#include <adwaita.h>
#include <gtk/gtk.h>
#include <glib/gstdio.h>

static guint criticals;

static GLogWriterOutput
count_criticals (GLogLevelFlags log_level, const GLogField *fields,
                 gsize n_fields, gpointer user_data)
{
  (void) user_data;
  if (test_log_is_broadway_frame_timing_warning (fields, n_fields))
    return G_LOG_WRITER_HANDLED;
  if (log_level & G_LOG_LEVEL_CRITICAL)
    criticals++;
  return g_log_writer_default (log_level, fields, n_fields, NULL);
}

static void
drain (void)
{
  while (g_main_context_pending (NULL))
    g_main_context_iteration (NULL, FALSE);
}

static GtkListView *
find_skin_list_view (GtkWidget *root)
{
  GtkWidget *child;

  if (GTK_IS_LIST_VIEW (root))
    {
      GtkSelectionModel *model = gtk_list_view_get_model (GTK_LIST_VIEW (root));

      if (GTK_IS_SINGLE_SELECTION (model))
        {
          GListModel *underlying =
            gtk_single_selection_get_model (GTK_SINGLE_SELECTION (model));

          if (underlying != NULL &&
              g_list_model_get_item_type (underlying) == NUVASHALAUNCHER_TYPE_SKIN_ITEM)
            return GTK_LIST_VIEW (root);
        }
    }
  for (child = gtk_widget_get_first_child (root); child != NULL;
       child = gtk_widget_get_next_sibling (child))
    {
      GtkListView *found = find_skin_list_view (child);
      if (found != NULL)
        return found;
    }
  return NULL;
}

static GtkWidget *
find_builder_widget (GtkWidget *widget, const char *id)
{
  if (g_strcmp0 (gtk_buildable_get_buildable_id (GTK_BUILDABLE (widget)), id) == 0)
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child != NULL;
       child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = find_builder_widget (child, id);
      if (found != NULL)
        return found;
    }
  return NULL;
}

static GtkWidget *
find_header_bar (GtkWidget *widget)
{
  if (ADW_IS_HEADER_BAR (widget))
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child != NULL;
       child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *header = find_header_bar (child);
      if (header != NULL)
        return header;
    }
  return NULL;
}

static void
check_skin_dialog (const char *remote_skin, int width, int height)
{
  g_autoptr (NuvashaLauncherAccounts) accounts = NULL;
  g_autoptr (NuvashaLauncherAccount) account = NULL;
  g_autoptr (NuvashaLauncherUsersPopover) owner = NULL;
  g_autoptr (GError) error = NULL;
  AdwDialog *dialog = NULL;
  g_autoptr (GtkImage) image = NULL;
  g_autoptr (GtkWindow) window = NULL;
  GtkButton *button;

  accounts = nuvashalauncher_accounts_new ();
  account = nuvashalauncher_account_new_offline ("SkinTest", &error);
  g_assert_no_error (error);
  g_assert_true (nuvashalauncher_accounts_add (accounts, account, &error));
  g_assert_no_error (error);
  owner = g_object_ref_sink (nuvashalauncher_users_popover_new (accounts));
  if (remote_skin != NULL)
    {
      account->type = NUVASHALAUNCHER_ACCOUNT_MICROSOFT;
      account->avatar_url = g_strdup (remote_skin);
      account->cape_id = g_strdup ("previous");
      account->access_token = g_strdup ("local-test-token");
      account->expires_at = G_MAXINT64;
      g_hash_table_replace (owner->profile_cache,
                            g_strdup (account->uuid != NULL ? account->uuid : account->id),
                            g_strdup ("{\"capes\":[{\"id\":\"current\",\"state\":\"ACTIVE\","
                                      "\"url\":\"https://textures.minecraft.net/texture/current\"},"
                                      "{\"id\":\"previous\",\"state\":\"INACTIVE\"}]}"));
    }
  button = GTK_BUTTON (gtk_button_new_with_label ("anchor"));
  image = GTK_IMAGE (g_object_ref_sink (gtk_image_new ()));
  window = GTK_WINDOW (adw_window_new ());
  adw_window_set_content (ADW_WINDOW (window), GTK_WIDGET (button));
  gtk_window_set_default_size (window, width, height);
  gtk_widget_set_opacity (GTK_WIDGET (window), 0.0);
  gtk_widget_set_focusable (GTK_WIDGET (window), FALSE);
  gtk_window_present (window);
  drain ();

  dialog = nuvashalauncher_users_skin_menu_new (owner, image, account);
  adw_dialog_present (dialog, GTK_WIDGET (button));
  drain ();
  GtkWidget *content = adw_dialog_get_child (dialog);
  GtkWidget *header = find_header_bar (content);
  graphene_rect_t bounds;
  gint64 deadline = g_get_monotonic_time () + 5 * G_TIME_SPAN_SECOND;
  gboolean header_inside = FALSE;
  g_assert_nonnull (header);

  do
    {
      drain ();
      header_inside = gtk_widget_get_mapped (header) &&
        gtk_widget_get_height (header) > 0 &&
        gtk_widget_compute_bounds (header, GTK_WIDGET (window), &bounds) &&
        bounds.origin.y >= 0 &&
        bounds.origin.y + bounds.size.height <= gtk_widget_get_height (GTK_WIDGET (window));
      if (!header_inside)
        g_usleep (1000);
    }
  while (!header_inside && g_get_monotonic_time () < deadline);

  g_assert_true (header_inside);
  GtkWidget *skin_layout = adw_toolbar_view_get_content (ADW_TOOLBAR_VIEW (content));
  g_assert_cmpint (gtk_orientable_get_orientation (GTK_ORIENTABLE (skin_layout)), ==,
                   GTK_ORIENTATION_HORIZONTAL);
  int minimum_width = 0;
  gtk_widget_measure (skin_layout, GTK_ORIENTATION_HORIZONTAL, -1, &minimum_width,
                      NULL, NULL, NULL);
  g_assert_cmpint (minimum_width, <=, width);
  GtkWidget *empty = find_builder_widget (content, "empty-skins");
  GtkWidget *add = find_builder_widget (content, "add-skin");
  GtkWidget *reset = find_builder_widget (content, "reset");
  g_assert_true (GTK_IS_BUTTON (reset));
  g_assert_cmpint (gtk_widget_get_visible (reset), ==, remote_skin != NULL);
  GtkListView *list = find_skin_list_view (content);
  g_assert_true (ADW_IS_STATUS_PAGE (empty));
  g_assert_true (GTK_IS_BUTTON (add));
  g_assert_nonnull (list);
  g_assert_cmpint (gtk_widget_get_visible (empty), ==, remote_skin == NULL);
  GtkSingleSelection *selection = GTK_SINGLE_SELECTION (gtk_list_view_get_model (list));
  NuvashaLauncherSkinItem *selected = gtk_single_selection_get_selected_item (selection);
  if (remote_skin != NULL)
    {
      GtkDropDown *capes = GTK_DROP_DOWN (find_builder_widget (content, "capes"));
      GtkWidget *preview = find_builder_widget (content, "preview");
      g_assert_cmpuint (gtk_drop_down_get_selected (capes), ==, 1);
      gtk_drop_down_set_selected (capes, 0);
      g_assert_null (g_object_get_data (G_OBJECT (preview), "nuvashalauncher-preview-cape-url"));
      gtk_drop_down_set_selected (capes, 1);

      g_autofree char *name = skin_name_for_url (remote_skin);
      g_assert_nonnull (selected);
      g_signal_emit_by_name (reset, "clicked");
      drain ();
      AdwDialog *alert = adw_window_get_visible_dialog (ADW_WINDOW (window));
      g_assert_true (ADW_IS_ALERT_DIALOG (alert));
      g_assert_cmpstr (adw_alert_dialog_get_default_response (ADW_ALERT_DIALOG (alert)), ==, "cancel");
      g_assert_cmpstr (adw_alert_dialog_get_close_response (ADW_ALERT_DIALOG (alert)), ==, "cancel");
      g_assert_true (adw_dialog_close (alert));
      drain ();
      g_assert_true (gtk_single_selection_get_selected_item (selection) == selected);
      g_assert_cmpstr (nuvashalauncher_skin_item_get_url (selected), ==, remote_skin);
      g_assert_cmpstr (nuvashalauncher_skin_item_get_title (selected), ==, name);
      g_assert_cmpstr (g_object_get_data (G_OBJECT (image), "nuvashalauncher-avatar-url"),
                       ==, remote_skin);
    }
  else
    g_assert_null (selected);
  g_assert_true (adw_dialog_close (dialog));
  drain ();
  while (gtk_widget_get_first_child (GTK_WIDGET (owner->list_box)) != NULL)
    gtk_list_box_remove (owner->list_box,
                         gtk_widget_get_first_child (GTK_WIDGET (owner->list_box)));
  drain ();
  gtk_window_destroy (g_steal_pointer (&window));
  drain ();
  g_clear_object (&owner);
  nuvashalauncher_accounts_flush_sync (accounts, NULL);
  test_secret_store_remove_account ("SkinTest");
  test_secret_store_clear_active ();
  g_assert_cmpuint (criticals, ==, 0);
}

static void
test_skin_dialog_close (gconstpointer remote_skin)
{
  check_skin_dialog (remote_skin, 800, 600);
}

static void
test_skin_dialog_side_by_side (void)
{
  check_skin_dialog ("https://textures.minecraft.net/texture/active", 1040, 680);
}

static GtkWidget *
find_error_label (GtkWidget *widget, const char *diagnostic)
{
  if (GTK_IS_LABEL (widget) && gtk_widget_get_visible (widget) &&
      g_strcmp0 (gtk_label_get_text (GTK_LABEL (widget)), diagnostic) == 0)
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child != NULL;
       child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = find_error_label (child, diagnostic);
      if (found != NULL)
        return found;
    }
  return NULL;
}

static void
test_missing_local_skin_cleans_upload_state (void)
{
  g_autoptr (NuvashaLauncherAccounts) accounts = NULL;
  g_autoptr (NuvashaLauncherAccount) account = NULL;
  g_autoptr (NuvashaLauncherUsersPopover) owner = NULL;
  g_autoptr (GError) error = NULL;
  g_autofree char *root = g_dir_make_tmp ("nuvashalauncher-skin-upload-XXXXXX", NULL);
  g_autofree char *missing = g_build_filename (root, "missing.png", NULL);
  g_autofree char *uri = g_filename_to_uri (missing, NULL, NULL);
  g_autofree char *preview_path = g_build_filename (root, "preview.png", NULL);
  g_autofree char *preview_uri = g_filename_to_uri (preview_path, NULL, NULL);
  g_autoptr (GdkPixbuf) preview = NULL;
  g_autoptr (GtkImage) image = NULL;
  g_autoptr (GtkWindow) window = NULL;
  AdwToastOverlay *toast_overlay;
  GtkButton *anchor;
  AdwDialog *dialog;
  GtkWidget *dialog_child;
  GtkListView *skins;
  GtkSingleSelection *selection;
  GtkCheckButton *slim;
  g_autoptr (NuvashaLauncherSkinItem) target = NULL;
  guint target_idx = GTK_INVALID_LIST_POSITION;

  g_log_set_fatal_mask (NULL, G_LOG_LEVEL_ERROR | G_LOG_LEVEL_CRITICAL);
  g_log_set_always_fatal (G_LOG_LEVEL_ERROR | G_LOG_LEVEL_CRITICAL);

  accounts = nuvashalauncher_accounts_new ();
  account = nuvashalauncher_account_new_offline ("SkinTest", &error);
  g_assert_no_error (error);
  account->avatar_url = g_strdup (preview_uri);
  preview = gdk_pixbuf_new (GDK_COLORSPACE_RGB, TRUE, 8, 1, 1);
  gdk_pixbuf_fill (preview, 0xffffffff);
  g_assert_true (gdk_pixbuf_save (preview, preview_path, "png", &error, NULL));
  g_assert_no_error (error);
  g_assert_true (nuvashalauncher_accounts_add (accounts, account, &error));
  g_assert_no_error (error);
  owner = g_object_ref_sink (nuvashalauncher_users_popover_new (accounts));
  g_hash_table_replace (owner->profile_cache, g_strdup (account->id),
                        g_strdup ("{}"));
  if (account->uuid != NULL)
    g_hash_table_replace (owner->profile_cache, g_strdup (account->uuid),
                          g_strdup ("{}"));
  image = GTK_IMAGE (g_object_ref_sink (gtk_image_new ()));
  toast_overlay = ADW_TOAST_OVERLAY (adw_toast_overlay_new ());
  anchor = GTK_BUTTON (gtk_button_new_with_label ("anchor"));
  adw_toast_overlay_set_child (toast_overlay, GTK_WIDGET (anchor));
  nuvashalauncher_users_popover_set_toast_overlay (owner, GTK_WIDGET (toast_overlay));
  window = GTK_WINDOW (gtk_window_new ());
  gtk_window_set_child (window, GTK_WIDGET (toast_overlay));
  gtk_widget_set_opacity (GTK_WIDGET (window), 0.0);
  gtk_widget_set_focusable (GTK_WIDGET (window), FALSE);
  gtk_window_present (window);
  drain ();
  account->access_token = g_strdup ("local-test-token");
  account->expires_at = G_MAXINT64;
  dialog = nuvashalauncher_users_skin_menu_new (owner, image, account);
  adw_dialog_present (dialog, GTK_WIDGET (anchor));
  drain ();
  dialog_child = adw_dialog_get_child (dialog);
  drain ();
  skins = find_skin_list_view (dialog_child);
  slim = GTK_CHECK_BUTTON (find_builder_widget (dialog_child, "slim-model"));
  g_assert_nonnull (skins);
  g_assert_nonnull (slim);
  selection = GTK_SINGLE_SELECTION (gtk_list_view_get_model (skins));
  g_assert_nonnull (selection);

  for (guint i = 0; i < g_list_model_get_n_items (G_LIST_MODEL (selection)); i++)
    {
      g_autoptr (NuvashaLauncherSkinItem) item =
        g_list_model_get_item (G_LIST_MODEL (selection), i);
      if (g_strcmp0 (nuvashalauncher_skin_item_get_url (item), preview_uri) == 0)
        {
          target_idx = i;
          target = g_steal_pointer (&item);
          break;
        }
    }
  g_assert_nonnull (target);
  g_assert_cmpuint (target_idx, !=, GTK_INVALID_LIST_POSITION);
  gtk_single_selection_set_selected (selection, target_idx);
  nuvashalauncher_skin_item_set_url (target, uri);
  gtk_check_button_set_active (slim, TRUE);

  g_assert_false (nuvashalauncher_skin_service_background_work_active ());
  g_assert_true (adw_dialog_close (dialog));
  while (nuvashalauncher_skin_service_background_work_active ())
    g_main_context_iteration (NULL, TRUE);
  drain ();
  g_assert_nonnull (find_error_label (
    GTK_WIDGET (toast_overlay),
    "The file or folder was not found. Check its location."));
  g_assert_false (nuvashalauncher_skin_service_background_work_active ());
  drain ();
  gtk_window_destroy (g_steal_pointer (&window));
  drain ();
  nuvashalauncher_accounts_flush_sync (accounts, NULL);
  test_secret_store_remove_account ("SkinTest");
  test_secret_store_clear_active ();
  g_remove (preview_path);
  g_rmdir (root);
}

static void
test_software_preview (void)
{
  g_autoptr (NuvashaLauncherSkinView) view = g_object_ref_sink (
    g_object_new (NUVASHALAUNCHER_TYPE_SKIN_VIEW, NULL));
  view->software_fallback = TRUE;
  g_assert_null (nuvashalauncher_skin_view_render_software (view, 64, 64));

  /* A transparent column marks a slim arm. Classic conversion fills
   * it from the last real column and preserves the translucent overlay. */
  guchar pixels[64 * 64 * 4];
  for (gsize i = 0; i < sizeof pixels; i += 4)
    {
      pixels[i] = 200;
      pixels[i + 1] = 80;
      pixels[i + 2] = 20;
      pixels[i + 3] = 150;
    }
  memset (&pixels[(20 * 64 + 55) * 4], 0, 4);
  g_autoptr (GBytes) bytes = g_bytes_new (pixels, sizeof pixels);
  g_autoptr (GdkTexture) atlas =
    gdk_memory_texture_new (64, 64, GDK_MEMORY_R8G8B8A8, bytes, 64 * 4);
  nuvashalauncher_skin_view_set_skin (view, atlas);
  g_assert_cmpuint (view->sw_skin_pixels[(20 * 64 + 55) * 4], ==, 200);
  g_assert_cmpuint (view->sw_skin_pixels[3], ==, 255);
  g_assert_cmpuint (view->sw_skin_pixels[40 * 4 + 3], ==, 150);

  g_autoptr (GBytes) png = gdk_texture_save_to_png_bytes (atlas);
  g_autoptr (GBytes) classic = nuvashalauncher_skin_prepare_classic_upload (png);
  g_autoptr (GdkTexture) decoded = gdk_texture_new_from_bytes (classic, NULL);
  g_assert_nonnull (decoded);
  g_autoptr (GdkTextureDownloader) reader = gdk_texture_downloader_new (decoded);
  gdk_texture_downloader_set_format (reader, GDK_MEMORY_R8G8B8A8);
  gdk_texture_downloader_download_into (reader, pixels, 64 * 4);
  g_assert_cmpmem (pixels, sizeof pixels, view->sw_skin_pixels, sizeof pixels);
  g_autoptr (GBytes) repeated = nuvashalauncher_skin_prepare_classic_upload (classic);
  g_assert_true (g_bytes_equal (classic, repeated));

  g_assert_null (nuvashalauncher_skin_view_render_software (view, 0, 100));
  g_autoptr (GdkTexture) frame = nuvashalauncher_skin_view_render_software (view, 96, 96);
  g_assert_nonnull (frame);
  guint visible = 0;
  for (guint i = 0; i < 96 * 96; i++)
    visible += view->sw_color_buf[4 * i + 3] != 0;
  g_assert_cmpuint (visible, >, 100);
  g_assert_cmpuint (visible, <, 96 * 96);
  g_assert_cmpuint (view->cape_vertex_count, ==, 0);

  nuvashalauncher_skin_view_set_slim (view, TRUE);
  g_assert_cmpuint (view->sw_skin_pixels[(20 * 64 + 55) * 4], ==, 0);
  g_autoptr (GdkTexture) legacy =
    gdk_memory_texture_new (64, 32, GDK_MEMORY_R8G8B8A8, bytes, 64 * 4);
  nuvashalauncher_skin_view_set_cape (view, legacy);
  g_autoptr (GdkTexture) smaller = nuvashalauncher_skin_view_render_software (view, 64, 64);
  g_assert_cmpint (gdk_texture_get_width (smaller), ==, 64);
  g_assert_cmpuint (view->cape_vertex_count, >, 0);
  nuvashalauncher_skin_view_set_cape (view, NULL);
  nuvashalauncher_skin_view_set_skin (view, legacy);
  g_assert_cmpint (view->sw_skin_h, ==, 64);
  g_assert_cmpuint (view->sw_skin_pixels[(52 * 64 + 20) * 4], ==, 200);
  nuvashalauncher_skin_view_set_skin (view, NULL);
  g_assert_null (nuvashalauncher_skin_view_render_software (view, 64, 64));
}

int
main (int argc, char **argv)
{
  g_setenv ("NUVASHALAUNCHER_TEST_SECRET_STORE", "1", TRUE);
  g_setenv ("NUVASHALAUNCHER_TEST_NO_NETWORK", "1", TRUE);
  g_test_init (&argc, &argv, NULL);
  g_test_log_set_fatal_handler (test_broadway_fatal_handler, NULL);
  if (!gtk_init_check ())
    return 77;
  g_autoptr (GtkCssProvider) stylesheet = gtk_css_provider_new ();
  gtk_css_provider_load_from_resource (
    stylesheet, "/io/github/nuvashalauncher/nuvashalauncher/nuvashalauncher.css");
  gtk_style_context_add_provider_for_display (
    gdk_display_get_default (), GTK_STYLE_PROVIDER (stylesheet),
    GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  g_log_set_writer_func (count_criticals, NULL, NULL);
  g_test_add_func ("/skin-dialog/software-preview", test_software_preview);
  g_test_add_data_func ("/skin-dialog/close", NULL, test_skin_dialog_close);
  g_test_add_data_func ("/skin-dialog/active-skin", "https://textures.minecraft.net/texture/active",
                        test_skin_dialog_close);
  g_test_add_func ("/skin-dialog/side-by-side", test_skin_dialog_side_by_side);
  g_test_add_func ("/skin-dialog/missing-local-upload",
                   test_missing_local_skin_cleans_upload_state);
  return g_test_run ();
}
