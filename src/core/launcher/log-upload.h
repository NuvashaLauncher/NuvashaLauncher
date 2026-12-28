/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#pragma once

#include "util/task.h"

NuvashaLauncherTaskScope *
nuvashalauncher_log_upload_async (const char *service, const char *raw_content,
                                 GAsyncReadyCallback callback, gpointer user_data);
char *nuvashalauncher_log_upload_finish (GAsyncResult *result, GError **error);
