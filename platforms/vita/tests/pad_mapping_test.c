#include "../game/pad_mapping.h"
#include "../game/pad_stick.h"

#include <assert.h>
#include <stdint.h>
#include <string.h>

static void test_defaults(void)
{
    uint8_t mapping[MELEE_VITA_BUTTON_COUNT];
    int i;
    melee_vita_pad_mapping_defaults(mapping);
    assert(melee_vita_pad_mapping_valid(mapping));
    assert(mapping[MELEE_VITA_BUTTON_CROSS] == MELEE_VITA_ACTION_A);
    assert(mapping[MELEE_VITA_BUTTON_SQUARE] == MELEE_VITA_ACTION_B);
    assert(mapping[MELEE_VITA_BUTTON_CIRCLE] == MELEE_VITA_ACTION_X);
    assert(mapping[MELEE_VITA_BUTTON_TRIANGLE] == MELEE_VITA_ACTION_Y);
    assert(mapping[MELEE_VITA_BUTTON_L] == MELEE_VITA_ACTION_Z);
    assert(mapping[MELEE_VITA_BUTTON_R] == MELEE_VITA_ACTION_R);
    assert(mapping[MELEE_VITA_BUTTON_SELECT] == MELEE_VITA_ACTION_L);
    assert(mapping[MELEE_VITA_BUTTON_START] == MELEE_VITA_ACTION_START);
    for (i = MELEE_VITA_ACTION_COUNT; i < MELEE_VITA_BUTTON_COUNT; ++i)
        assert(mapping[i] == MELEE_VITA_ACTION_UNBOUND);
}

static void test_stick_calibration(void)
{
    int8_t x = 1, y = 1;
    /* Resting center + Vita drift inside deadzone must snap to (0, 0). */
    melee_vita_calibrate_stick(128, 128, &x, &y, false);
    assert(x == 0 && y == 0);
    melee_vita_calibrate_stick(134, 122, &x, &y, false);
    assert(x == 0 && y == 0);
    /* Full right cardinal must reach GameCube +80 cleanly. */
    melee_vita_calibrate_stick(255, 128, &x, &y, false);
    assert(x == 80 && y == 0);
    /* Full up cardinal must invert Vita Y=0 to GameCube +80. */
    melee_vita_calibrate_stick(128, 0, &x, &y, false);
    assert(x == 0 && y == 80);
    /* 45-degree diagonal must stay on GameCube's r=80 circle (~57, 57). */
    melee_vita_calibrate_stick(255, 0, &x, &y, false);
    assert(x >= 55 && x <= 58 && y >= 55 && y <= 58);
    /* Half-throw tilt must stay in Melee's tilt range (below 0.80 dash = 64). */
    melee_vita_calibrate_stick(128 + 60, 128, &x, &y, false);
    assert(x >= 36 && x <= 44 && y == 0);
    /* C-stick slightly off center must reset to 0 cleanly. */
    melee_vita_calibrate_stick(128 + 12, 128, &x, &y, true);
    assert(x == 0 && y == 0);
}

static void test_assignment_swaps_duplicate(void)
{
    uint8_t mapping[MELEE_VITA_BUTTON_COUNT];
    melee_vita_pad_mapping_defaults(mapping);
    assert(melee_vita_pad_mapping_assign(
        mapping, MELEE_VITA_BUTTON_CROSS, MELEE_VITA_ACTION_Z));
    assert(mapping[MELEE_VITA_BUTTON_CROSS] == MELEE_VITA_ACTION_Z);
    assert(mapping[MELEE_VITA_BUTTON_L] == MELEE_VITA_ACTION_A);
    assert(melee_vita_pad_mapping_valid(mapping));
}

static void test_extra_button_replaces_existing_binding(void)
{
    uint8_t mapping[MELEE_VITA_BUTTON_COUNT];
    melee_vita_pad_mapping_defaults(mapping);
    assert(melee_vita_pad_mapping_assign(
        mapping, MELEE_VITA_BUTTON_L2, MELEE_VITA_ACTION_Z));
    assert(mapping[MELEE_VITA_BUTTON_L2] == MELEE_VITA_ACTION_Z);
    assert(mapping[MELEE_VITA_BUTTON_L] ==
           MELEE_VITA_ACTION_UNBOUND);
    assert(melee_vita_pad_mapping_valid(mapping));
}

static void test_legacy_mapping_migration(void)
{
    uint8_t mapping[MELEE_VITA_BUTTON_COUNT];
    uint8_t legacy[MELEE_VITA_LEGACY_BUTTON_COUNT];
    melee_vita_pad_mapping_defaults(mapping);
    memcpy(legacy, mapping, sizeof(legacy));
    assert(melee_vita_pad_mapping_migrate_v1(mapping, legacy));
    assert(melee_vita_pad_mapping_valid(mapping));
    assert(mapping[MELEE_VITA_BUTTON_L2] ==
           MELEE_VITA_ACTION_UNBOUND);
    assert(mapping[MELEE_VITA_BUTTON_R3] ==
           MELEE_VITA_ACTION_UNBOUND);
}

static void test_invalid_mapping(void)
{
    uint8_t mapping[MELEE_VITA_BUTTON_COUNT];
    melee_vita_pad_mapping_defaults(mapping);
    mapping[MELEE_VITA_BUTTON_CIRCLE] = MELEE_VITA_ACTION_A;
    assert(!melee_vita_pad_mapping_valid(mapping));
    assert(!melee_vita_pad_mapping_assign(
        mapping, MELEE_VITA_BUTTON_CROSS, MELEE_VITA_ACTION_B));
    melee_vita_pad_mapping_defaults(mapping);
    assert(!melee_vita_pad_mapping_assign(mapping, -1, MELEE_VITA_ACTION_A));
    assert(!melee_vita_pad_mapping_assign(
        mapping, MELEE_VITA_BUTTON_CROSS, MELEE_VITA_ACTION_COUNT));
    melee_vita_pad_mapping_defaults(mapping);
    mapping[MELEE_VITA_BUTTON_L2] = MELEE_VITA_ACTION_A;
    assert(!melee_vita_pad_mapping_valid(mapping));
}

int main(void)
{
    test_defaults();
    test_stick_calibration();
    test_assignment_swaps_duplicate();
    test_extra_button_replaces_existing_binding();
    test_legacy_mapping_migration();
    test_invalid_mapping();
    return 0;
}
