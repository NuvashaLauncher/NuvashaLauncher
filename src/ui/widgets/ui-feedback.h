/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_UI_FEEDBACK_H
#define NUVASHALAUNCHER_UI_FEEDBACK_H

#include <adwaita.h>
#include "app/errors.h"
#include "launcher/launcher.h"

G_BEGIN_DECLS

AdwAlertDialog *nuvashalauncher_ui_delete_dialog_new (const char *heading, const char *body);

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
void nuvashalauncher_ui_error_toast (GtkWidget *page, GtkWidget *overlay,
                                    const GError *error);

/* Shared presentation helpers for icon-only controls and dialog surfaces. */
void nuvashalauncher_ui_set_action_label (GtkWidget *button, const char *label);
GtkWidget *nuvashalauncher_ui_append_popover_button (GtkBox *box, const char *label,
                                          GCallback cb, gpointer user_data);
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

AdwAlertDialog *nuvashalauncher_ui_action_dialog (const char *heading, const char *body,
                                 const char *response, const char *label,
                                 AdwResponseAppearance appearance);
AdwAlertDialog *nuvashalauncher_ui_install_dialog (const char *heading, GString *body);

GtkBox * nuvashalauncher_ui_append_row_labels (GtkBox *card, GtkLabel **title, GtkLabel **subtitle);

void nuvashalauncher_ui_update_search_filter (GtkSearchEntry *entry, char **needle, GtkCustomFilter *filter);

void nuvashalauncher_ui_set_search_visible (GtkWidget *page, GtkSearchEntry *entry,
                                       AdwClamp *clamp, gboolean visible);

void nuvashalauncher_ui_attach_header_search (AdwHeaderBar *header, GtkSearchEntry *entry,
                                         AdwClamp **clamp);

char *nuvashalauncher_ui_format_duration (guint64 seconds, const char *zero_text);

char *nuvashalauncher_ui_format_timestamp (gint64 unix_seconds, gboolean include_time, const char *never_text);

G_END_DECLS

#endif /* NUVASHALAUNCHER_UI_FEEDBACK_H */
