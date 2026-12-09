/* SPDX-License-Identifier: GPL-3.0-only */
#define _XOPEN_SOURCE 700
#include <gio/gio.h>
#include <libsoup/soup.h>
#include <stdlib.h>
#include <sys/stat.h>

static void
serve_file (SoupServer *server G_GNUC_UNUSED, SoupServerMessage *message,
            const char *path, GHashTable *query G_GNUC_UNUSED, gpointer user_data)
{
  GFile *root = user_data;
  const char *method = soup_server_message_get_method (message);
  if (!g_str_equal (method, SOUP_METHOD_GET) && !g_str_equal (method, SOUP_METHOD_HEAD))
    {
      soup_message_headers_replace (soup_server_message_get_response_headers (message),
                                    "Allow", "GET, HEAD");
      soup_server_message_set_status (message, SOUP_STATUS_METHOD_NOT_ALLOWED, NULL);
      return;
    }

  while (*path == '/')
    path++;
  const char *root_path = g_file_peek_path (root);
  g_autofree char *file = g_build_filename (root_path, *path ? path : "index.html", NULL);
  g_autofree char *resolved = realpath (file, NULL);
  if (resolved == NULL)
    {
      soup_server_message_set_status (message, SOUP_STATUS_NOT_FOUND, NULL);
      return;
    }

  g_autoptr (GFile) target = g_file_new_for_path (resolved);
  struct stat info;
  if (!g_file_has_prefix (target, root) || stat (resolved, &info) != 0 || !S_ISREG (info.st_mode))
    {
      soup_server_message_set_status (message, SOUP_STATUS_NOT_FOUND, NULL);
      return;
    }

  g_autoptr (GMappedFile) contents = g_mapped_file_new (resolved, FALSE, NULL);
  if (contents == NULL)
    {
      soup_server_message_set_status (message, SOUP_STATUS_NOT_FOUND, NULL);
      return;
    }

  g_autofree char *type = g_content_type_guess (resolved, NULL, 0, NULL);
  g_autofree char *mime = type != NULL ? g_content_type_get_mime_type (type) : NULL;
  SoupMessageHeaders *headers = soup_server_message_get_response_headers (message);
  soup_message_headers_set_content_type (headers,
                                         mime != NULL ? mime : "application/octet-stream",
                                         NULL);
  g_autoptr (GBytes) bytes = g_mapped_file_get_bytes (contents);
  soup_message_body_append_bytes (soup_server_message_get_response_body (message), bytes);
  soup_server_message_set_status (message, SOUP_STATUS_OK, NULL);
}

int
main (int argc, char **argv)
{
  if (argc != 2)
    {
      g_printerr ("Usage: %s directory\n", argv[0]);
      return EXIT_FAILURE;
    }

  g_autofree char *path = realpath (argv[1], NULL);
  if (path == NULL || !g_file_test (path, G_FILE_TEST_IS_DIR))
    {
      g_printerr ("Cannot serve directory %s\n", argv[1]);
      return EXIT_FAILURE;
    }

  g_autoptr (GFile) root = g_file_new_for_path (path);
  g_autoptr (SoupServer) server = soup_server_new (NULL, NULL);
  g_autoptr (GError) error = NULL;
  soup_server_add_handler (server, NULL, serve_file, root, NULL);
  if (!soup_server_listen_local (server, 8000, 0, &error))
    {
      g_printerr ("%s\n", error->message);
      return EXIT_FAILURE;
    }
  g_print ("Serving %s at http://localhost:8000/\n", path);

  g_autoptr (GMainLoop) loop = g_main_loop_new (NULL, FALSE);
  g_main_loop_run (loop);
  return EXIT_SUCCESS;
}
