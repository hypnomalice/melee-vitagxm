/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "vita_options.h"
#include "../vita_log.h"

#include <stdio.h>
#include <string.h>

#define VITA_OPTIONS_CONFIG_PATH "ux0:data/melee/options-vitagxm.bin"
#define VITA_OPTIONS_CONFIG_TEMP_PATH "ux0:data/melee/options-vitagxm.tmp"

static MeleeVitaOptions s_options;
static bool s_loaded = false;

extern void pc_widescreen_set_mode(int mode);
extern void melee_vita_widescreen_refresh_scene(void);

static void apply_aspect_mode_now(void)
{
    if (s_options.aspect_mode == MELEE_VITA_ASPECT_4_3_CLASSIC) {
        pc_widescreen_set_mode(0);
    } else {
        pc_widescreen_set_mode(1);
    }
    melee_vita_widescreen_refresh_scene();
}

void melee_vita_options_init(void)
{
    MeleeVitaOptions loaded;
    FILE* file;
    bool valid = false;

    if (s_loaded)
        return;

    melee_vita_options_defaults(&s_options);
    file = fopen(VITA_OPTIONS_CONFIG_PATH, "rb");
    if (file != NULL) {
        valid = fread(&loaded, sizeof(loaded), 1u, file) == 1u &&
                fgetc(file) == EOF &&
                melee_vita_options_validate(&loaded);
        fclose(file);
        if (valid) {
            s_options = loaded;
        } else {
            melee_vita_log_info(
                "[OPT] ignored malformed options-vitagxm.bin; using defaults");
        }
    }
    s_loaded = true;
    apply_aspect_mode_now();
}

void melee_vita_options_save(void)
{
    FILE* file;
    bool ok;
    if (!s_loaded)
        melee_vita_options_init();
    s_options.magic = MELEE_VITA_OPTIONS_MAGIC;
    s_options.version = MELEE_VITA_OPTIONS_VERSION;
    file = fopen(VITA_OPTIONS_CONFIG_TEMP_PATH, "wb");
    ok = file != NULL;
    if (ok)
        ok = fwrite(&s_options, sizeof(s_options), 1u, file) == 1u;
    if (file != NULL && fclose(file) != 0)
        ok = false;
    if (!ok) {
        remove(VITA_OPTIONS_CONFIG_TEMP_PATH);
        melee_vita_log_info("[OPT] failed to write options-vitagxm.bin");
        return;
    }
    remove(VITA_OPTIONS_CONFIG_PATH);
    if (rename(VITA_OPTIONS_CONFIG_TEMP_PATH, VITA_OPTIONS_CONFIG_PATH) != 0) {
        remove(VITA_OPTIONS_CONFIG_TEMP_PATH);
        melee_vita_log_info("[OPT] failed to commit options-vitagxm.bin");
    }
}

const MeleeVitaOptions* melee_vita_options_get(void)
{
    if (!s_loaded) melee_vita_options_init();
    return &s_options;
}

MeleeVitaOptions* melee_vita_options_mut(void)
{
    if (!s_loaded) melee_vita_options_init();
    return &s_options;
}

int melee_vita_options_aspect_mode(void)
{
    if (!s_loaded) melee_vita_options_init();
    return (int) s_options.aspect_mode;
}

int melee_vita_options_fps_overlay(void)
{
    if (!s_loaded) melee_vita_options_init();
    return (int) s_options.fps_overlay;
}

int melee_vita_options_stick_deadzone(void)
{
    if (!s_loaded) melee_vita_options_init();
    return (int) s_options.stick_deadzone;
}

int melee_vita_options_stick_sensitivity(void)
{
    if (!s_loaded) melee_vita_options_init();
    return (int) s_options.stick_sensitivity;
}

bool melee_vita_options_tap_jump(void)
{
    if (!s_loaded) melee_vita_options_init();
    return s_options.tap_jump != 0u;
}

int melee_vita_options_audio_latency(void)
{
    if (!s_loaded) melee_vita_options_init();
    return (int) s_options.audio_latency;
}

bool melee_vita_options_skip_opening(void)
{
    if (!s_loaded) melee_vita_options_init();
    return s_options.skip_opening != 0u;
}

bool melee_vita_options_unlock_all(void)
{
    if (!s_loaded) melee_vita_options_init();
    return s_options.unlock_all != 0u;
}

void melee_vita_options_set_aspect_mode(int mode)
{
    if (!s_loaded) melee_vita_options_init();
    if (mode < 0 || mode >= MELEE_VITA_ASPECT_COUNT) return;
    s_options.aspect_mode = (uint8_t) mode;
    apply_aspect_mode_now();
    melee_vita_options_save();
}

void melee_vita_options_set_fps_overlay(int mode)
{
    if (!s_loaded) melee_vita_options_init();
    if (mode < 0 || mode >= MELEE_VITA_FPS_COUNT) return;
    s_options.fps_overlay = (uint8_t) mode;
    melee_vita_options_save();
}

void melee_vita_options_set_stick_deadzone(int dz)
{
    if (!s_loaded) melee_vita_options_init();
    if (dz < (int) MELEE_VITA_DEADZONE_MIN) dz = (int) MELEE_VITA_DEADZONE_MIN;
    if (dz > (int) MELEE_VITA_DEADZONE_MAX) dz = (int) MELEE_VITA_DEADZONE_MAX;
    s_options.stick_deadzone = (uint8_t) dz;
    melee_vita_options_save();
}

void melee_vita_options_set_stick_sensitivity(int sens)
{
    if (!s_loaded) melee_vita_options_init();
    if (sens < (int) MELEE_VITA_SENSITIVITY_MIN) sens = (int) MELEE_VITA_SENSITIVITY_MIN;
    if (sens > (int) MELEE_VITA_SENSITIVITY_MAX) sens = (int) MELEE_VITA_SENSITIVITY_MAX;
    s_options.stick_sensitivity = (uint8_t) sens;
    melee_vita_options_save();
}

void melee_vita_options_set_tap_jump(bool enabled)
{
    if (!s_loaded) melee_vita_options_init();
    s_options.tap_jump = enabled ? 1u : 0u;
    melee_vita_options_save();
}

void melee_vita_options_set_audio_latency(int mode)
{
    if (!s_loaded) melee_vita_options_init();
    if (mode < 0 || mode >= MELEE_VITA_AUDIO_COUNT) return;
    s_options.audio_latency = (uint8_t) mode;
    melee_vita_options_save();
}

void melee_vita_options_set_skip_opening(bool enabled)
{
    if (!s_loaded) melee_vita_options_init();
    s_options.skip_opening = enabled ? 1u : 0u;
    melee_vita_options_save();
}

void melee_vita_options_set_unlock_all(bool enabled)
{
    if (!s_loaded) melee_vita_options_init();
    s_options.unlock_all = enabled ? 1u : 0u;
    melee_vita_options_save();
}

void melee_vita_options_reset_defaults(void)
{
    melee_vita_options_defaults(&s_options);
    s_loaded = true;
    apply_aspect_mode_now();
    melee_vita_options_save();
}
