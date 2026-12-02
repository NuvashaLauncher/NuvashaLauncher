/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_ZIP_READER_H
#define NUVASHALAUNCHER_ZIP_READER_H

#include <gio/gio.h>

G_BEGIN_DECLS

#define NUVASHALAUNCHER_ZIP_ERROR (nuvashalauncher_zip_error_quark ())

typedef enum
{
  NUVASHALAUNCHER_ZIP_ERROR_IO,
  NUVASHALAUNCHER_ZIP_ERROR_INVALID,
  NUVASHALAUNCHER_ZIP_ERROR_NOT_FOUND,
  NUVASHALAUNCHER_ZIP_ERROR_TOO_LARGE,
  NUVASHALAUNCHER_ZIP_ERROR_UNSUPPORTED_METHOD
} NuvashaLauncherZipError;

GQuark nuvashalauncher_zip_error_quark (void);

typedef struct _NuvashaLauncherZipReader NuvashaLauncherZipReader;

NuvashaLauncherZipReader *nuvashalauncher_zip_reader_open (const char *path,
                                                           guint64     max_entries,
                                                           GError    **error);
void nuvashalauncher_zip_reader_free (NuvashaLauncherZipReader *reader);

G_DEFINE_AUTOPTR_CLEANUP_FUNC (NuvashaLauncherZipReader, nuvashalauncher_zip_reader_free)

gboolean nuvashalauncher_zip_reader_has_entry (NuvashaLauncherZipReader *reader,
                                               const char               *name);

GByteArray *nuvashalauncher_zip_reader_read_entry (NuvashaLauncherZipReader *reader,
                                                   const char               *name,
                                                   guint64                   max_size,
                                                   GError                  **error);

GBytes *nuvashalauncher_zip_reader_read_entry_bytes (NuvashaLauncherZipReader *reader,
                                                     const char               *name,
                                                     guint64                   max_size,
                                                     GError                  **error);

typedef GBytes *(*NuvashaLauncherZipTransformFunc) (GBytes   *existing,
                                                    gpointer  user_data,
                                                    GError  **error);

gboolean nuvashalauncher_zip_transform_entry (const char                     *path,
                                              const char                     *entry_name,
                                              guint64                         max_existing_size,
                                              guint64                         max_entries,
                                              NuvashaLauncherZipTransformFunc transform,
                                              gpointer                        user_data,
                                              GError                        **error);

G_END_DECLS

#endif /* NUVASHALAUNCHER_ZIP_READER_H */
