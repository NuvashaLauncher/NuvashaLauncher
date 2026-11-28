/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_JAVA_DOWNLOAD_PRIVATE_H
#define NUVASHALAUNCHER_JAVA_DOWNLOAD_PRIVATE_H

#include "java-download.h"

G_BEGIN_DECLS

#define JAVA_DOWNLOAD_MAX_ARCHIVE_SIZE (G_GINT64_CONSTANT (1024) * 1024 * 1024)
#define JAVA_DOWNLOAD_MAX_UNPACKED_SIZE (G_GUINT64_CONSTANT (2) * 1024 * 1024 * 1024)
#define JAVA_DOWNLOAD_MAX_ENTRIES 65536U

char *java_download_find_executable_in_dir (const char *root);
gboolean java_download_is_valid_sha256_hex (const char *hex);

G_END_DECLS

#endif /* NUVASHALAUNCHER_JAVA_DOWNLOAD_PRIVATE_H */
