/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_I18N_H
#define NUVASHALAUNCHER_I18N_H

#include <glib.h>

#include <libintl.h>

G_BEGIN_DECLS

#define _(message) gettext (message)
#define N_(message) (message)

void nuvashalauncher_i18n_init (void);

G_END_DECLS

#endif
