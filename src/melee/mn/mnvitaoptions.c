/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Native-feeling Melee sub-menu for VitaGXM Options.
 *
 * Uses Melee's real sub-menu transition (cur_menu = 0x15, identical to
 * mndeflicker.c) so the parent Options menu slides smoothly out over Melee's
 * live animated 3D grid, and publishes a lock-free snapshot to VitaGXM's
 * native 960x544 UI renderer. */
#include "mnvitaoptions.h"

#ifdef TARGET_VITA

#include "inlines.h"
#include "mnmain.h"
#include "types.h"
#include <melee/lb/lbaudio_ax.h>
#include <sysdolphin/baselib/gobj.h>
#include <sysdolphin/baselib/gobjplink.h>
#include <sysdolphin/baselib/gobjproc.h>

#include "gxm_game.h"
#include "gxm_resolution.h"
#include "pad_vita.h"
#include "vita_options.h"
#include "vita_ui_draw.h"

#include <stdio.h>
#include <string.h>

#define VITA_CAPTURE_NONE (-1)

typedef struct VitaOptionsMenuState {
    u8 tab;
    u8 row;
    u8 scroll_top;
    s8 capture_action;
} VitaOptionsMenuState;

static VitaOptionsMenuState s_state;

static const char* res_label(int option, bool is_menu)
{
    switch (option) {
    case MELEE_VITA_RESOLUTION_NATIVE: return "960x544 (100%)";
    case MELEE_VITA_RESOLUTION_75:     return "720x408 (75%)";
    case MELEE_VITA_RESOLUTION_60:     return is_menu ? "576x328 (60% Fast)" : "576x328 (60%)";
    case MELEE_VITA_RESOLUTION_50:     return "480x272 (50%)";
    default:                           return "960x544 (100%)";
    }
}

static const char* aspect_label(int mode)
{
    switch (mode) {
    case MELEE_VITA_ASPECT_16_9_FULL:     return "16:9 Full";
    case MELEE_VITA_ASPECT_16_9_GAMEPLAY: return "16:9 Gameplay Only";
    case MELEE_VITA_ASPECT_4_3_CLASSIC:   return "4:3 Classic";
    default:                              return "16:9 Full";
    }
}

static const char* fps_label(int mode)
{
    switch (mode) {
    case MELEE_VITA_FPS_OFF:  return "Off";
    case MELEE_VITA_FPS_ONLY: return "FPS";
    case MELEE_VITA_FPS_MS:   return "FPS + ms";
    default:                  return "Off";
    }
}

static const char* preset_label(int preset)
{
    switch (preset) {
    case MELEE_VITA_PRESET_ERGONOMIC: return "Vita Ergonomic";
    case MELEE_VITA_PRESET_GC_ARC:    return "GameCube Arc";
    case MELEE_VITA_PRESET_CUSTOM:    return "Custom";
    default:                          return "Vita Ergonomic";
    }
}

static const char* action_label(int action)
{
    static const char* const names[MELEE_VITA_ACTION_COUNT] = {
        "Attack (GC A)",
        "Special (GC B)",
        "Jump (GC X)",
        "Jump (GC Y)",
        "Shield (GC L)",
        "Shield (GC R)",
        "Grab (GC Z)",
        "Pause (GC START)",
    };
    if (action < 0 || action >= MELEE_VITA_ACTION_COUNT) return "?";
    return names[action];
}

static const char* phys_button_name(int btn)
{
    static const char* const names[MELEE_VITA_BUTTON_COUNT] = {
        "CROSS", "CIRCLE", "SQUARE", "TRIANGLE",
        "L", "R", "SELECT", "START",
        "L2", "R2", "L3", "R3",
    };
    if (btn < 0 || btn >= MELEE_VITA_BUTTON_COUNT) return "UNBOUND";
    return names[btn];
}

static u8 tab_row_count(u8 tab)
{
    if (tab == 0u) return 5u;  /* Display */
    if (tab == 1u) return 13u; /* Controls: 4 settings + 8 remaps + reset */
    return 4u;                 /* Audio & QoL */
}

static void clamp_scroll(void)
{
    const u8 count = tab_row_count(s_state.tab);
    if (s_state.row >= count)
        s_state.row = (u8) (count - 1u);
    if (count <= VITA_OPT_VISIBLE_ROWS) {
        s_state.scroll_top = 0u;
        return;
    }
    if (s_state.row < s_state.scroll_top)
        s_state.scroll_top = s_state.row;
    if (s_state.row >= s_state.scroll_top + VITA_OPT_VISIBLE_ROWS)
        s_state.scroll_top = (u8) (s_state.row - VITA_OPT_VISIBLE_ROWS + 1u);
    if (s_state.scroll_top + VITA_OPT_VISIBLE_ROWS > count)
        s_state.scroll_top = (u8) (count - VITA_OPT_VISIBLE_ROWS);
}

static void set_row(MeleeVitaUiRow* r, const char* label, const char* value,
                    u8 is_action, u8 badge)
{
    snprintf(r->label, sizeof(r->label), "%s", label);
    snprintf(r->value, sizeof(r->value), "%s", value != NULL ? value : "");
    r->is_action = is_action;
    r->is_on_badge = badge;
}

static void publish_snapshot(void)
{
    MeleeVitaOptionsUiSnapshot snap;
    memset(&snap, 0, sizeof(snap));
    clamp_scroll();

    snap.active = 1u;
    snap.tab = s_state.tab;
    snap.selected_row = s_state.row;
    snap.scroll_top = s_state.scroll_top;
    snap.row_count = tab_row_count(s_state.tab);

    if (s_state.tab == 0u) {
        const int aspect = melee_vita_options_aspect_mode();
        const int fps = melee_vita_options_fps_overlay();
        set_row(&snap.rows[0], "Gameplay & CSS Resolution",
                res_label(g_melee_vita_gameplay_resolution_option, false), 0u, 0u);
        set_row(&snap.rows[1], "Title & Main Menu Resolution",
                res_label(g_melee_vita_menu_resolution_option, true), 0u, 0u);
        set_row(&snap.rows[2], "Aspect Ratio", aspect_label(aspect), 0u, 0u);
        set_row(&snap.rows[3], "FPS Overlay", fps_label(fps), 0u,
                fps != MELEE_VITA_FPS_OFF ? 1u : 2u);
        set_row(&snap.rows[4], "Reset Display Defaults", "", 1u, 0u);

        switch (s_state.row) {
        case 0: snprintf(snap.description, sizeof(snap.description),
                         "Internal resolution for matches, CSS & SSS (960x544 runs 60 FPS in 1v1)"); break;
        case 1: snprintf(snap.description, sizeof(snap.description),
                         "Resolution for translucent Title/Main Menu (576x328 locks 60 FPS on SGX543)"); break;
        case 2: snprintf(snap.description, sizeof(snap.description),
                         "Choose unstretched 16:9 everywhere, gameplay-only 16:9, or classic 4:3"); break;
        case 3: snprintf(snap.description, sizeof(snap.description),
                         "Display a live native-resolution FPS / frame-time corner counter"); break;
        default: snprintf(snap.description, sizeof(snap.description),
                          "Restore Gameplay 960x544, Menu 576x328, 16:9 Full, FPS Overlay Off"); break;
        }
    } else if (s_state.tab == 1u) {
        const int preset = melee_vita_pad_get_preset();
        const bool tap = melee_vita_options_tap_jump();
        const int dz = melee_vita_options_stick_deadzone();
        const int sens = melee_vita_options_stick_sensitivity();
        char num_buf[24];
        int a;

        set_row(&snap.rows[0], "Control Preset", preset_label(preset), 0u, 0u);
        set_row(&snap.rows[1], "Tap Jump (L-Stick Up)", tap ? "On" : "Off", 0u,
                tap ? 1u : 2u);
        snprintf(num_buf, sizeof(num_buf), "%d", dz);
        set_row(&snap.rows[2], "Stick Deadzone", num_buf, 0u, 0u);
        snprintf(num_buf, sizeof(num_buf), "%d%%", sens);
        set_row(&snap.rows[3], "Stick Sensitivity", num_buf, 0u, 0u);

        for (a = 0; a < MELEE_VITA_ACTION_COUNT; ++a) {
            const int phys = melee_vita_pad_get_physical_button_for_action(a);
            set_row(&snap.rows[4 + a], action_label(a), phys_button_name(phys), 0u, 0u);
        }
        set_row(&snap.rows[12], "Reset Control Defaults", "", 1u, 0u);

        if (s_state.row == 0) {
            snprintf(snap.description, sizeof(snap.description),
                     "Vita Ergonomic (X=A, []=B, O=X, /\\=Y) or GameCube Arc (O=A, X=B, /\\=Y, []=X)");
        } else if (s_state.row == 1) {
            snprintf(snap.description, sizeof(snap.description),
                     "Toggle jumping by flicking Left Stick up (human players only; X/Y still jump)");
        } else if (s_state.row == 2) {
            snprintf(snap.description, sizeof(snap.description),
                     "Center deadzone radius (0-24, default 10) to prevent stick drift");
        } else if (s_state.row == 3) {
            snprintf(snap.description, sizeof(snap.description),
                     "Stick throw scaling (75%%-125%%, default 100%%) for dashes and tilts");
        } else if (s_state.row < 12) {
            snprintf(snap.description, sizeof(snap.description),
                     "Press X or tap to rebind this GameCube button (swaps if already bound)");
        } else {
            snprintf(snap.description, sizeof(snap.description),
                     "Restore Vita Ergonomic bindings, Tap Jump On, Deadzone 10, Sensitivity 100%%");
        }
    } else {
        const int lat = melee_vita_options_audio_latency();
        const bool skip = melee_vita_options_skip_opening();
        const bool unlock = melee_vita_options_unlock_all();
        set_row(&snap.rows[0], "Audio Latency",
                lat == MELEE_VITA_AUDIO_SAFE ? "Safe (~110 ms)" : "Low (~65 ms)", 0u, 0u);
        set_row(&snap.rows[1], "Skip Opening Movie", skip ? "On" : "Off", 0u,
                skip ? 1u : 2u);
        set_row(&snap.rows[2], "Unlock All (Chars & Stages)", unlock ? "On" : "Off", 0u,
                unlock ? 1u : 2u);
        set_row(&snap.rows[3], "Reset All Vita Options", "", 1u, 0u);

        switch (s_state.row) {
        case 0: snprintf(snap.description, sizeof(snap.description),
                         "Low (~65 ms) for crisp hit feedback; Safe (~110 ms) if audio crackles"); break;
        case 1: snprintf(snap.description, sizeof(snap.description),
                         "Boot straight to the Title Screen instead of playing the opening movie"); break;
        case 2: snprintf(snap.description, sizeof(snap.description),
                         "Non-destructively unlock all fighters and stages (never alters save file)"); break;
        default: snprintf(snap.description, sizeof(snap.description),
                          "Restore every Display, Control, Audio & QoL option to defaults"); break;
        }
    }

    if (s_state.capture_action != VITA_CAPTURE_NONE) {
        snap.capturing = 1u;
        snprintf(snap.capture_prompt, sizeof(snap.capture_prompt),
                 "REMAP: %s", action_label(s_state.capture_action));
    }

    melee_vita_ui_set_options_snapshot(&snap);
}

static void adjust_row(int dir)
{
    const int step = (dir == 0) ? 1 : dir;
    if (s_state.tab == 0u) {
        if (s_state.row == 0u) {
            const int prev = g_melee_vita_gameplay_resolution_option;
            g_melee_vita_gameplay_resolution_option =
                (prev + step + MELEE_VITA_RESOLUTION_OPTION_COUNT) %
                MELEE_VITA_RESOLUTION_OPTION_COUNT;
            if (!melee_vita_gxm_apply_resolution_options())
                g_melee_vita_gameplay_resolution_option = prev;
        } else if (s_state.row == 1u) {
            const int prev = g_melee_vita_menu_resolution_option;
            g_melee_vita_menu_resolution_option =
                (prev + step + MELEE_VITA_RESOLUTION_OPTION_COUNT) %
                MELEE_VITA_RESOLUTION_OPTION_COUNT;
            if (!melee_vita_gxm_apply_resolution_options())
                g_melee_vita_menu_resolution_option = prev;
        } else if (s_state.row == 2u) {
            int m = (melee_vita_options_aspect_mode() + step + MELEE_VITA_ASPECT_COUNT) %
                    MELEE_VITA_ASPECT_COUNT;
            melee_vita_options_set_aspect_mode(m);
        } else if (s_state.row == 3u) {
            int f = (melee_vita_options_fps_overlay() + step + MELEE_VITA_FPS_COUNT) %
                    MELEE_VITA_FPS_COUNT;
            melee_vita_options_set_fps_overlay(f);
        } else if (s_state.row == 4u && dir == 0) {
            g_melee_vita_gameplay_resolution_option = MELEE_VITA_RESOLUTION_NATIVE;
            g_melee_vita_menu_resolution_option = MELEE_VITA_RESOLUTION_60;
            melee_vita_gxm_apply_resolution_options();
            melee_vita_options_set_aspect_mode(MELEE_VITA_ASPECT_16_9_FULL);
            melee_vita_options_set_fps_overlay(MELEE_VITA_FPS_OFF);
        }
    } else if (s_state.tab == 1u) {
        if (s_state.row == 0u) {
            int cur = melee_vita_pad_get_preset();
            int next;
            if (cur == MELEE_VITA_PRESET_ERGONOMIC)
                next = MELEE_VITA_PRESET_GC_ARC;
            else
                next = MELEE_VITA_PRESET_ERGONOMIC;
            melee_vita_pad_apply_preset(next);
        } else if (s_state.row == 1u) {
            melee_vita_options_set_tap_jump(!melee_vita_options_tap_jump());
        } else if (s_state.row == 2u) {
            int dz = melee_vita_options_stick_deadzone() + (dir == 0 ? 2 : dir * 2);
            if (dz > (int) MELEE_VITA_DEADZONE_MAX) dz = (int) MELEE_VITA_DEADZONE_MIN;
            if (dz < (int) MELEE_VITA_DEADZONE_MIN) dz = (int) MELEE_VITA_DEADZONE_MAX;
            melee_vita_options_set_stick_deadzone(dz);
        } else if (s_state.row == 3u) {
            int sens = melee_vita_options_stick_sensitivity() + (dir == 0 ? 5 : dir * 5);
            if (sens > (int) MELEE_VITA_SENSITIVITY_MAX) sens = (int) MELEE_VITA_SENSITIVITY_MIN;
            if (sens < (int) MELEE_VITA_SENSITIVITY_MIN) sens = (int) MELEE_VITA_SENSITIVITY_MAX;
            melee_vita_options_set_stick_sensitivity(sens);
        } else if (s_state.row >= 4u && s_state.row < 12u) {
            if (dir == 0) {
                s_state.capture_action = (s8) (s_state.row - 4u);
            }
        } else if (s_state.row == 12u && dir == 0) {
            melee_vita_pad_reset_mapping();
            melee_vita_options_set_tap_jump(true);
            melee_vita_options_set_stick_deadzone(MELEE_VITA_DEADZONE_DEFAULT);
            melee_vita_options_set_stick_sensitivity(MELEE_VITA_SENSITIVITY_DEFAULT);
        }
    } else {
        if (s_state.row == 0u) {
            int lat = (melee_vita_options_audio_latency() + 1) % MELEE_VITA_AUDIO_COUNT;
            melee_vita_options_set_audio_latency(lat);
        } else if (s_state.row == 1u) {
            melee_vita_options_set_skip_opening(!melee_vita_options_skip_opening());
        } else if (s_state.row == 2u) {
            melee_vita_options_set_unlock_all(!melee_vita_options_unlock_all());
        } else if (s_state.row == 3u && dir == 0) {
            g_melee_vita_gameplay_resolution_option = MELEE_VITA_RESOLUTION_NATIVE;
            g_melee_vita_menu_resolution_option = MELEE_VITA_RESOLUTION_60;
            melee_vita_gxm_apply_resolution_options();
            melee_vita_pad_reset_mapping();
            melee_vita_options_reset_defaults();
        }
    }
}

static void close_menu(HSD_GObj* gobj)
{
    sfxBack();
    melee_vita_ui_set_options_snapshot(NULL);
    mn_804A04F0.entering_menu = 0;
    mn_80229894(4, 2, 3);
    HSD_GObjFree(gobj);
}

static void mnVitaOptions_Think(HSD_GObj* gobj)
{
    u64 events;
    int tx, ty;
    const uint32_t raw_trig = melee_vita_pad_raw_buttons_triggered();
    const uint32_t raw_held = melee_vita_pad_raw_buttons_held();

    if (mn_804A04F0.cur_menu != 0x15) {
        melee_vita_ui_set_options_snapshot(NULL);
        HSD_GObjFree(gobj);
        return;
    }

    if (mn_804D6BC8.cooldown != 0) {
        Menu_DecrementAnimTimer();
        publish_snapshot();
        return;
    }

    /* Handle button capture modal first. */
    if (s_state.capture_action != VITA_CAPTURE_NONE) {
        /* SELECT + START cancels capture */
        if ((raw_held & 0x00000009u) == 0x00000009u) {
            sfxBack();
            s_state.capture_action = VITA_CAPTURE_NONE;
            publish_snapshot();
            return;
        }
        if (raw_trig != 0u) {
            const int phys = melee_vita_pad_physical_button_from_raw(raw_trig);
            if (phys >= 0) {
                if (melee_vita_pad_set_mapping(phys, s_state.capture_action)) {
                    sfxForward();
                } else {
                    sfxBack();
                }
                s_state.capture_action = VITA_CAPTURE_NONE;
                publish_snapshot();
            }
        }
        return;
    }

    /* Native 960x544 touch input! */
    if (melee_vita_pad_touch_triggered(&tx, &ty)) {
        const float fx = (float) tx;
        const float fy = (float) ty;
        /* Tap outside panel -> Back */
        if (fx < VITA_OPT_PANEL_X || fx > VITA_OPT_PANEL_X + VITA_OPT_PANEL_W ||
            fy < VITA_OPT_PANEL_Y || fy > VITA_OPT_PANEL_Y + VITA_OPT_PANEL_H)
        {
            close_menu(gobj);
            return;
        }
        /* Tabs */
        if (fy >= VITA_OPT_TAB_Y && fy <= VITA_OPT_TAB_Y + VITA_OPT_TAB_H) {
            int t;
            for (t = 0; t < 3; ++t) {
                const float x0 = VITA_OPT_TAB_X0 + (float) t * (VITA_OPT_TAB_W + VITA_OPT_TAB_GAP);
                if (fx >= x0 && fx <= x0 + VITA_OPT_TAB_W) {
                    if (s_state.tab != (u8) t) {
                        sfxMove();
                        s_state.tab = (u8) t;
                        s_state.row = 0u;
                        s_state.scroll_top = 0u;
                        publish_snapshot();
                    }
                    return;
                }
            }
        }
        /* Rows */
        if (fx >= VITA_OPT_LIST_X && fx <= VITA_OPT_LIST_X + VITA_OPT_LIST_W &&
            fy >= VITA_OPT_LIST_Y)
        {
            const float rel = fy - VITA_OPT_LIST_Y;
            const int vis = (int) (rel / (VITA_OPT_ROW_H + VITA_OPT_ROW_GAP));
            const int idx = (int) s_state.scroll_top + vis;
            if (vis >= 0 && vis < VITA_OPT_VISIBLE_ROWS &&
                idx < (int) tab_row_count(s_state.tab))
            {
                s_state.row = (u8) idx;
                if (fx >= VITA_OPT_VAL_X && fx < VITA_OPT_VAL_X + VITA_OPT_VAL_W * 0.5f) {
                    sfxMove();
                    adjust_row(-1);
                } else if (fx >= VITA_OPT_VAL_X + VITA_OPT_VAL_W * 0.5f) {
                    sfxMove();
                    adjust_row(1);
                } else {
                    sfxForward();
                    adjust_row(0);
                }
                publish_snapshot();
                return;
            }
        }
    }

    events = Menu_GetAllInputs();
    if (events & MenuInput_Back) {
        close_menu(gobj);
        return;
    }
    if (melee_vita_pad_physical_button_from_raw(raw_trig) == MELEE_VITA_BUTTON_L)
    {
        sfxMove();
        s_state.tab = (u8) ((s_state.tab + 2u) % 3u);
        s_state.row = 0u;
        s_state.scroll_top = 0u;
        publish_snapshot();
        return;
    }
    if (melee_vita_pad_physical_button_from_raw(raw_trig) == MELEE_VITA_BUTTON_R)
    {
        sfxMove();
        s_state.tab = (u8) ((s_state.tab + 1u) % 3u);
        s_state.row = 0u;
        s_state.scroll_top = 0u;
        publish_snapshot();
        return;
    }
    if (events & MenuInput_Up) {
        const u8 cnt = tab_row_count(s_state.tab);
        sfxMove();
        s_state.row = (u8) ((s_state.row + cnt - 1u) % cnt);
        publish_snapshot();
        return;
    }
    if (events & MenuInput_Down) {
        const u8 cnt = tab_row_count(s_state.tab);
        sfxMove();
        s_state.row = (u8) ((s_state.row + 1u) % cnt);
        publish_snapshot();
        return;
    }
    if (events & MenuInput_Left) {
        sfxMove();
        adjust_row(-1);
        publish_snapshot();
        return;
    }
    if (events & MenuInput_Right) {
        sfxMove();
        adjust_row(1);
        publish_snapshot();
        return;
    }
    if (events & MenuInput_AButton) {
        sfxForward();
        adjust_row(0);
        publish_snapshot();
        return;
    }

    publish_snapshot();
}

void mnVitaOptions_Enter(HSD_GObj* parent_gp)
{
    HSD_GObjProc* proc;
    mn_804D6BC8.cooldown = 5;
    mn_804A04F0.prev_menu = mn_804A04F0.cur_menu;
    mn_804A04F0.cur_menu = 0x15;
    mn_804A04F0.hovered_selection = 0;

    s_state.tab = 0u;
    s_state.row = 0u;
    s_state.scroll_top = 0u;
    s_state.capture_action = VITA_CAPTURE_NONE;

    if (parent_gp != NULL) {
        HSD_GObjFree(parent_gp);
    }

    publish_snapshot();
    proc = HSD_GObj_SetupProc(GObj_Create(0, 1, 0x80), mnVitaOptions_Think, 0);
    proc->flags_3 = HSD_GObj_804D783C;
}

#else
void mnVitaOptions_Enter(HSD_GObj* parent_gp) { (void) parent_gp; }
#endif
