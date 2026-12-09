/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_LOGS_PAGE_PRIVATE_H
#define NUVASHALAUNCHER_LOGS_PAGE_PRIVATE_H

#include "logs-page.h"

G_BEGIN_DECLS

/* Use GTK's entry theme for the text and its in-field controls. */
#define LOG_TYPE_SEARCH_FIELD (log_search_field_get_type ())
G_DECLARE_FINAL_TYPE (LogSearchField, log_search_field, NUVASHALAUNCHER,
                      LOG_SEARCH_FIELD, GtkBox)

#define LOG_LINE_TYPE_ITEM (log_line_item_get_type ())
G_DECLARE_FINAL_TYPE (LogLineItem, log_line_item, NUVASHALAUNCHER,
                      LOG_LINE_ITEM, GObject)

struct _LogLineItem
{
  GObject parent_instance;
  char *text;
  char *folded;
  GString *folding;
  gsize text_len;
  gsize fold_offset;
  GArray *folded_offsets;
  gboolean is_ascii;
  gboolean is_error;
};

typedef struct
{
  guint64 line;
  guint offset;
} LogMatch;

struct _NuvashaLauncherLogsPage
{
  GtkBox parent_instance;

  NuvashaLauncher *launcher;

  GtkLabel *state;
  GtkLabel *detail;
  GtkButton *copy;
  GtkButton *clear;
  GtkButton *open;
  GtkListView *view;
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
  GtkBox *bar;
  GtkBox *actions_box;
  AdwHeaderBar *header_bar;

  GListStore *store;
  GtkNoSelection *selection;
  char *search_query_folded;
  GPtrArray *bound_rows;

  gboolean following;
  gboolean auto_scrolling;
  guint scroll_idle;
  guint search_timer;
  guint search_idle;
  guint match_scroll_tick;
  guint match_scroll_frames;
  GArray *matches;
  guint64 first_line;
  guint match_head;
  guint64 next_line;
  guint64 backfill_next;
  GArray *line_matches;
  guint index_offset;
  guint current_match;
  gboolean jump_on_index;
  gulong first_map_handler;
};

/* logs-page.c */
void logs_page_scroll_to_end          (NuvashaLauncherLogsPage *self);
void logs_page_schedule_scroll_to_end (NuvashaLauncherLogsPage *self);

/* logs-page-search.c */
const char *logs_page_line_folded           (LogLineItem *item);
void        logs_page_highlight_row         (NuvashaLauncherLogsPage *self,
                                             GtkListItem             *row);
void        logs_page_reset_match_index     (NuvashaLauncherLogsPage *self,
                                             guint                    line_count);
void        logs_page_evict_matches         (NuvashaLauncherLogsPage *self,
                                             guint                    evicted);
void        logs_page_schedule_match_index  (NuvashaLauncherLogsPage *self);
void        logs_page_update_match_controls (NuvashaLauncherLogsPage *self);
void        logs_page_cancel_match_scroll   (NuvashaLauncherLogsPage *self);
void        logs_page_on_previous_match     (GtkButton               *button,
                                             gpointer                 user_data);
void        logs_page_on_next_match         (GtkButton               *button,
                                             gpointer                 user_data);
void        logs_page_on_search_changed     (GtkEditable             *editable,
                                             gpointer                 user_data);
gboolean    logs_page_on_search_key         (GtkEventControllerKey   *controller,
                                             guint                    keyval,
                                             guint                    keycode,
                                             GdkModifierType          state,
                                             gpointer                 user_data);
void        logs_page_clear_query           (GtkButton               *button,
                                             gpointer                 user_data);
void        logs_page_on_search_button_clicked (GtkButton            *button,
                                                gpointer              user_data);

G_END_DECLS

#endif /* NUVASHALAUNCHER_LOGS_PAGE_PRIVATE_H */
