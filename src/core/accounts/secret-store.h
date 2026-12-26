/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_SECRET_STORE_H
#define NUVASHALAUNCHER_SECRET_STORE_H

#include "accounts.h"

G_BEGIN_DECLS

void     nuvashalauncher_secret_store_load_async (GCancellable        *cancellable,
                                                  GAsyncReadyCallback  callback,
                                                  gpointer             user_data);
gboolean nuvashalauncher_secret_store_load_finish (GAsyncResult  *result,
                                                   GPtrArray    **accounts,
                                                   char         **active_id,
                                                   GError       **error);

void     nuvashalauncher_secret_store_save_account_async (const NuvashaLauncherAccount *account,
                                                          GCancellable                 *cancellable,
                                                          GAsyncReadyCallback           callback,
                                                          gpointer                      user_data);
gboolean nuvashalauncher_secret_store_save_account_finish (GAsyncResult  *result,
                                                           GError       **error);

void     nuvashalauncher_secret_store_save_active_async (const char          *account_id,
                                                         GCancellable        *cancellable,
                                                         GAsyncReadyCallback  callback,
                                                         gpointer             user_data);
gboolean nuvashalauncher_secret_store_save_active_finish (GAsyncResult  *result,
                                                          GError       **error);

void     nuvashalauncher_secret_store_remove_account_async (const char          *account_id,
                                                            GCancellable        *cancellable,
                                                            GAsyncReadyCallback  callback,
                                                            gpointer             user_data);
gboolean nuvashalauncher_secret_store_remove_account_finish (GAsyncResult  *result,
                                                             GError       **error);

void     nuvashalauncher_secret_store_clear_active_async (GCancellable        *cancellable,
                                                          GAsyncReadyCallback  callback,
                                                          gpointer             user_data);
gboolean nuvashalauncher_secret_store_clear_active_finish (GAsyncResult  *result,
                                                           GError       **error);

void     nuvashalauncher_secret_store_load_api_key_async (const char          *service,
                                                          GCancellable        *cancellable,
                                                          GAsyncReadyCallback  callback,
                                                          gpointer             user_data);
char    *nuvashalauncher_secret_store_load_api_key_finish (GAsyncResult  *result,
                                                           GError       **error);

void     nuvashalauncher_secret_store_save_api_key_async (const char          *service,
                                                          const char          *api_key,
                                                          GCancellable        *cancellable,
                                                          GAsyncReadyCallback  callback,
                                                          gpointer             user_data);
gboolean nuvashalauncher_secret_store_save_api_key_finish (GAsyncResult  *result,
                                                           GError       **error);

G_END_DECLS

#endif
