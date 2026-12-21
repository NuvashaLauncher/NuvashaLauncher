/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_UI_FEEDBACK_H
#define NUVASHALAUNCHER_UI_FEEDBACK_H

#include <adwaita.h>
#include "util/errors.h"
#include "launcher/launcher.h"

G_BEGIN_DECLS

/* Shows a plain-text toast while @page is still attached to a window. */
void nuvashalauncher_ui_ensure_icons (void);
void nuvashalauncher_ui_confirm_cancel_download (GtkWidget *widget, const char *ns, const char *key);

void nuvashalauncher_ui_show_toast (GtkWidget  *page,
                        GtkWidget  *overlay,
                        const char *message);

GtkWidget *nuvashalauncher_ui_loading_child (void);
char *nuvashalauncher_ui_shorten_label (const char *text, glong max_chars);
void nuvashalauncher_ui_compact_version_row (AdwActionRow *row);
void nuvashalauncher_ui_clear_error_label (GtkLabel *label);
void nuvashalauncher_ui_cancel_dialog (GtkButton *button, gpointer user_data);
void nuvashalauncher_ui_show_error (GtkWidget *parent, const char *title,
                                   const GError *error);
void nuvashalauncher_ui_error_label (GtkLabel *label, const GError *error);
void nuvashalauncher_ui_error_banner (AdwBanner *banner, const GError *error);
void nuvashalauncher_ui_error_toast (GtkWidget *page, GtkWidget *overlay,
                                    const GError *error);

/* Shared presentation helpers for icon-only controls and dialog surfaces. */
void nuvashalauncher_ui_set_action_label (GtkWidget *button, const char *label);
void nuvashalauncher_ui_prepare_icon_button (GtkWidget *button, const char *label);
void nuvashalauncher_ui_prepare_dialog_content (GtkWidget *content);
void nuvashalauncher_ui_set_drag_preview (GtkDragSource *source, GdkDrag *drag, gpointer user_data);

/* Shared Play/Stop button that tracks a launcher's busy state and stop dialog. */
GtkWidget *nuvashalauncher_ui_play_button_new (NuvashaLauncher *launcher);
GtkWidget *nuvashalauncher_ui_play_button_new_for_target (NuvashaLauncher *launcher,
                                                          const char *world,
                                                          const char *server);
void nuvashalauncher_ui_play_button_set_launcher (GtkWidget *button,
                                                  NuvashaLauncher *launcher);
void nuvashalauncher_ui_play_button_set_target (GtkWidget  *button,
                                                const char *world,
                                                const char *server);
void nuvashalauncher_ui_confirm_stop (GtkWidget *parent,
                                      NuvashaLauncher *launcher);

void nuvashalauncher_ui_hide_in_compact_sidebar (AdwHeaderBar *header, GtkWidget *widget);

G_END_DECLS

#endif /* NUVASHALAUNCHER_UI_FEEDBACK_H */
