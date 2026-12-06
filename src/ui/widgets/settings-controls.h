/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_SETTINGS_CONTROLS_H
#define NUVASHALAUNCHER_SETTINGS_CONTROLS_H

#include <adwaita.h>

G_BEGIN_DECLS

#define NUVASHALAUNCHER_WINDOW_SIZE_STEP 32

/* The returned row owns its adjustment. */
AdwSpinRow *nuvashalauncher_settings_spin_row_new (const char *title,
                                                   GtkAdjustment *adjustment);

void nuvashalauncher_settings_window_limits (GtkWidget *widget,
                                             guint *width,
                                             guint *height);

G_END_DECLS

#endif /* NUVASHALAUNCHER_SETTINGS_CONTROLS_H */
