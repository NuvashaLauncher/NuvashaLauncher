/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_LOGS_PAGE_PRIVATE_H
#define NUVASHALAUNCHER_LOGS_PAGE_PRIVATE_H

#include "logs-page.h"
#include "util/task.h"

/* Use GTK's entry theme for the text and its in-field controls. */
#define LOG_TYPE_SEARCH_FIELD (log_search_field_get_type ())
G_DECLARE_FINAL_TYPE (LogSearchField, log_search_field, NUVASHALAUNCHER,
                      LOG_SEARCH_FIELD, GtkBox)

typedef struct
{
  gint start;
  gint end;
} LogMatch;

struct _NuvashaLauncherLogsPage
{
  GtkBox parent_instance;

  NuvashaLauncher *launcher;

  GtkTextView *view;
  GtkTextBuffer *buffer;
  GtkTextMark *end_mark;
  GtkTextTag *level_tags[NUVASHA_LOG_LEVEL_COUNT];
  GtkTextTag *heading_tag;
  GtkTextTag *enabled_tag;
  GtkTextTag *disabled_tag;
  GtkTextTag *match_tag;
  GtkTextTag *active_match_tag;
  GtkScrolledWindow *scroller;
  AdwClamp *search_bar;
  GtkWidget *search_spacer;
  GtkWidget *search_entry;
  GtkWidget *search_clear;
  GtkLabel *match_count;
  GtkWidget *match_arrows;
  GtkButton *prev_match_button;
  GtkButton *next_match_button;
  GtkButton *search_button;
  GtkMenuButton *menu_button;
  GtkBox *bar;
  AdwHeaderBar *header_bar;
  AdwWindowTitle *header_title;

  char *search_query;
  GArray *matches;
  guint current_match;
  guint search_timer;

  gboolean following;
  gboolean auto_scrolling;
  guint scroll_idle;
  gulong first_map_handler;
  NuvashaLauncherTaskScope *upload;
};

/* logs-page.c */
void logs_page_scroll_to_end          (NuvashaLauncherLogsPage *self);
void logs_page_schedule_scroll_to_end (NuvashaLauncherLogsPage *self);

/* logs-page-search.c */
void     logs_page_refresh_search           (NuvashaLauncherLogsPage *self,
                                             gboolean                 jump_to_first);
void     logs_page_search_append            (NuvashaLauncherLogsPage *self,
                                             gint                     from_offset);
void     logs_page_on_previous_match        (GtkButton               *button,
                                             gpointer                 user_data);
void     logs_page_on_next_match            (GtkButton               *button,
                                             gpointer                 user_data);
void     logs_page_on_search_changed        (GtkEditable             *editable,
                                             gpointer                 user_data);
gboolean logs_page_on_search_key            (GtkEventControllerKey   *controller,
                                             guint                    keyval,
                                             guint                    keycode,
                                             GdkModifierType          state,
                                             gpointer                 user_data);
void     logs_page_clear_query              (GtkButton               *button,
                                             gpointer                 user_data);
void     logs_page_on_search_button_clicked (GtkButton               *button,
                                             gpointer                 user_data);

char *logs_page_visible_text (NuvashaLauncherLogsPage *self, gboolean upload);

#endif /* NUVASHALAUNCHER_LOGS_PAGE_PRIVATE_H */
