/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../game/texture_compact.h"
#include "../texture_decoder.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t make_rgba(uint32_t r, uint32_t g, uint32_t b, uint32_t a)
{
    return r | (g << 8) | (b << 16) | (a << 24);
}

static uint32_t expand_rgb565(uint16_t v)
{
    const uint32_t r5 = v >> 11;
    const uint32_t g6 = (v >> 5) & 0x3fu;
    const uint32_t b5 = v & 0x1fu;
    return make_rgba((r5 << 3) | (r5 >> 2),
                     (g6 << 2) | (g6 >> 4),
                     (b5 << 3) | (b5 >> 2), 255u);
}

static uint32_t mix_rgba(uint32_t a, uint32_t b, uint32_t aw, uint32_t bw, uint32_t div)
{
    return make_rgba((((a & 0xffu) * aw + (b & 0xffu) * bw) / div),
                     ((((a >> 8) & 0xffu) * aw + ((b >> 8) & 0xffu) * bw) / div),
                     ((((a >> 16) & 0xffu) * aw + ((b >> 16) & 0xffu) * bw) / div),
                     255u);
}

/* Independent standard little-endian DXT1 / GXM UBC1_ABGR decoder. */
static void decode_ubc1_swizzled_to_rgba(
    const uint8_t* swiz_ubc1, uint32_t w, uint32_t h, uint32_t* rgba_out)
{
    const uint32_t bw = w >> 2;
    const uint32_t bh = h >> 2;
    for (uint32_t by = 0u; by < bh; ++by) {
        for (uint32_t bx = 0u; bx < bw; ++bx) {
            const uint8_t* blk =
                swiz_ubc1 + (size_t) melee_vita_swizzle_index(bx, by, bw, bh) * 8u;
            const uint16_t c0_raw = (uint16_t) (blk[0] | ((uint16_t) blk[1] << 8));
            const uint16_t c1_raw = (uint16_t) (blk[2] | ((uint16_t) blk[3] << 8));
            const uint32_t c0 = expand_rgb565(c0_raw);
            const uint32_t c1 = expand_rgb565(c1_raw);
            uint32_t pal[4] = { c0, c1, 0u, 0u };
            if (c0_raw > c1_raw) {
                pal[2] = mix_rgba(c0, c1, 2u, 1u, 3u);
                pal[3] = mix_rgba(c0, c1, 1u, 2u, 3u);
            } else {
                pal[2] = mix_rgba(c0, c1, 1u, 1u, 2u);
                pal[3] = 0u;
            }
            for (uint32_t y = 0u; y < 4u; ++y) {
                const uint8_t row_bits = blk[4u + y];
                for (uint32_t x = 0u; x < 4u; ++x) {
                    const uint32_t sel = (row_bits >> (x * 2u)) & 3u;
                    rgba_out[(by * 4u + y) * w + (bx * 4u + x)] = pal[sel];
                }
            }
        }
    }
}

static void fill_pattern(uint8_t* buf, size_t len, uint32_t seed)
{
    uint32_t s = seed;
    for (size_t i = 0u; i < len; ++i) {
        s = s * 1664525u + 1013904223u;
        buf[i] = (uint8_t) (s >> 24);
    }
}

static void test_cmpr_ubc1(uint32_t w, uint32_t h)
{
    const size_t src_bytes = (size_t) ((w + 7u) / 8u) * ((h + 7u) / 8u) * 32u;
    uint8_t* src = (uint8_t*) malloc(src_bytes);
    uint32_t* ref_rgba = (uint32_t*) malloc((size_t) w * h * 4u);
    uint8_t* ubc1 = (uint8_t*) malloc((size_t) (w >> 2) * (h >> 2) * 8u);
    uint32_t* got_rgba = (uint32_t*) malloc((size_t) w * h * 4u);
    assert(src && ref_rgba && ubc1 && got_rgba);

    fill_pattern(src, src_bytes, w * 131u + h * 17u);
    /* Force a mix of 4-color (c0 > c1) and 3-color+alpha (c0 <= c1) blocks. */
    for (size_t off = 0u; off + 8u <= src_bytes; off += 8u) {
        if ((off & 8u) != 0u) {
            src[off + 0u] = 0x12u; src[off + 1u] = 0x34u;
            src[off + 2u] = 0xF8u; src[off + 3u] = 0x1Fu;
        }
    }

    assert(melee_vita_decode_texture_raw(src, w, h, 0xeu, NULL, 0u, 0u,
                                         ref_rgba, w * h) == 0);
    assert(melee_vita_cmpr_to_ubc1_swizzled(ubc1, src, w, h) == 0);
    decode_ubc1_swizzled_to_rgba(ubc1, w, h, got_rgba);

    for (uint32_t i = 0u; i < w * h; ++i) {
        assert(got_rgba[i] == ref_rgba[i]);
    }

    free(src);
    free(ref_rgba);
    free(ubc1);
    free(got_rgba);
}

static void test_i4_i8_ia4_ia8_rgb565_ci(void)
{
    const uint32_t w = 24u, h = 16u;
    uint8_t src[24 * 16 * 4];
    uint8_t pal[256 * 2];
    uint32_t ref[24 * 16];
    uint8_t out_u8[24 * 16];
    uint16_t out_u16[24 * 16];

    fill_pattern(src, sizeof(src), 42u);
    fill_pattern(pal, sizeof(pal), 99u);

    /* I4 and I8 -> U8_RRRR */
    for (uint32_t fmt = 0u; fmt <= 1u; ++fmt) {
        assert(melee_vita_decode_texture_raw(src, w, h, fmt, NULL, 0u, 0u, ref, w * h) == 0);
        assert(melee_vita_decode_to_u8(src, w, h, fmt, out_u8) == 0);
        for (uint32_t i = 0u; i < w * h; ++i) {
            const uint32_t v = out_u8[i];
            assert(ref[i] == make_rgba(v, v, v, v));
        }
    }

    /* IA4 and IA8 -> A8L8 ((a << 8) | l) */
    for (uint32_t fmt = 2u; fmt <= 3u; ++fmt) {
        assert(melee_vita_decode_texture_raw(src, w, h, fmt, NULL, 0u, 0u, ref, w * h) == 0);
        assert(melee_vita_decode_to_u16(src, w, h, fmt, NULL, 0u, 0u, out_u16) == 0);
        for (uint32_t i = 0u; i < w * h; ++i) {
            const uint32_t l = out_u16[i] & 0xffu;
            const uint32_t a = out_u16[i] >> 8;
            assert(ref[i] == make_rgba(l, l, l, a));
        }
    }

    /* RGB565 -> U5U6U5_RGB */
    assert(melee_vita_decode_texture_raw(src, w, h, 4u, NULL, 0u, 0u, ref, w * h) == 0);
    assert(melee_vita_decode_to_u16(src, w, h, 4u, NULL, 0u, 0u, out_u16) == 0);
    for (uint32_t i = 0u; i < w * h; ++i) {
        assert(ref[i] == expand_rgb565(out_u16[i]));
    }

    /* C4 & C8 with IA8 palette -> A8L8 */
    for (uint32_t fmt = 8u; fmt <= 9u; ++fmt) {
        assert(melee_vita_decode_texture_raw(src, w, h, fmt, pal, 0u, 256u, ref, w * h) == 0);
        assert(melee_vita_decode_to_u16(src, w, h, fmt, pal, 0u, 256u, out_u16) == 0);
        for (uint32_t i = 0u; i < w * h; ++i) {
            const uint32_t l = out_u16[i] & 0xffu;
            const uint32_t a = out_u16[i] >> 8;
            assert(ref[i] == make_rgba(l, l, l, a));
        }
    }

    /* C4 & C8 with RGB565 palette -> RGB565 */
    for (uint32_t fmt = 8u; fmt <= 9u; ++fmt) {
        assert(melee_vita_decode_texture_raw(src, w, h, fmt, pal, 1u, 256u, ref, w * h) == 0);
        assert(melee_vita_decode_to_u16(src, w, h, fmt, pal, 1u, 256u, out_u16) == 0);
        for (uint32_t i = 0u; i < w * h; ++i) {
            assert(ref[i] == expand_rgb565(out_u16[i]));
        }
    }
}

static void test_mipmaps_and_alpha_weighting(void)
{
    /* Verify mip counts and total byte sizing. */
    assert(melee_vita_tex_mip_count(MELEE_VITA_TEX_RGBA8, 64u, 64u, true, true) == 4u);
    assert(melee_vita_tex_mip_count(MELEE_VITA_TEX_U8_RRRR, 128u, 64u, true, true) == 4u);
    assert(melee_vita_tex_mip_count(MELEE_VITA_TEX_UBC1, 128u, 128u, true, true) == 1u);
    assert(melee_vita_tex_mip_count(MELEE_VITA_TEX_RGBA8, 64u, 64u, true, false) == 1u);
    assert(melee_vita_tex_mip_count(MELEE_VITA_TEX_RGBA8, 32u, 32u, true, true) == 1u);

    uint32_t stride = 0u;
    const size_t total = melee_vita_tex_total_bytes(
        MELEE_VITA_TEX_RGBA8, 64u, 64u, true, 4u, &stride);
    assert(stride == 256u);
    assert(total == (64u * 64u + 32u * 32u + 16u * 16u + 8u * 8u) * 4u);

    /* Alpha-weighted downsample: 2 transparent black + 2 opaque red -> red (255,0,0) with alpha 128 */
    uint32_t base[64 * 64];
    for (uint32_t y = 0u; y < 64u; ++y) {
        for (uint32_t x = 0u; x < 64u; ++x) {
            base[y * 64u + x] = ((x & 1u) == 0u) ? make_rgba(255u, 0u, 0u, 255u)
                                                 : make_rgba(0u, 0u, 0u, 0u);
        }
    }
    uint8_t* gpu = (uint8_t*) calloc(1u, total);
    assert(gpu != NULL);
    assert(melee_vita_upload_compact_mips(
        gpu, stride, base, 64u, 64u, MELEE_VITA_TEX_RGBA8, true, 4u) == 0);

    /* Inspect mip level 1 (offset 64*64*4, size 32x32 swizzled) */
    const uint32_t* mip1 = (const uint32_t*) (gpu + 64u * 64u * 4u);
    const uint32_t px = mip1[melee_vita_swizzle_index(5u, 7u, 32u, 32u)];
    assert((px & 0xffu) == 255u);        /* Red preserved (no dark fringe!) */
    assert(((px >> 8) & 0xffu) == 0u);
    assert(((px >> 16) & 0xffu) == 0u);
    assert((px >> 24) == 128u);          /* Half alpha */
    free(gpu);
}

int main(void)
{
    test_cmpr_ubc1(8u, 8u);
    test_cmpr_ubc1(16u, 8u);
    test_cmpr_ubc1(8u, 32u);
    test_cmpr_ubc1(64u, 64u);
    test_cmpr_ubc1(128u, 64u);
    test_i4_i8_ia4_ia8_rgb565_ci();
    test_mipmaps_and_alpha_weighting();
    printf("texture_compact_test: PASS\n");
    return 0;
}
