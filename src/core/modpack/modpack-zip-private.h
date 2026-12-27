/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_MODPACK_ZIP_PRIVATE_H
#define NUVASHALAUNCHER_MODPACK_ZIP_PRIVATE_H

#include <archive.h>
#include <glib.h>

typedef struct archive ModpackZipReader;
G_DEFINE_AUTOPTR_CLEANUP_FUNC (ModpackZipReader, archive_read_free)

ModpackZipReader *modpack_zip_open (const char *path, gboolean reopen, GError **error);

char *modpack_zip_read_text (ModpackZipReader *reader, guint max_bytes, gboolean *too_large);

#endif
