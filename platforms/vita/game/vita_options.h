/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Dedicated VitaGXM user options (Display, Controls, Audio & QoL).
 * Stored in ux0:data/melee/options-vitagxm.bin (isolated from MLVITA002). */
#ifndef MELEE_VITA_OPTIONS_H
#define MELEE_VITA_OPTIONS_H

#include <stdbool.h>
#include <stdint.h>
#include "pad_mapping.h"

#define MELEE_VITA_OPTIONS_MAGIC 0x4F564758u /* 'XGVO' */
#define MELEE_VITA_OPTIONS_VERSION 1u

typedef enum MeleeVitaAspectMode {
    MELEE_VITA_ASPECT_16_9_FULL = 0,     /* Native 16:9 everywhere (menus + gameplay) */
    MELEE_VITA_ASPECT_16_9_GAMEPLAY = 1, /* 16:9 gameplay, 4:3 menus */
    MELEE_VITA_ASPECT_4_3_CLASSIC = 2,   /* 4:3 pillarboxed everywhere */
    MELEE_VITA_ASPECT_COUNT = 3
} MeleeVitaAspectMode;

typedef enum MeleeVitaFpsOverlayMode {
    MELEE_VITA_FPS_OFF = 0,
    MELEE_VITA_FPS_ONLY = 1,
    MELEE_VITA_FPS_MS = 2,
    MELEE_VITA_FPS_COUNT = 3
} MeleeVitaFpsOverlayMode;

typedef enum MeleeVitaControlPreset {
    MELEE_VITA_PRESET_ERGONOMIC = 0, /* Cross=A, Square=B, Circle=X, Triangle=Y */
    MELEE_VITA_PRESET_GC_ARC = 1,    /* Circle=A, Cross=B, Triangle=Y, Square=X */
    MELEE_VITA_PRESET_CUSTOM = 2,
    MELEE_VITA_PRESET_COUNT = 3
} MeleeVitaControlPreset;

typedef enum MeleeVitaAudioLatencyMode {
    MELEE_VITA_AUDIO_LOW = 0,  /* ~65 ms (1600 frames) */
    MELEE_VITA_AUDIO_SAFE = 1, /* ~110 ms (3200 frames) */
    MELEE_VITA_AUDIO_COUNT = 2
} MeleeVitaAudioLatencyMode;

#define MELEE_VITA_DEADZONE_MIN 0u
#define MELEE_VITA_DEADZONE_MAX 24u
#define MELEE_VITA_DEADZONE_DEFAULT 10u

#define MELEE_VITA_SENSITIVITY_MIN 75u
#define MELEE_VITA_SENSITIVITY_MAX 125u
#define MELEE_VITA_SENSITIVITY_DEFAULT 100u

typedef struct MeleeVitaOptions {
    uint32_t magic;
    uint32_t version;
    uint8_t aspect_mode;
    uint8_t fps_overlay;
    uint8_t control_preset;
    uint8_t stick_deadzone;
    uint8_t stick_sensitivity;
    uint8_t tap_jump;
    uint8_t audio_latency;
    uint8_t skip_opening;
    uint8_t unlock_all;
    uint8_t reserved[15];
} MeleeVitaOptions;

static inline void melee_vita_options_defaults(MeleeVitaOptions* opt)
{
    uint32_t i;
    if (opt == NULL) return;
    opt->magic = MELEE_VITA_OPTIONS_MAGIC;
    opt->version = MELEE_VITA_OPTIONS_VERSION;
    opt->aspect_mode = (uint8_t) MELEE_VITA_ASPECT_16_9_FULL;
    opt->fps_overlay = (uint8_t) MELEE_VITA_FPS_OFF;
    opt->control_preset = (uint8_t) MELEE_VITA_PRESET_ERGONOMIC;
    opt->stick_deadzone = MELEE_VITA_DEADZONE_DEFAULT;
    opt->stick_sensitivity = MELEE_VITA_SENSITIVITY_DEFAULT;
    opt->tap_jump = 1u;
    opt->audio_latency = (uint8_t) MELEE_VITA_AUDIO_LOW;
    opt->skip_opening = 0u;
    opt->unlock_all = 0u;
    for (i = 0u; i < sizeof(opt->reserved); ++i)
        opt->reserved[i] = 0u;
}

static inline bool melee_vita_options_validate(const MeleeVitaOptions* opt)
{
    if (opt == NULL) return false;
    if (opt->magic != MELEE_VITA_OPTIONS_MAGIC ||
        opt->version != MELEE_VITA_OPTIONS_VERSION) {
        return false;
    }
    if (opt->aspect_mode >= MELEE_VITA_ASPECT_COUNT) return false;
    if (opt->fps_overlay >= MELEE_VITA_FPS_COUNT) return false;
    if (opt->control_preset >= MELEE_VITA_PRESET_COUNT) return false;
    if (opt->stick_deadzone > MELEE_VITA_DEADZONE_MAX) return false;
    if (opt->stick_sensitivity < MELEE_VITA_SENSITIVITY_MIN ||
        opt->stick_sensitivity > MELEE_VITA_SENSITIVITY_MAX) {
        return false;
    }
    if (opt->tap_jump > 1u) return false;
    if (opt->audio_latency >= MELEE_VITA_AUDIO_COUNT) return false;
    if (opt->skip_opening > 1u) return false;
    if (opt->unlock_all > 1u) return false;
    return true;
}

static inline void melee_vita_pad_mapping_gc_arc(
    uint8_t mapping[MELEE_VITA_BUTTON_COUNT])
{
    /* GameCube Arc layout:
     *   Circle   -> A (primary center-right attack)
     *   Cross    -> B (lower-left special)
     *   Triangle -> Y (top jump)
     *   Square   -> X (secondary jump)
     *   L/R/Select/Start preserved. */
    static const uint8_t gc_arc[MELEE_VITA_BUTTON_COUNT] = {
        MELEE_VITA_ACTION_B,       /* CROSS    */
        MELEE_VITA_ACTION_A,       /* CIRCLE   */
        MELEE_VITA_ACTION_X,       /* SQUARE   */
        MELEE_VITA_ACTION_Y,       /* TRIANGLE */
        MELEE_VITA_ACTION_Z,       /* L        */
        MELEE_VITA_ACTION_R,       /* R        */
        MELEE_VITA_ACTION_L,       /* SELECT   */
        MELEE_VITA_ACTION_START,   /* START    */
        MELEE_VITA_ACTION_UNBOUND, /* L2       */
        MELEE_VITA_ACTION_UNBOUND, /* R2       */
        MELEE_VITA_ACTION_UNBOUND, /* L3       */
        MELEE_VITA_ACTION_UNBOUND, /* R3       */
    };
    int i;
    for (i = 0; i < MELEE_VITA_BUTTON_COUNT; ++i)
        mapping[i] = gc_arc[i];
}

static inline uint8_t melee_vita_pad_detect_preset(
    const uint8_t mapping[MELEE_VITA_BUTTON_COUNT])
{
    uint8_t ref[MELEE_VITA_BUTTON_COUNT];
    int i;
    bool match;

    melee_vita_pad_mapping_defaults(ref);
    match = true;
    for (i = 0; i < MELEE_VITA_BUTTON_COUNT; ++i) {
        if (mapping[i] != ref[i]) { match = false; break; }
    }
    if (match) return (uint8_t) MELEE_VITA_PRESET_ERGONOMIC;

    melee_vita_pad_mapping_gc_arc(ref);
    match = true;
    for (i = 0; i < MELEE_VITA_BUTTON_COUNT; ++i) {
        if (mapping[i] != ref[i]) { match = false; break; }
    }
    if (match) return (uint8_t) MELEE_VITA_PRESET_GC_ARC;

    return (uint8_t) MELEE_VITA_PRESET_CUSTOM;
}

/* Runtime accessors implemented in vita_options.c */
void melee_vita_options_init(void);
void melee_vita_options_save(void);
const MeleeVitaOptions* melee_vita_options_get(void);
MeleeVitaOptions* melee_vita_options_mut(void);

int melee_vita_options_aspect_mode(void);
int melee_vita_options_fps_overlay(void);
int melee_vita_options_stick_deadzone(void);
int melee_vita_options_stick_sensitivity(void);
bool melee_vita_options_tap_jump(void);
int melee_vita_options_audio_latency(void);
bool melee_vita_options_skip_opening(void);
bool melee_vita_options_unlock_all(void);

void melee_vita_options_set_aspect_mode(int mode);
void melee_vita_options_set_fps_overlay(int mode);
void melee_vita_options_set_stick_deadzone(int dz);
void melee_vita_options_set_stick_sensitivity(int sens);
void melee_vita_options_set_tap_jump(bool enabled);
void melee_vita_options_set_audio_latency(int mode);
void melee_vita_options_set_skip_opening(bool enabled);
void melee_vita_options_set_unlock_all(bool enabled);
void melee_vita_options_reset_defaults(void);

#endif /* MELEE_VITA_OPTIONS_H */
