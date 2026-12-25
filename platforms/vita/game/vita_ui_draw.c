/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "vita_ui_draw.h"
#include "vita_ui_font.h"
#include "texture_compact.h"
#include "vgxm_bridge.h"

#include <psp2/gxm.h>
#include <stdio.h>
#include <string.h>

static MeleeVitaOptionsUiSnapshot s_ui_snapshot;
static MeleeVitaTexture* s_font_tex;

static void ensure_font_texture(void)
{
    uint16_t* dst;
    uint32_t stride_u16;
    uint32_t x, y;
    if (s_font_tex != NULL)
        return;
    s_font_tex = melee_vgxm_texture_create_ex(
        VITA_UI_FONT_W, VITA_UI_FONT_H,
        (uint32_t) MELEE_VITA_TEX_A8L8, 0, 1u);
    if (s_font_tex == NULL)
        return;
    dst = (uint16_t*) melee_vgxm_texture_data(s_font_tex);
    stride_u16 = melee_vgxm_texture_stride(s_font_tex) / 2u;
    for (y = 0u; y < VITA_UI_FONT_H; ++y) {
        for (x = 0u; x < VITA_UI_FONT_W; ++x) {
            const uint8_t a = s_vita_ui_font_pixels[y * VITA_UI_FONT_W + x];
            /* Straight-alpha white (L=255, A=a) for crisp anti-aliased text. */
            dst[y * stride_u16 + x] = (uint16_t) (((uint16_t) a << 8) | 0xFFu);
        }
    }
    melee_vgxm_texture_set_filters(s_font_tex, 1, 1);
}

void melee_vita_ui_shutdown(void)
{
    if (s_font_tex != NULL) {
        melee_vgxm_texture_destroy(s_font_tex);
        s_font_tex = NULL;
    }
}

void melee_vita_ui_set_options_snapshot(const MeleeVitaOptionsUiSnapshot* snap)
{
    if (snap == NULL) {
        memset(&s_ui_snapshot, 0, sizeof(s_ui_snapshot));
        return;
    }
    s_ui_snapshot = *snap;
}

void melee_vita_ui_copy_options_snapshot(MeleeVitaOptionsUiSnapshot* out)
{
    if (out != NULL)
        *out = s_ui_snapshot;
}

static float measure_text(const char* text, float scale)
{
    float w = 0.0f;
    if (text == NULL) return 0.0f;
    for (; *text != '\0'; ++text) {
        unsigned char c = (unsigned char) *text;
        if (c < 32u || c > 127u) c = '?';
        w += (float) s_vita_ui_font_adv[c - 32u] * scale;
    }
    return w;
}

static void draw_text(float x, float y, float scale, uint32_t abgr, const char* text)
{
    MeleeVgxm2DVertex verts[96 * 6];
    uint32_t count = 0u;
    const float inv_w = 1.0f / (float) VITA_UI_FONT_W;
    const float inv_h = 1.0f / (float) VITA_UI_FONT_H;
    const float cw = (float) VITA_UI_FONT_CELL_W * scale;
    const float ch = (float) VITA_UI_FONT_CELL_H * scale;
    float cx = x;

    if (text == NULL || *text == '\0')
        return;
    ensure_font_texture();
    if (s_font_tex == NULL)
        return;

    for (; *text != '\0' && count + 6u <= 96u * 6u; ++text) {
        unsigned char c = (unsigned char) *text;
        uint32_t idx, col, row;
        float adv, pad, u0, v0, u1, v1, x0, y0, x1, y1;
        if (c < 32u || c > 127u) c = '?';
        idx = (uint32_t) (c - 32u);
        adv = (float) s_vita_ui_font_adv[idx] * scale;
        if (c == ' ') {
            cx += adv;
            continue;
        }
        col = idx % VITA_UI_FONT_COLS;
        row = idx / VITA_UI_FONT_COLS;
        u0 = (float) (col * VITA_UI_FONT_CELL_W) * inv_w;
        v0 = (float) (row * VITA_UI_FONT_CELL_H) * inv_h;
        u1 = u0 + (float) VITA_UI_FONT_CELL_W * inv_w;
        v1 = v0 + (float) VITA_UI_FONT_CELL_H * inv_h;
        pad = (cw - adv) * 0.5f;
        x0 = cx - pad;
        y0 = y;
        x1 = x0 + cw;
        y1 = y0 + ch;

        verts[count + 0u] = (MeleeVgxm2DVertex){ x0, y0, u0, v0, abgr };
        verts[count + 1u] = (MeleeVgxm2DVertex){ x1, y0, u1, v0, abgr };
        verts[count + 2u] = (MeleeVgxm2DVertex){ x1, y1, u1, v1, abgr };
        verts[count + 3u] = (MeleeVgxm2DVertex){ x0, y0, u0, v0, abgr };
        verts[count + 4u] = (MeleeVgxm2DVertex){ x1, y1, u1, v1, abgr };
        verts[count + 5u] = (MeleeVgxm2DVertex){ x0, y1, u0, v1, abgr };
        count += 6u;
        cx += adv;
    }

    if (count > 0u) {
        melee_vgxm_draw_legacy_array(
            &s_font_tex->gxm_tex,
            SCE_GXM_PRIMITIVE_TRIANGLES,
            verts, count, 960u, 544u, MELEE_VGXM_BLEND_ALPHA);
    }
}

static void draw_text_centered(float cx, float y, float scale, uint32_t abgr, const char* text)
{
    const float w = measure_text(text, scale);
    draw_text(cx - w * 0.5f, y, scale, abgr, text);
}

static void draw_box_border(float x, float y, float w, float h, float t, uint32_t abgr)
{
    melee_vgxm_draw_rect(x, y, w, t, 960u, 544u, abgr, MELEE_VGXM_BLEND_ALPHA);
    melee_vgxm_draw_rect(x, y + h - t, w, t, 960u, 544u, abgr, MELEE_VGXM_BLEND_ALPHA);
    melee_vgxm_draw_rect(x, y + t, t, h - 2.0f * t, 960u, 544u, abgr, MELEE_VGXM_BLEND_ALPHA);
    melee_vgxm_draw_rect(x + w - t, y + t, t, h - 2.0f * t, 960u, 544u, abgr, MELEE_VGXM_BLEND_ALPHA);
}

void melee_vita_ui_render_options(const MeleeVitaOptionsUiSnapshot* snap)
{
    static const char* const tab_names[3] = { "DISPLAY", "CONTROLS", "AUDIO & QOL" };
    const uint32_t col_scrim      = melee_vgxm_rgba8(4, 8, 22, 130);
    const uint32_t col_panel_bg   = melee_vgxm_rgba8(10, 16, 38, 232);
    const uint32_t col_header_bg  = melee_vgxm_rgba8(18, 28, 62, 240);
    const uint32_t col_gold_outer = melee_vgxm_rgba8(232, 193, 90, 255);
    const uint32_t col_gold_inner = melee_vgxm_rgba8(120, 96, 42, 210);
    const uint32_t col_gold_fill  = melee_vgxm_rgba8(245, 208, 72, 245);
    const uint32_t col_dark_ink   = melee_vgxm_rgba8(24, 16, 6, 255);
    const uint32_t col_row_bg     = melee_vgxm_rgba8(18, 26, 54, 190);
    const uint32_t col_row_border = melee_vgxm_rgba8(74, 88, 128, 130);
    const uint32_t col_text       = melee_vgxm_rgba8(236, 238, 246, 255);
    const uint32_t col_gold_text  = melee_vgxm_rgba8(244, 206, 98, 255);
    const uint32_t col_muted      = melee_vgxm_rgba8(152, 166, 200, 255);
    const uint32_t col_tab_idle   = melee_vgxm_rgba8(22, 32, 66, 220);
    const uint32_t col_pill_dark  = melee_vgxm_rgba8(10, 16, 36, 220);
    const uint32_t col_pill_sel   = melee_vgxm_rgba8(44, 32, 10, 220);
    const uint32_t col_badge_on   = melee_vgxm_rgba8(116, 236, 152, 255);
    const uint32_t col_badge_off  = melee_vgxm_rgba8(170, 178, 198, 255);
    uint32_t i;

    if (snap == NULL || !snap->active)
        return;

    /* Subtle dark scrim so live animated 3D grid stays visible behind the glass panel. */
    melee_vgxm_draw_rect(0.0f, 0.0f, 960.0f, 544.0f, 960u, 544u,
                         col_scrim, MELEE_VGXM_BLEND_ALPHA);

    /* Main centered translucent Melee-gold framed glass panel. */
    melee_vgxm_draw_rect(VITA_OPT_PANEL_X, VITA_OPT_PANEL_Y,
                         VITA_OPT_PANEL_W, VITA_OPT_PANEL_H,
                         960u, 544u, col_panel_bg, MELEE_VGXM_BLEND_ALPHA);
    melee_vgxm_draw_rect(VITA_OPT_PANEL_X + 3.0f, VITA_OPT_PANEL_Y + 3.0f,
                         VITA_OPT_PANEL_W - 6.0f, 40.0f,
                         960u, 544u, col_header_bg, MELEE_VGXM_BLEND_ALPHA);
    draw_box_border(VITA_OPT_PANEL_X, VITA_OPT_PANEL_Y,
                    VITA_OPT_PANEL_W, VITA_OPT_PANEL_H, 2.5f, col_gold_outer);
    draw_box_border(VITA_OPT_PANEL_X + 4.0f, VITA_OPT_PANEL_Y + 4.0f,
                    VITA_OPT_PANEL_W - 8.0f, VITA_OPT_PANEL_H - 8.0f, 1.0f, col_gold_inner);

    /* Header title + subtle VitaGXM badge. */
    draw_text(VITA_OPT_PANEL_X + 24.0f, VITA_OPT_PANEL_Y + 11.0f, 1.30f,
              col_gold_text, "VITA OPTIONS");
    draw_text(VITA_OPT_PANEL_X + VITA_OPT_PANEL_W - 146.0f, VITA_OPT_PANEL_Y + 14.0f, 0.95f,
              col_muted, "VitaGXM Native");

    /* 3 Category Tabs: DISPLAY | CONTROLS | AUDIO & QOL */
    for (i = 0u; i < 3u; ++i) {
        const float tx = VITA_OPT_TAB_X0 + (float) i * (VITA_OPT_TAB_W + VITA_OPT_TAB_GAP);
        const bool is_sel = (snap->tab == i);
        melee_vgxm_draw_rect(tx, VITA_OPT_TAB_Y, VITA_OPT_TAB_W, VITA_OPT_TAB_H,
                             960u, 544u, is_sel ? col_gold_fill : col_tab_idle,
                             MELEE_VGXM_BLEND_ALPHA);
        draw_box_border(tx, VITA_OPT_TAB_Y, VITA_OPT_TAB_W, VITA_OPT_TAB_H,
                        is_sel ? 2.0f : 1.0f,
                        is_sel ? col_gold_outer : col_gold_inner);
        draw_text_centered(tx + VITA_OPT_TAB_W * 0.5f, VITA_OPT_TAB_Y + 7.0f, 1.05f,
                           is_sel ? col_dark_ink : col_gold_text, tab_names[i]);
    }

    /* Rows (up to 7 visible with clean scrollbar if tab has more). */
    for (i = 0u; i < VITA_OPT_VISIBLE_ROWS; ++i) {
        const uint32_t idx = (uint32_t) snap->scroll_top + i;
        const float ry = VITA_OPT_LIST_Y + (float) i * (VITA_OPT_ROW_H + VITA_OPT_ROW_GAP);
        const MeleeVitaUiRow* row;
        bool sel;
        if (idx >= snap->row_count)
            break;
        row = &snap->rows[idx];
        sel = (idx == snap->selected_row);

        melee_vgxm_draw_rect(VITA_OPT_LIST_X, ry, VITA_OPT_LIST_W, VITA_OPT_ROW_H,
                             960u, 544u, sel ? col_gold_fill : col_row_bg,
                             MELEE_VGXM_BLEND_ALPHA);
        draw_box_border(VITA_OPT_LIST_X, ry, VITA_OPT_LIST_W, VITA_OPT_ROW_H,
                        sel ? 2.0f : 1.0f,
                        sel ? col_gold_outer : col_row_border);

        /* Left accent pip on active row (echoes Melee's cursor indicator). */
        if (sel) {
            melee_vgxm_draw_rect(VITA_OPT_LIST_X + 6.0f, ry + 7.0f, 5.0f, VITA_OPT_ROW_H - 14.0f,
                                 960u, 544u, col_dark_ink, MELEE_VGXM_BLEND_ALPHA);
        }

        if (row->is_action) {
            draw_text_centered(VITA_OPT_LIST_X + VITA_OPT_LIST_W * 0.5f, ry + 10.0f, 1.02f,
                               sel ? col_dark_ink : col_gold_text, row->label);
        } else {
            const float px = VITA_OPT_VAL_X;
            const float py = ry + 5.0f;
            const float pw = VITA_OPT_VAL_W;
            const float ph = VITA_OPT_ROW_H - 10.0f;
            uint32_t val_col = sel ? col_gold_text : col_text;
            if (row->is_on_badge == 1u) val_col = col_badge_on;
            else if (row->is_on_badge == 2u) val_col = sel ? col_muted : col_badge_off;

            draw_text(VITA_OPT_LIST_X + 20.0f, ry + 10.0f, 1.02f,
                      sel ? col_dark_ink : col_text, row->label);

            /* Clean value pill */
            melee_vgxm_draw_rect(px, py, pw, ph, 960u, 544u,
                                 sel ? col_pill_sel : col_pill_dark,
                                 MELEE_VGXM_BLEND_ALPHA);
            draw_box_border(px, py, pw, ph, 1.0f,
                            sel ? col_dark_ink : col_gold_inner);
            draw_text(px + 10.0f, py + 5.0f, 1.0f,
                      sel ? col_gold_text : col_muted, "<");
            draw_text(px + pw - 20.0f, py + 5.0f, 1.0f,
                      sel ? col_gold_text : col_muted, ">");
            draw_text_centered(px + pw * 0.5f, py + 5.0f, 0.98f, val_col, row->value);
        }
    }

    /* Scrollbar track + thumb when a tab has more than 7 rows (Controls). */
    if (snap->row_count > VITA_OPT_VISIBLE_ROWS) {
        const float sx = VITA_OPT_LIST_X + VITA_OPT_LIST_W + 10.0f;
        const float sy = VITA_OPT_LIST_Y;
        const float sh = (float) VITA_OPT_VISIBLE_ROWS * (VITA_OPT_ROW_H + VITA_OPT_ROW_GAP) - VITA_OPT_ROW_GAP;
        const float ratio = (float) VITA_OPT_VISIBLE_ROWS / (float) snap->row_count;
        const float th = sh * ratio;
        const float max_top = (float) (snap->row_count - VITA_OPT_VISIBLE_ROWS);
        const float ty = sy + (sh - th) * ((float) snap->scroll_top / max_top);
        melee_vgxm_draw_rect(sx, sy, 6.0f, sh, 960u, 544u, col_row_bg, MELEE_VGXM_BLEND_ALPHA);
        melee_vgxm_draw_rect(sx, ty, 6.0f, th, 960u, 544u, col_gold_outer, MELEE_VGXM_BLEND_ALPHA);
    }

    /* Bottom description bar (matching Melee's bottom info box). */
    {
        const float dy = VITA_OPT_PANEL_Y + VITA_OPT_PANEL_H - 54.0f;
        melee_vgxm_draw_rect(VITA_OPT_LIST_X, dy, VITA_OPT_PANEL_W - 48.0f, 26.0f,
                             960u, 544u, col_pill_dark, MELEE_VGXM_BLEND_ALPHA);
        draw_box_border(VITA_OPT_LIST_X, dy, VITA_OPT_PANEL_W - 48.0f, 26.0f,
                        1.0f, col_gold_inner);
        draw_text_centered(VITA_OPT_PANEL_X + VITA_OPT_PANEL_W * 0.5f, dy + 4.0f,
                           0.92f, col_text, snap->description);

        draw_text_centered(VITA_OPT_PANEL_X + VITA_OPT_PANEL_W * 0.5f, dy + 31.0f,
                           0.86f, col_muted,
                           "L/R TAB   D-PAD/STICK MOVE   LEFT/RIGHT CHANGE   X SELECT   O BACK   TOUCH OK");
    }

    /* Modal button-capture overlay when remapping a control. */
    if (snap->capturing) {
        const float mx = 230.0f, my = 212.0f, mw = 500.0f, mh = 120.0f;
        melee_vgxm_draw_rect(0.0f, 0.0f, 960.0f, 544.0f, 960u, 544u,
                             melee_vgxm_rgba8(0, 0, 0, 150), MELEE_VGXM_BLEND_ALPHA);
        melee_vgxm_draw_rect(mx, my, mw, mh, 960u, 544u,
                             melee_vgxm_rgba8(14, 22, 52, 248), MELEE_VGXM_BLEND_ALPHA);
        draw_box_border(mx, my, mw, mh, 2.5f, col_gold_outer);
        draw_text_centered(mx + mw * 0.5f, my + 24.0f, 1.15f, col_gold_text,
                           snap->capture_prompt);
        draw_text_centered(mx + mw * 0.5f, my + 62.0f, 0.92f, col_text,
                           "Press any Vita button to bind");
        draw_text_centered(mx + mw * 0.5f, my + 86.0f, 0.85f, col_muted,
                           "Press SELECT + START together to cancel");
    }
}

void melee_vita_ui_render_fps(float fps, float frame_ms, uint8_t mode)
{
    char buf[40];
    uint32_t fg;
    float w, x, y;
    if (mode == 0u)
        return;

    if (mode >= 2u) {
        snprintf(buf, sizeof(buf), "%.1f FPS  %.1f ms", (double) fps, (double) frame_ms);
    } else {
        snprintf(buf, sizeof(buf), "%.1f FPS", (double) fps);
    }

    if (fps >= 58.0f) {
        fg = melee_vgxm_rgba8(116, 242, 148, 255);
    } else if (fps >= 45.0f) {
        fg = melee_vgxm_rgba8(248, 214, 88, 255);
    } else {
        fg = melee_vgxm_rgba8(248, 108, 108, 255);
    }

    w = measure_text(buf, 0.92f) + 18.0f;
    x = 960.0f - w - 12.0f;
    y = 10.0f;
    melee_vgxm_draw_rect(x, y, w, 24.0f, 960u, 544u,
                         melee_vgxm_rgba8(8, 12, 26, 185), MELEE_VGXM_BLEND_ALPHA);
    draw_box_border(x, y, w, 24.0f, 1.0f, melee_vgxm_rgba8(232, 193, 90, 175));
    draw_text(x + 9.0f, y + 4.0f, 0.92f, fg, buf);
}
