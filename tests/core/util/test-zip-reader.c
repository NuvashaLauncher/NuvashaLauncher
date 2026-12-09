/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#define _GNU_SOURCE
#include "util/zip-reader.h"
#include "util/fs.h"

#include <archive.h>
#include <archive_entry.h>
#include <glib/gstdio.h>
#include <string.h>

static char *
create_zip_with_entries (const char *dir,
                         const char *filename,
                         const char * const *names,
                         const char * const *contents,
                         gsize count,
                         gboolean compress)
{
  char *path = g_build_filename (dir, filename, NULL);
  struct archive *a = archive_write_new ();

  g_assert_nonnull (a);
  g_assert_cmpint (archive_write_set_format_zip (a), ==, ARCHIVE_OK);
  if (!compress)
    g_assert_cmpint (archive_write_set_options (a, "zip:compression=store"), ==, ARCHIVE_OK);
  g_assert_cmpint (archive_write_open_filename (a, path), ==, ARCHIVE_OK);

  for (gsize i = 0; i < count; i++)
    {
      struct archive_entry *entry = archive_entry_new ();
      gsize len = strlen (contents[i]);

      archive_entry_set_pathname (entry, names[i]);
      archive_entry_set_size (entry, (la_int64_t) len);
      archive_entry_set_filetype (entry, AE_IFREG);
      archive_entry_set_perm (entry, 0644);
      g_assert_cmpint (archive_write_header (a, entry), ==, ARCHIVE_OK);
      g_assert_cmpint (archive_write_data (a, contents[i], len), ==, (la_ssize_t) len);
      archive_entry_free (entry);
    }

  g_assert_cmpint (archive_write_close (a), ==, ARCHIVE_OK);
  archive_write_free (a);
  return path;
}

static void
test_read_store_and_deflate (void)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *tmp = g_dir_make_tmp ("nuvasha-zip-XXXXXX", &error);
  g_assert_no_error (error);

  const char *names[] = { "hello.txt", "nested/data.json" };
  const char *contents[] = { "Hello Nuvasha!", "{\"ok\":true,\"pad\":\"aaaaaaaaaaaaaaaaaaaa\"}" };

  for (int compress = 0; compress <= 1; compress++)
    {
      g_autofree char *zip_path = create_zip_with_entries (
        tmp, compress ? "deflate.zip" : "store.zip", names, contents, 2, compress != 0);
      g_autoptr (NuvashaLauncherZipReader) reader =
        nuvashalauncher_zip_reader_open (zip_path, 64, &error);
      g_assert_no_error (error);
      g_assert_nonnull (reader);

      g_assert_true (nuvashalauncher_zip_reader_has_entry (reader, "hello.txt"));
      g_assert_true (nuvashalauncher_zip_reader_has_entry (reader, "nested/data.json"));
      g_assert_false (nuvashalauncher_zip_reader_has_entry (reader, "missing.txt"));

      g_autoptr (GBytes) b1 =
        nuvashalauncher_zip_reader_read_entry_bytes (reader, "hello.txt", 1024, &error);
      g_assert_no_error (error);
      g_assert_nonnull (b1);
      g_assert_cmpuint (g_bytes_get_size (b1), ==, strlen (contents[0]));
      g_assert_cmpmem (g_bytes_get_data (b1, NULL), g_bytes_get_size (b1),
                       contents[0], strlen (contents[0]));

      g_autoptr (GByteArray) b2 =
        nuvashalauncher_zip_reader_read_entry (reader, "nested/data.json", 1024, &error);
      g_assert_no_error (error);
      g_assert_nonnull (b2);
      g_assert_cmpuint (b2->len, ==, strlen (contents[1]));
      g_assert_cmpmem (b2->data, b2->len, contents[1], strlen (contents[1]));

      /* Exceeding max_size must fail with TOO_LARGE. */
      g_autoptr (GBytes) too_big =
        nuvashalauncher_zip_reader_read_entry_bytes (reader, "hello.txt", 4, &error);
      g_assert_null (too_big);
      g_assert_error (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_TOO_LARGE);
      g_clear_error (&error);

      /* Missing entry must fail with NOT_FOUND. */
      g_autoptr (GBytes) missing =
        nuvashalauncher_zip_reader_read_entry_bytes (reader, "nope.txt", 1024, &error);
      g_assert_null (missing);
      g_assert_error (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_NOT_FOUND);
      g_clear_error (&error);
    }

  nuvashalauncher_fs_remove_tree (tmp);
}

static void
test_rejects_corrupted_crc (void)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *tmp = g_dir_make_tmp ("nuvasha-zip-crc-XXXXXX", &error);
  g_assert_no_error (error);

  const char *names[] = { "payload.txt" };
  const char *contents[] = { "CRC32_MUST_MATCH_THIS_EXACT_PAYLOAD" };
  g_autofree char *zip_path = create_zip_with_entries (tmp, "crc.zip", names, contents, 1, FALSE);

  /* Corrupt one byte of the stored payload without updating the ZIP CRC-32. */
  g_autofree char *raw = NULL;
  gsize len = 0;
  g_assert_true (g_file_get_contents (zip_path, &raw, &len, &error));
  g_assert_no_error (error);

  char *hit = memmem (raw, len, "CRC32_MUST_MATCH", 16);
  g_assert_nonnull (hit);
  hit[0] ^= 0xFF;
  g_assert_true (g_file_set_contents (zip_path, raw, (gssize) len, &error));
  g_assert_no_error (error);

  g_autoptr (NuvashaLauncherZipReader) reader =
    nuvashalauncher_zip_reader_open (zip_path, 64, &error);
  g_assert_no_error (error);
  g_assert_nonnull (reader);

  g_autoptr (GBytes) corrupted =
    nuvashalauncher_zip_reader_read_entry_bytes (reader, "payload.txt", 1024, &error);
  g_assert_null (corrupted);
  g_assert_error (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_INVALID);
  g_clear_error (&error);

  nuvashalauncher_fs_remove_tree (tmp);
}

static GBytes *
passthrough_transform (GBytes *existing, gpointer user_data G_GNUC_UNUSED, GError **error G_GNUC_UNUSED)
{
  return existing != NULL ? g_bytes_ref (existing) : g_bytes_new_static ("new", 3);
}

static void
test_rejects_traversal_and_nul_filename (void)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *tmp = g_dir_make_tmp ("nuvasha-zip-sec-XXXXXX", &error);
  g_assert_no_error (error);

  /* Transform refuses archives containing traversal entries. */
  const char *names[] = { "safe.txt", "../escape.txt" };
  const char *contents[] = { "ok", "bad" };
  g_autofree char *zip_path = create_zip_with_entries (tmp, "trav.zip", names, contents, 2, FALSE);

  g_assert_false (nuvashalauncher_zip_transform_entry (
    zip_path, "safe.txt", 1024, 64, passthrough_transform, NULL, &error));
  g_assert_error (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_INVALID);
  g_clear_error (&error);

  /* Inject an embedded NUL into a central directory filename and verify open() rejects it. */
  const char *nul_names[] = { "abcXdef.txt" };
  const char *nul_contents[] = { "hidden" };
  g_autofree char *nul_zip = create_zip_with_entries (tmp, "nul.zip", nul_names, nul_contents, 1, FALSE);
  g_autofree char *raw = NULL;
  gsize len = 0;
  g_assert_true (g_file_get_contents (nul_zip, &raw, &len, &error));
  g_assert_no_error (error);

  char *p = raw;
  gsize rem = len;
  while ((p = memmem (p, rem, "abcXdef.txt", 11)) != NULL)
    {
      p[3] = '\0';
      p += 11;
      rem = len - (gsize) (p - raw);
    }
  g_assert_true (g_file_set_contents (nul_zip, raw, (gssize) len, &error));
  g_assert_no_error (error);

  g_autoptr (NuvashaLauncherZipReader) nul_reader =
    nuvashalauncher_zip_reader_open (nul_zip, 64, &error);
  g_assert_null (nul_reader);
  g_assert_error (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_INVALID);
  g_clear_error (&error);

  nuvashalauncher_fs_remove_tree (tmp);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/core/zip-reader/store-and-deflate", test_read_store_and_deflate);
  g_test_add_func ("/core/zip-reader/corrupted-crc", test_rejects_corrupted_crc);
  g_test_add_func ("/core/zip-reader/traversal-and-nul", test_rejects_traversal_and_nul_filename);
  return g_test_run ();
}
