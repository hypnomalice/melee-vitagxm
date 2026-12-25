/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef MELEE_VITA_PAD_STICK_H
#define MELEE_VITA_PAD_STICK_H

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

/*
 * Vita-to-GameCube analog stick calibration for Super Smash Bros. Melee.
 *
 * Melee configures HSD_PadLibData with clamp_stickMin = 0, clamp_stickMax = 80,
 * and scale_stick = 80. Passing raw Vita [-127, 127] values clips the outer 37%
 * of Vita's already short stick throw and lets resting drift break neutral,
 * tilts, dash-dancing, and C-stick resets.
 *
 * This maps the usable physical ring [deadzone, outer_max] smoothly onto
 * GameCube's exact [0, 80] radius so 100% of Vita stick travel is usable,
 * cardinals cleanly hit (+/-80, 0), and 45-degree diagonals hit (~+/-57, +/-57).
 */
#define MELEE_VITA_STICK_GC_RADIUS 80.0f
#define MELEE_VITA_STICK_OUTER_RADIUS 110.0f
#define MELEE_VITA_MAIN_STICK_DEADZONE 10.0f
#define MELEE_VITA_C_STICK_DEADZONE 14.0f

static inline void melee_vita_calibrate_stick_ex(uint8_t raw_x,
                                                 uint8_t raw_y,
                                                 int8_t* out_x,
                                                 int8_t* out_y,
                                                 bool is_cstick,
                                                 float deadzone,
                                                 float sensitivity_pct)
{
    const float dx = (float) ((int) raw_x - 128);
    const float dy = (float) (128 - (int) raw_y);
    const float dz = deadzone < 0.0f ? 0.0f : (deadzone > 40.0f ? 40.0f : deadzone);
    const float sens = sensitivity_pct < 50.0f ? 50.0f
                     : (sensitivity_pct > 150.0f ? 150.0f : sensitivity_pct);
    float outer = MELEE_VITA_STICK_OUTER_RADIUS * (100.0f / sens);
    const float r = sqrtf(dx * dx + dy * dy);
    float t;
    float scale;
    int gx;
    int gy;

    if (outer < dz + 16.0f)
        outer = dz + 16.0f;
    if (r <= dz) {
        *out_x = 0;
        *out_y = 0;
        return;
    }

    t = (r - dz) / (outer - dz);
    if (t > 1.0f)
        t = 1.0f;

    /* Pure 1:1 linear response matching GameCube hardware: Melee already
     * applies its own ~0.2875 action deadzone and 0.80 dash/smash threshold,
     * so a nonlinear curve or heavy deadzone makes Vita's short stick feel
     * sluggish compared to a GameCube controller. */
    scale = (t * MELEE_VITA_STICK_GC_RADIUS) / r;

    gx = (int) lroundf(dx * scale);
    gy = (int) lroundf(dy * scale);

    if (gx > 80) gx = 80;
    if (gx < -80) gx = -80;
    if (gy > 80) gy = 80;
    if (gy < -80) gy = -80;

    *out_x = (int8_t) gx;
    *out_y = (int8_t) gy;
    (void) is_cstick;
}

static inline void melee_vita_calibrate_stick(uint8_t raw_x,
                                              uint8_t raw_y,
                                              int8_t* out_x,
                                              int8_t* out_y,
                                              bool is_cstick)
{
    melee_vita_calibrate_stick_ex(
        raw_x, raw_y, out_x, out_y, is_cstick,
        is_cstick ? MELEE_VITA_C_STICK_DEADZONE : MELEE_VITA_MAIN_STICK_DEADZONE,
        100.0f);
}

static inline void melee_vita_clamp_circle_axis(int8_t* x, int8_t* y, float radius)
{
    const float fx = (float) *x;
    const float fy = (float) *y;
    const float r = sqrtf(fx * fx + fy * fy);
    if (r > radius && r > 0.0f) {
        const float s = radius / r;
        *x = (int8_t) lroundf(fx * s);
        *y = (int8_t) lroundf(fy * s);
    }
}

#endif /* MELEE_VITA_PAD_STICK_H */
