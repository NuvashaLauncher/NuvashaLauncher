#define _GNU_SOURCE

/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Archive and jar utilities used by loader installation. */

#include "loaders.h"
#include "loaders-private.h"
#include "util/fs.h"
#include "modpack/modpack.h"

#include <archive.h>
#include <fcntl.h>
#include <unistd.h>
#include <archive_entry.h>
#include <errno.h>
#include <glib/gstdio.h>
#include <json-glib/json-glib.h>
#include <string.h>

#define MAX_INSTALLER_ENTRY_SIZE (128ULL * 1024ULL * 1024ULL)

/* ---------------------------------------------------------- *
 * The installer of a loader that publishes one
 * ---------------------------------------------------------- */

/* NeoForge and Forge publish no version document to fetch: they publish a
 * jar, the installer, which carries a profile saying which processors turn
 * the client jar of a Minecraft version into the client jar of the loader,
 * and the document the game is then run with.
 *
 * An install is that profile followed one processor at a time, with a Java
 * to run them with and no window anywhere: every processor is a tool that
 * reads files and writes files, which is why the GUI of their own
 * installers is not needed here. What the processors produce is kept, so
 * the next launch of the same instance has nothing to do. */

void
nuvashalauncher_loader_install_free (NuvashaLauncherLoaderInstall *install)
{
  if (install == NULL)
    return;

  g_clear_object (&install->description);
  g_free (install->client_jar);
  g_free (install);
}

gboolean
nuvashalauncher_loader_ensure_directory (const char *path, GError **error)
{
  g_autoptr (GError) local_error = NULL;
  if (nuvashalauncher_fs_make_directory (path, 0755, &local_error))
    return TRUE;

  g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR, NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER,
               "the directory \"%s\" cannot be made: %s", path,
               local_error->message);

  return FALSE;
}

/* Writes an extracted installer file beside its destination and publishes
 * it only after the complete byte stream is durable. A failed processor or
 * interrupted process therefore cannot leave a half-written library. */
gboolean
nuvashalauncher_loader_write_install_file (const char *path, const void *data, gsize size,
                    GError **error)
{
  return nuvashalauncher_fs_replace_contents (path, data, (gssize) size, 0644, error);
}

/* Read @entry from the installer JAR at @path. */
GBytes *
nuvashalauncher_loader_read_zip_entry (const char *path, const char *entry, GError **error)
{
  struct archive *archive = NULL;
  struct archive_entry *header = NULL;
  GByteArray *bytes = NULL;
  g_autofree char *archive_message = NULL;
  int status = ARCHIVE_EOF;

  archive = archive_read_new ();

  int fd = open (path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
  if (fd < 0)
    {
      int saved_errno = errno;
      g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR, NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER,
                   "cannot open \"%s\": %s", path, g_strerror (saved_errno));
      archive_read_free (archive);
      return NULL;
    }

  archive_read_support_filter_all (archive);
  if (archive_read_support_format_zip (archive) != ARCHIVE_OK ||
      archive_read_open_fd (archive, fd, 65536) != ARCHIVE_OK)
    {
      g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR, NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER,
                   "the installer at \"%s\" cannot be read: %s", path,
                   archive_error_string (archive));
      close (fd);
      archive_read_free (archive);
      return NULL;
    }

  while ((status = archive_read_next_header (archive, &header)) == ARCHIVE_OK ||
         status == ARCHIVE_WARN)
    {
      const char *name = NULL;

      if (archive_entry_filetype (header) != AE_IFREG)
        continue;

      name = archive_entry_pathname (header);

      if (name == NULL || !g_str_equal (name, entry))
        continue;

      if (archive_entry_size_is_set (header) &&
          archive_entry_size (header) > (la_int64_t) MAX_INSTALLER_ENTRY_SIZE)
        {
          g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR,
                       NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER,
                       "the \"%s\" of the installer is too large", entry);
          break;
        }

      bytes = g_byte_array_new ();

      for (;;)
        {
          const void *block = NULL;
          size_t size = 0;
          la_int64_t offset = 0;
           int read_status =
             archive_read_data_block (archive, &block, &size, &offset);

           if (read_status == ARCHIVE_EOF)
             break;

           if (read_status != ARCHIVE_OK)
            {
              g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR,
                           NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER,
                           "the \"%s\" of the installer cannot be read: %s",
                           entry, archive_error_string (archive));
              g_byte_array_unref (bytes);
              bytes = NULL;
              break;
            }

          if ((guint64) bytes->len > MAX_INSTALLER_ENTRY_SIZE ||
              (guint64) size > MAX_INSTALLER_ENTRY_SIZE - (guint64) bytes->len)
            {
              g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR,
                           NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER,
                           "the \"%s\" of the installer is too large", entry);
              g_byte_array_unref (bytes);
              bytes = NULL;
              break;
            }

          g_byte_array_append (bytes, block, size);
        }

      break;
    }

  if (status != ARCHIVE_EOF)
    archive_message = g_strdup (archive_error_string (archive));

  archive_read_close (archive);
  close (fd);
  fd = -1;
  archive_read_free (archive);

  if (bytes == NULL && error != NULL && *error == NULL)
    {
      if (status != ARCHIVE_EOF)
        g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR, NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER,
                     "the installer at \"%s\" cannot be read: %s", path,
                     archive_message != NULL ? archive_message : "unknown error");
      else
        g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR, NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER,
                     "the installer at \"%s\" has no \"%s\"", path, entry);
    }

  if (bytes == NULL)
    return NULL;

  return g_byte_array_free_to_bytes (bytes);
}

GHashTable *
nuvashalauncher_loader_read_zip_entries (const char *path,
                                         GPtrArray *entry_names,
                                         GError **error)
{
  struct archive *archive = NULL;
  struct archive_entry *header = NULL;
  g_autoptr (GHashTable) wanted = NULL;
  g_autoptr (GHashTable) results = NULL;
  g_autofree char *archive_message = NULL;
  int status = ARCHIVE_EOF;
  int fd;

  g_return_val_if_fail (path != NULL, NULL);
  g_return_val_if_fail (entry_names != NULL, NULL);

  results = g_hash_table_new_full (g_str_hash, g_str_equal,
                                   g_free, (GDestroyNotify) g_bytes_unref);
  if (entry_names->len == 0)
    return g_steal_pointer (&results);

  wanted = g_hash_table_new (g_str_hash, g_str_equal);
  for (guint i = 0; i < entry_names->len; i++)
    {
      const char *name = g_ptr_array_index (entry_names, i);
      if (name != NULL)
        g_hash_table_add (wanted, (gpointer) name);
    }

  archive = archive_read_new ();
  fd = open (path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
  if (fd < 0)
    {
      int saved_errno = errno;
      g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR,
                   NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER,
                   "cannot open \"%s\": %s", path, g_strerror (saved_errno));
      archive_read_free (archive);
      return NULL;
    }

  archive_read_support_filter_all (archive);
  if (archive_read_support_format_zip (archive) != ARCHIVE_OK ||
      archive_read_open_fd (archive, fd, 65536) != ARCHIVE_OK)
    {
      g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR,
                   NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER,
                   "the installer at \"%s\" cannot be read: %s", path,
                   archive_error_string (archive));
      close (fd);
      archive_read_free (archive);
      return NULL;
    }

  while ((status = archive_read_next_header (archive, &header)) == ARCHIVE_OK ||
         status == ARCHIVE_WARN)
    {
      const char *name = NULL;
      g_autoptr (GByteArray) bytes = NULL;

      if (archive_entry_filetype (header) != AE_IFREG)
        continue;

      name = archive_entry_pathname (header);
      if (name == NULL || !g_hash_table_contains (wanted, name))
        continue;

      if (archive_entry_size_is_set (header) &&
          archive_entry_size (header) > (la_int64_t) MAX_INSTALLER_ENTRY_SIZE)
        {
          g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR,
                       NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER,
                       "the \"%s\" of the installer is too large", name);
          goto fail;
        }

      bytes = g_byte_array_new ();
      for (;;)
        {
          const void *block = NULL;
          size_t size = 0;
          la_int64_t offset = 0;
          int read_status =
            archive_read_data_block (archive, &block, &size, &offset);

          if (read_status == ARCHIVE_EOF)
            break;

          if (read_status != ARCHIVE_OK)
            {
              g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR,
                           NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER,
                           "the \"%s\" of the installer cannot be read: %s",
                           name, archive_error_string (archive));
              goto fail;
            }

          if ((guint64) bytes->len > MAX_INSTALLER_ENTRY_SIZE ||
              (guint64) size > MAX_INSTALLER_ENTRY_SIZE - (guint64) bytes->len)
            {
              g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR,
                           NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER,
                           "the \"%s\" of the installer is too large", name);
              goto fail;
            }

          g_byte_array_append (bytes, block, size);
        }

      g_hash_table_insert (results, g_strdup (name),
                           g_byte_array_free_to_bytes (g_steal_pointer (&bytes)));
      g_hash_table_remove (wanted, name);
      if (g_hash_table_size (wanted) == 0)
        break;
    }

  if (status != ARCHIVE_EOF && status != ARCHIVE_OK && status != ARCHIVE_WARN)
    archive_message = g_strdup (archive_error_string (archive));

  archive_read_close (archive);
  close (fd);
  archive_read_free (archive);

  if (g_hash_table_size (wanted) > 0)
    {
      GHashTableIter iter;
      gpointer key;
      g_hash_table_iter_init (&iter, wanted);
      g_hash_table_iter_next (&iter, &key, NULL);
      if (archive_message != NULL)
        g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR,
                     NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER,
                     "the installer at \"%s\" cannot be read: %s", path,
                     archive_message);
      else
        g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR,
                     NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER,
                     "the installer at \"%s\" has no \"%s\"", path,
                     (const char *) key);
      return NULL;
    }

  return g_steal_pointer (&results);

fail:
  archive_read_close (archive);
  close (fd);
  archive_read_free (archive);
  return NULL;
}

#define MAX_MANIFEST_ENTRY_SIZE (8ULL * 1024ULL * 1024ULL)

static char *
jar_manifest_attribute_with_error (const char *path, const char *name,
                                   GError **error)
{
  g_autoptr (GBytes) manifest = NULL;
  g_autofree char *text = NULL;
  g_auto (GStrv) lines = NULL;
  const char *data = NULL;
  gsize size = 0;
  g_autofree char *prefix = NULL;

  manifest = nuvashalauncher_loader_read_zip_entry (path, "META-INF/MANIFEST.MF", error);

  if (manifest == NULL)
    return NULL;

  data = g_bytes_get_data (manifest, &size);
  text = g_strndup (data, size);
  lines = g_strsplit (text, "\n", -1);
  prefix = g_strconcat (name, ":", NULL);

  for (guint i = 0; lines[i] != NULL; i++)
    {
      gsize len = strlen (lines[i]);
      while (len > 0 && lines[i][len - 1] == '\r')
        lines[i][--len] = '\0';
    }

  gsize prefix_len = strlen (prefix);
  for (guint i = 0; lines[i] != NULL; i++)
    {
      if (lines[i][0] == '\0')
        break;

      /* A line that starts with a space continues the one before it,
         which a long class name can need. Check before stripping! */
      if (lines[i][0] == ' ')
        continue;

      if (g_ascii_strncasecmp (lines[i], prefix, prefix_len) == 0)
        {
          GString *unfolded = g_string_new (lines[i] + prefix_len);

          while (lines[i + 1] != NULL && lines[i + 1][0] == ' ')
            {
              i++;
              g_string_append (unfolded, lines[i] + 1);
            }

          return g_strstrip (g_string_free (unfolded, FALSE));
        }
    }

  return NULL;
}

/* Return manifest attribute @name from the JAR at @path, or NULL. */
char *
nuvashalauncher_loader_jar_manifest_attribute (const char *path, const char *name)
{
  return jar_manifest_attribute_with_error (path, name, NULL);
}

/* Writes @value for @name into the manifest of the jar at @path, writing
 * the jar out again where it is: a manifest is a file of its own inside
 * the jar and cannot be changed in place.
 *
 * This is how the patched client jar of a loader says which distribution
 * it is. The loader of the game reads that attribute before it loads
 * anything, and refuses to start with "the installation is corrupted"
 * when the jar says nothing. */
static char *
format_updated_manifest (GBytes *existing, const char *name, const char *value)
{
  if (existing == NULL)
    return g_strdup_printf ("Manifest-Version: 1.0\r\n%s: %s\r\n", name, value);

  g_autofree char *text = g_strndup (g_bytes_get_data (existing, NULL),
                                     g_bytes_get_size (existing));
  g_autofree char *attribute = g_strconcat (name, ": ", value, "\r\n", NULL);
  const char *crlf_split = strstr (text, "\r\n\r\n");
  const char *lf_split = strstr (text, "\n\n");
  const char *split = NULL;
  const char *rest = NULL;

  if (crlf_split != NULL && (lf_split == NULL || crlf_split <= lf_split))
    {
      split = crlf_split;
      rest = crlf_split + 4;
    }
  else if (lf_split != NULL)
    {
      split = lf_split;
      rest = lf_split + 2;
    }

  gsize head_len = split != NULL ? (gsize) (split - text) : strlen (text);
  while (head_len > 0 && (text[head_len - 1] == '\r' || text[head_len - 1] == '\n'))
    head_len--;

  if (head_len == 0)
    return g_strdup_printf ("Manifest-Version: 1.0\r\n%s: %s\r\n", name, value);

  g_autofree char *head = g_strndup (text, head_len);
  if (rest != NULL && *rest != '\0')
    return g_strconcat (head, "\r\n", attribute, "\r\n", rest, NULL);

  return g_strconcat (head, "\r\n", attribute, NULL);
}

gboolean
nuvashalauncher_loader_write_jar_manifest_attribute (const char *path, const char *name,
                                                     const char *value, GError **error)
{
  struct archive *in = NULL;
  struct archive *out = NULL;
  struct archive_entry *header = NULL;
  g_autofree char *temporary = NULL;
  g_autofree char *temporary_directory = g_path_get_dirname (path);
  gboolean written = FALSE;
  gboolean ok = TRUE;
  g_autoptr (GError) local_error = NULL;
  int status = ARCHIVE_EOF;
  int temporary_fd = -1;

  in = archive_read_new ();

  int fd = open (path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
  if (fd < 0)
    {
      int saved_errno = errno;
      g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR, NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER,
                   "cannot open \"%s\": %s", path, g_strerror (saved_errno));
      archive_read_free (in);
      return FALSE;
    }

  archive_read_support_filter_all (in);
  if (archive_read_support_format_zip (in) != ARCHIVE_OK ||
      archive_read_open_fd (in, fd, 65536) != ARCHIVE_OK)
    {
      g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR, NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER,
                   "the patched client jar at \"%s\" cannot be read: %s", path,
                   archive_error_string (in));
      close (fd);
      archive_read_free (in);
      return FALSE;
    }

  {
    g_autoptr (GError) temporary_error = NULL;
    temporary_fd = nuvashalauncher_fs_open_temporary_file (
      temporary_directory, ".nuvashalauncher-new-XXXXXX", &temporary, &temporary_error);

    if (temporary_fd < 0)
      {
        g_propagate_error (error, g_steal_pointer (&temporary_error));
        close (fd);
        fd = -1;
        archive_read_free (in);
        return FALSE;
      }

    out = archive_write_new ();
    archive_write_set_format_zip (out);

    if (archive_write_open_fd (out, temporary_fd) != ARCHIVE_OK)
      {
        g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR,
                     NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER,
                     "the patched client jar at \"%s\" cannot be written: %s",
                     path, archive_error_string (out));
        close (fd);
        fd = -1;
        close (temporary_fd);
        temporary_fd = -1;
        archive_read_free (in);
        archive_write_free (out);
        nuvashalauncher_fs_unlink (temporary, NULL);
        return FALSE;
      }
  }

  while ((status = archive_read_next_header (in, &header)) == ARCHIVE_OK ||
         status == ARCHIVE_WARN)
    {
      struct archive_entry *copy = archive_entry_clone (header);
      g_autoptr (GBytes) bytes = NULL;
      g_autofree char *text = NULL;
      const void *block = NULL;
      size_t size = 0;
      la_int64_t offset = 0;
      int copy_status;
      const char *entry_name = archive_entry_pathname (header);
      g_autofree char *check_name = NULL;
      const char *name_to_check = entry_name;

      if (entry_name != NULL && archive_entry_filetype (header) == AE_IFDIR)
        {
          gsize len = strlen (entry_name);
          if (len > 1 && entry_name[len - 1] == '/')
            {
              check_name = g_strndup (entry_name, len - 1);
              name_to_check = check_name;
            }
        }

      if (name_to_check == NULL ||
          !nuvashalauncher_modpack_path_is_safe (name_to_check) ||
          archive_entry_filetype (header) == AE_IFLNK ||
          archive_entry_symlink (header) != NULL ||
          archive_entry_hardlink (header) != NULL)
        {
          archive_entry_free (copy);
          ok = FALSE;
          break;
        }

      if (g_str_equal (archive_entry_pathname (header), "META-INF/MANIFEST.MF"))
        {
          GByteArray *manifest_bytes = g_byte_array_new ();

          for (;;)
            {
              int read_status = archive_read_data_block (in, &block, &size,
                                                         &offset);
              if (read_status == ARCHIVE_EOF)
                break;
              if (read_status != ARCHIVE_OK ||
                  (guint64) manifest_bytes->len > MAX_MANIFEST_ENTRY_SIZE ||
                  (guint64) size > MAX_MANIFEST_ENTRY_SIZE - (guint64) manifest_bytes->len)
                {
                  g_byte_array_unref (manifest_bytes);
                  manifest_bytes = NULL;
                  ok = FALSE;
                  break;
                }
              g_byte_array_append (manifest_bytes, block, size);
            }

          if (manifest_bytes != NULL)
            bytes = g_byte_array_free_to_bytes (manifest_bytes);

          if (bytes != NULL)
            {
              text = format_updated_manifest (bytes, name, value);
              archive_entry_set_size (copy, strlen (text));
              if (archive_write_header (out, copy) != ARCHIVE_OK)
                ok = FALSE;
              else
                written = archive_write_data (out, text, strlen (text)) ==
                          (la_ssize_t) strlen (text);
              if (!written)
                ok = FALSE;
            }
          else
            ok = FALSE;
        }
      else
        {
          if (archive_write_header (out, copy) != ARCHIVE_OK)
            {
              archive_entry_free (copy);
              ok = FALSE;
              break;
            }

          for (;;)
            {
              copy_status = archive_read_data_block (in, &block, &size, &offset);

              if (copy_status == ARCHIVE_EOF)
                break;

              if (copy_status != ARCHIVE_OK)
                {
                  ok = FALSE;
                  break;
                }

              if (archive_write_data (out, block, size) != (la_ssize_t) size)
                {
                  ok = FALSE;
                  break;
                }
            }
        }

      archive_entry_free (copy);

      if (!ok)
        break;
    }

  if (status != ARCHIVE_EOF)
    ok = FALSE;

  if (ok && !written)
    {
      struct archive_entry *manifest = archive_entry_new ();
      g_autofree char *text = format_updated_manifest (NULL, name, value);
      gsize len = strlen (text);

      archive_entry_set_pathname (manifest, "META-INF/MANIFEST.MF");
      archive_entry_set_filetype (manifest, AE_IFREG);
      archive_entry_set_perm (manifest, 0644);
      archive_entry_set_size (manifest, (la_int64_t) len);

      if (archive_write_header (out, manifest) != ARCHIVE_OK ||
          archive_write_data (out, text, len) != (la_ssize_t) len)
        ok = FALSE;
      else
        written = TRUE;

      archive_entry_free (manifest);
    }

  archive_read_close (in);
  close (fd);
  fd = -1;
  archive_read_free (in);

  if (!ok || archive_write_close (out) != ARCHIVE_OK)
    {
      g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR, NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER,
                   "the patched client jar at \"%s\" cannot be written: %s",
                   path, out != NULL ? archive_error_string (out) : "");
      archive_write_free (out);
      close (temporary_fd);
      temporary_fd = -1;

      nuvashalauncher_fs_unlink (temporary, NULL);
      return FALSE;
    }

  archive_write_free (out);
  close (temporary_fd);
  temporary_fd = -1;

  if (!written)
    {
      g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR, NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER,
                   "the patched client jar at \"%s\" has no manifest to "
                   "write %s into", path, name);
      nuvashalauncher_fs_unlink (temporary, NULL);
      return FALSE;
    }

  if (!nuvashalauncher_fs_rename (temporary, path, &local_error))
    {
      g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR, NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER,
                   "the patched client jar at \"%s\" cannot be replaced: %s",
                    path, local_error->message);
      nuvashalauncher_fs_unlink (temporary, NULL);
      return FALSE;
    }

  return TRUE;
}

/* Return the JAR's Main-Class attribute. */
char *
nuvashalauncher_loader_jar_main_class (const char *path, GError **error)
{
  g_autoptr (GError) local_error = NULL;
  char *main_class = jar_manifest_attribute_with_error (path, "Main-Class",
                                                        &local_error);

  if (main_class != NULL)
    return main_class;

  if (local_error != NULL)
    {
      g_propagate_error (error, g_steal_pointer (&local_error));
      return NULL;
    }

  g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR, NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER,
               "the jar \"%s\" says no class to run it with", path);

  return NULL;
}
