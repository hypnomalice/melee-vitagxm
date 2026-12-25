/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../game/vita_options.h"
#include "../game/pad_stick.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    MeleeVitaOptions opt;
    uint8_t map[MELEE_VITA_BUTTON_COUNT];

    melee_vita_options_defaults(&opt);
    assert(melee_vita_options_validate(&opt));
    assert(opt.aspect_mode == MELEE_VITA_ASPECT_16_9_FULL);
    assert(opt.fps_overlay == MELEE_VITA_FPS_OFF);
    assert(opt.control_preset == MELEE_VITA_PRESET_ERGONOMIC);
    assert(opt.stick_deadzone == MELEE_VITA_DEADZONE_DEFAULT);
    assert(opt.stick_sensitivity == MELEE_VITA_SENSITIVITY_DEFAULT);
    assert(opt.tap_jump == 1u);
    assert(opt.audio_latency == MELEE_VITA_AUDIO_LOW);
    assert(opt.skip_opening == 0u);
    assert(opt.unlock_all == 0u);

    /* Reject malformed magic / version / out-of-range fields. */
    opt.magic = 0u;
    assert(!melee_vita_options_validate(&opt));
    melee_vita_options_defaults(&opt);
    opt.aspect_mode = MELEE_VITA_ASPECT_COUNT;
    assert(!melee_vita_options_validate(&opt));
    melee_vita_options_defaults(&opt);
    opt.stick_sensitivity = 50u;
    assert(!melee_vita_options_validate(&opt));
    melee_vita_options_defaults(&opt);
    opt.stick_deadzone = 40u;
    assert(!melee_vita_options_validate(&opt));

    /* Control presets validity & round-trip detection. */
    melee_vita_pad_mapping_defaults(map);
    assert(melee_vita_pad_mapping_valid(map));
    assert(melee_vita_pad_detect_preset(map) == MELEE_VITA_PRESET_ERGONOMIC);

    melee_vita_pad_mapping_gc_arc(map);
    assert(melee_vita_pad_mapping_valid(map));
    assert(map[MELEE_VITA_BUTTON_CIRCLE] == MELEE_VITA_ACTION_A);
    assert(map[MELEE_VITA_BUTTON_CROSS] == MELEE_VITA_ACTION_B);
    assert(map[MELEE_VITA_BUTTON_TRIANGLE] == MELEE_VITA_ACTION_Y);
    assert(map[MELEE_VITA_BUTTON_SQUARE] == MELEE_VITA_ACTION_X);
    assert(melee_vita_pad_detect_preset(map) == MELEE_VITA_PRESET_GC_ARC);

    assert(melee_vita_pad_mapping_assign(map, MELEE_VITA_BUTTON_L, MELEE_VITA_ACTION_R));
    assert(melee_vita_pad_detect_preset(map) == MELEE_VITA_PRESET_CUSTOM);

    printf("vita_options_test: PASS\n");
    return 0;
}
