#define _GNU_SOURCE

/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "util/fs.h"

#include <fcntl.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <unistd.h>

static void
test_merge_owned_files (const char *root)
{
  g_autofree char *stage = g_build_filename (root, "stage", NULL);
  g_autofree char *live = g_build_filename (root, "live", NULL);
  g_assert_cmpint (g_mkdir (stage, 0700), ==, 0);
  g_assert_cmpint (g_mkdir (live, 0700), ==, 0);
  g_autoptr (GFile) src = g_file_new_for_path (stage);
  g_autoptr (GFile) dst = g_file_new_for_path (live);
  g_autofree char *incoming = g_build_filename (stage, "settings", NULL);
  g_autofree char *current = g_build_filename (live, "settings", NULL);
  g_assert_true (g_file_set_contents (incoming, "replacement", -1, NULL));
  g_assert_true (g_file_set_contents (current, "original", -1, NULL));
  g_autoptr (GPtrArray) owned = g_ptr_array_new ();
  g_autoptr (GError) error = NULL;
  g_assert_false (nuvashalauncher_fs_merge_owned_files (src, dst, owned, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS);
  g_clear_error (&error);
  g_autofree char *contents = NULL;
  g_assert_true (g_file_get_contents (current, &contents, NULL, NULL));
  g_assert_cmpstr (contents, ==, "original");
  g_clear_pointer (&contents, g_free);

  g_ptr_array_add (owned, (gpointer) "settings");
  g_assert_true (nuvashalauncher_fs_merge_owned_files (src, dst, owned, &error));
  g_assert_true (g_file_get_contents (current, &contents, NULL, NULL));
  g_assert_cmpstr (contents, ==, "replacement");

  g_assert_cmpint (g_unlink (current), ==, 0);
  g_assert_cmpint (symlink ("../outside", current), ==, 0);
  g_assert_false (nuvashalauncher_fs_merge_owned_files (src, dst, owned, &error));
  g_assert_true (g_file_test (current, G_FILE_TEST_IS_SYMLINK));
  nuvashalauncher_fs_remove_tree (stage);
  nuvashalauncher_fs_remove_tree (live);
}

int
main (void)
{
  g_autofree char *root = g_dir_make_tmp ("nuvashalauncher-fs-XXXXXX", NULL);
  g_autofree char *outside = g_build_filename (root, "outside", NULL);
  g_autofree char *link = g_build_filename (root, "link", NULL);
  g_autofree char *contents = NULL;
  g_autoptr (GError) error = NULL;
  gsize length = 0;
  int fd;

  g_assert_true (nuvashalauncher_fs_archive_path_is_safe ("world/region/"));
  g_assert_true (nuvashalauncher_fs_archive_path_is_safe ("jdk/bin/java"));
  const char *invalid[] = { "", "/root", "a//b", "a/./b", "a/../b", "..", "a\\b" };
  for (guint i = 0; i < G_N_ELEMENTS (invalid); i++)
    {
      g_assert_false (nuvashalauncher_fs_archive_path_is_safe (invalid[i]));
      g_assert_false (nuvashalauncher_fs_relative_path_is_safe (invalid[i]));
    }
  g_assert_false (nuvashalauncher_fs_relative_path_is_safe ("world/region/"));
  g_assert_true (nuvashalauncher_fs_relative_path_is_safe ("world/region"));
  g_assert_false (nuvashalauncher_fs_archive_path_is_safe ("world//"));
  g_assert_false (nuvashalauncher_fs_make_directory_tree_nofollow (root, "world/", 0755, &error));
  g_clear_error (&error);

  g_assert_nonnull (root);
  g_assert_true (g_file_set_contents (outside, "outside", -1, NULL));
  g_assert_cmpint (symlink (outside, link), ==, 0);
  test_merge_owned_files (root);

  fd = nuvashalauncher_fs_open_file_nofollow (root, "link", O_RDONLY, 0755, 0644,
                                  &error);
  g_assert_cmpint (fd, ==, -1);
  g_assert_nonnull (error);
  g_clear_error (&error);

  g_assert_false (nuvashalauncher_fs_make_directory_tree_nofollow (root, "link/deep",
                                                        0755, &error));
  g_clear_error (&error);

  g_assert_true (nuvashalauncher_fs_get_contents_within (outside, 64, &contents, &length,
                                             &error));
  g_assert_cmpuint (length, ==, 7);
  g_assert_cmpstr (contents, ==, "outside");
  g_clear_pointer (&contents, g_free);

  {
    g_autoptr (GCancellable) cancel = g_cancellable_new ();
    gint64 mtime = 0;
    struct stat metadata;
    g_assert_cmpint (stat (outside, &metadata), ==, 0);
    g_assert_true (nuvashalauncher_fs_get_contents_within_full (
      outside, 7, &contents, &length, &mtime, cancel, &error));
    g_assert_cmpint (mtime, ==, metadata.st_mtime);
    g_assert_cmpstr (contents, ==, "outside");
    g_clear_pointer (&contents, g_free);

    g_autofree char *large = g_build_filename (root, "large", NULL);
    const gsize size = 64 * 1024 + 1;
    g_autofree char *payload = g_strnfill (size, 'x');
    g_assert_true (g_file_set_contents (large, payload, -1, &error));
    g_assert_true (nuvashalauncher_fs_get_contents_within_full (
      large, size, &contents, &length, NULL, cancel, &error));
    g_assert_cmpuint (length, ==, size);
    g_assert_cmpstr (contents, ==, payload);
    g_clear_pointer (&contents, g_free);
    g_assert_cmpint (g_remove (large), ==, 0);

    g_cancellable_cancel (cancel);
    g_assert_false (nuvashalauncher_fs_get_contents_within_full (
      outside, 7, &contents, &length, &mtime, cancel, &error));
    g_assert_error (error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
    g_clear_error (&error);
    g_assert_null (contents);
    g_assert_cmpuint (length, ==, 0);
    g_assert_cmpint (mtime, ==, 0);
  }

  g_assert_false (nuvashalauncher_fs_get_contents_within (outside, 3, &contents, &length,
                                              &error));
  g_assert_nonnull (error);
  g_clear_error (&error);
  g_assert_false (nuvashalauncher_fs_directory_is_real (link));
  g_assert_true (nuvashalauncher_fs_directory_is_real (root));

  {
    g_autofree char *double_slash = g_strconcat (root, "//link", NULL);
    g_autofree char *parent_escape = g_strconcat (root, "/..", NULL);

    g_assert_false (nuvashalauncher_fs_directory_is_real (double_slash));
    g_assert_false (nuvashalauncher_fs_directory_is_real (parent_escape));
    g_assert_cmpint (nuvashalauncher_fs_open_directory_nofollow (double_slash, &error),
                     ==, -1);
    g_clear_error (&error);
    g_assert_cmpint (nuvashalauncher_fs_open_directory_nofollow (parent_escape, &error),
                     ==, -1);
    g_clear_error (&error);
    g_assert_cmpint (nuvashalauncher_fs_open_file_nofollow (root, "", O_RDONLY, 0755,
                                                0644, &error),
                     ==, -1);
    g_clear_error (&error);
    g_assert_cmpint (nuvashalauncher_fs_open_file_nofollow (root, "../outside", O_RDONLY,
                                                0755, 0644, &error),
                     ==, -1);
    g_clear_error (&error);
  }

  {
    int directory_fd = nuvashalauncher_fs_open_directory_nofollow (root, &error);
    g_assert_cmpint (directory_fd, >=, 0);
    g_assert_true (nuvashalauncher_fs_unlink_at (directory_fd, "link", &error));
    g_assert_cmpint (symlink (outside, link), ==, 0);
  test_merge_owned_files (root);
    g_assert_true (nuvashalauncher_fs_rename_at (directory_fd, "link", "renamed",
                                     &error));
    g_assert_true (nuvashalauncher_fs_unlink_at (directory_fd, "renamed", &error));
    close (directory_fd);
  }

  /* Additional tests for nuvashalauncher_fs functions */
  {
    g_autofree char *test_dir = g_build_filename (root, "nested", "dir", NULL);
    g_autofree char *file_path = g_build_filename (test_dir, "test.txt", NULL);
    g_autofree char *read_buf = NULL;
    gsize read_len = 0;

    g_assert_true (nuvashalauncher_fs_make_directory (test_dir, 0755, &error));
    g_assert_no_error (error);

    g_assert_true (nuvashalauncher_fs_replace_contents (file_path, "hello fs", 8, 0644, &error));
    g_assert_no_error (error);

    g_assert_true (nuvashalauncher_fs_get_contents_within (file_path, 1024, &read_buf, &read_len, &error));
    g_assert_no_error (error);
    g_assert_cmpuint (read_len, ==, 8);
    g_assert_cmpstr (read_buf, ==, "hello fs");
    g_clear_pointer (&read_buf, g_free);

    /* Test nuvashalauncher_fs_unlink and rename */
    g_autofree char *renamed_path = g_build_filename (test_dir, "renamed.txt", NULL);
    g_assert_true (nuvashalauncher_fs_rename (file_path, renamed_path, &error));
    g_assert_no_error (error);
    g_assert_true (g_file_test (renamed_path, G_FILE_TEST_EXISTS));
    g_assert_false (g_file_test (file_path, G_FILE_TEST_EXISTS));

    g_assert_true (nuvashalauncher_fs_unlink (renamed_path, &error));
    g_assert_no_error (error);
    g_assert_false (g_file_test (renamed_path, G_FILE_TEST_EXISTS));

    /* Test error paths */
    g_assert_false (nuvashalauncher_fs_get_contents_within (NULL, 10, &read_buf, NULL, &error));
    g_assert_nonnull (error);
    g_clear_error (&error);

    g_assert_false (nuvashalauncher_fs_get_contents_within (renamed_path, -1, &read_buf, NULL, &error));
    g_assert_nonnull (error);
    g_clear_error (&error);
  }

  /* Tests for FICLONE helpers */
  {
    g_autofree char *source_path = g_build_filename (root, "clone-src.txt", NULL);
    g_autofree char *target_path = g_build_filename (root, "clone-dst.txt", NULL);
    g_autofree char *target_excl = g_build_filename (root, "clone-excl.txt", NULL);
    g_autofree char *clone_content = NULL;
    gsize clone_len = 0;
    int src_fd = -1;
    int dst_fd = -1;

    /* Invalid arguments */
    g_assert_false (nuvashalauncher_fs_try_clone_fd (-1, -1));
    g_assert_false (nuvashalauncher_fs_try_clone_path (NULL, NULL, FALSE));
    g_assert_false (nuvashalauncher_fs_try_clone_path (source_path, NULL, FALSE));
    g_assert_false (nuvashalauncher_fs_try_clone_path (NULL, target_path, FALSE));
    g_assert_false (nuvashalauncher_fs_try_clone_path ("/nonexistent/path/for/clone", target_path, FALSE));

    /* Create source file */
    g_assert_true (nuvashalauncher_fs_replace_contents (source_path, "FICLONE test payload 12345", 26, 0644, &error));
    g_assert_no_error (error);

    src_fd = open (source_path, O_RDONLY | O_CLOEXEC);
    g_assert_cmpint (src_fd, >=, 0);
    g_assert_false (nuvashalauncher_fs_try_clone_fd (src_fd, -1));
    g_assert_false (nuvashalauncher_fs_try_clone_fd (-1, src_fd));

    dst_fd = open (target_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    g_assert_cmpint (dst_fd, >=, 0);
    /* Valid FDs: clone may succeed or fail depending on filesystem FICLONE support */
    nuvashalauncher_fs_try_clone_fd (src_fd, dst_fd);
    close (dst_fd);
    close (src_fd);
    nuvashalauncher_fs_unlink (target_path, NULL);

    /* Test try_clone_path */
    if (nuvashalauncher_fs_try_clone_path (source_path, target_path, FALSE))
      {
        g_assert_true (g_file_test (target_path, G_FILE_TEST_EXISTS));
        g_assert_true (nuvashalauncher_fs_get_contents_within (target_path, 1024, &clone_content, &clone_len, &error));
        g_assert_no_error (error);
        g_assert_cmpstr (clone_content, ==, "FICLONE test payload 12345");
        g_clear_pointer (&clone_content, g_free);
      }
    else
      {
        /* When filesystem doesn't support FICLONE, target must be cleaned up */
        g_assert_false (g_file_test (target_path, G_FILE_TEST_EXISTS));
      }

    /* Test exclusive clone: when destination exists and exclusive is TRUE, must fail */
    g_assert_true (nuvashalauncher_fs_replace_contents (target_excl, "existing target", 15, 0644, &error));
    g_assert_no_error (error);
    g_assert_false (nuvashalauncher_fs_try_clone_path (source_path, target_excl, TRUE));
    /* Destination content must remain untouched */
    g_assert_true (nuvashalauncher_fs_get_contents_within (target_excl, 1024, &clone_content, &clone_len, &error));
    g_assert_no_error (error);
    g_assert_cmpstr (clone_content, ==, "existing target");
    g_clear_pointer (&clone_content, g_free);
    nuvashalauncher_fs_unlink (target_excl, NULL);

    nuvashalauncher_fs_unlink (source_path, NULL);
    nuvashalauncher_fs_unlink (target_path, NULL);
  }

  nuvashalauncher_fs_remove_tree (root);
  g_print ("ok - filesystem nofollow and bounds checks\n");
  return 0;
}
