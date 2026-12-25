/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Native 960x544 VitaGXM UI renderer for the Melee Vita Options sub-menu
 * and the optional corner FPS / frame-time overlay. */
#ifndef MELEE_VITA_UI_DRAW_H
#define MELEE_VITA_UI_DRAW_H

#include <stdbool.h>
#include <stdint.h>

#define VITA_OPT_MAX_ROWS 14
#define VITA_OPT_VISIBLE_ROWS 7

/* Exact 960x544 layout constants shared between renderer and touch hitboxes. */
#define VITA_OPT_PANEL_X 100.0f
#define VITA_OPT_PANEL_Y 48.0f
#define VITA_OPT_PANEL_W 760.0f
#define VITA_OPT_PANEL_H 448.0f

#define VITA_OPT_TAB_Y   98.0f
#define VITA_OPT_TAB_H   34.0f
#define VITA_OPT_TAB_X0  122.0f
#define VITA_OPT_TAB_W   232.0f
#define VITA_OPT_TAB_GAP 10.0f

#define VITA_OPT_LIST_X  124.0f
#define VITA_OPT_LIST_Y  146.0f
#define VITA_OPT_LIST_W  700.0f
#define VITA_OPT_ROW_H   38.0f
#define VITA_OPT_ROW_GAP 4.0f

#define VITA_OPT_VAL_X   530.0f
#define VITA_OPT_VAL_W   282.0f

typedef struct MeleeVitaUiRow {
    char label[40];
    char value[36];
    uint8_t is_action;    /* 1 = button/reset action (no < > arrows) */
    uint8_t is_on_badge;  /* 1 = green/gold ON, 2 = dim OFF */
} MeleeVitaUiRow;

typedef struct MeleeVitaOptionsUiSnapshot {
    uint8_t active;
    uint8_t tab;          /* 0=Display, 1=Controls, 2=Audio & QoL */
    uint8_t selected_row;
    uint8_t scroll_top;
    uint8_t row_count;
    uint8_t capturing;
    char capture_prompt[64];
    char description[96];
    MeleeVitaUiRow rows[VITA_OPT_MAX_ROWS];
} MeleeVitaOptionsUiSnapshot;

/* Game-thread snapshot update (called by mnvitaoptions.c). */
void melee_vita_ui_set_options_snapshot(const MeleeVitaOptionsUiSnapshot* snap);
void melee_vita_ui_copy_options_snapshot(MeleeVitaOptionsUiSnapshot* out);

/* Init/shutdown (call outside active GXM scenes). */
void melee_vita_ui_init(void);
void melee_vita_ui_shutdown(void);

/* Render-thread draw calls (called at native 960x544 inside exec_present_impl). */
void melee_vita_ui_render_options(const MeleeVitaOptionsUiSnapshot* snap);
void melee_vita_ui_render_fps(float fps, float frame_ms, uint8_t mode);

#endif /* MELEE_VITA_UI_DRAW_H */
