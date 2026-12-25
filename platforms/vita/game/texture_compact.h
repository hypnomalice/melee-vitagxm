/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Native compact GXM texture packing, CMPR->UBC1 hardware DXT1 conversion,
 * Morton swizzling, and swizzled POT mipmap generation.
 *
 * Pure C99 with zero VitaSDK header dependencies so host unit tests can
 * verify every format bit-for-bit against texture_decoder.c. */
#ifndef MELEE_VITA_TEXTURE_COMPACT_H
#define MELEE_VITA_TEXTURE_COMPACT_H

#include "texture_swizzle.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef enum MeleeVitaTexLayout {
    MELEE_VITA_TEX_RGBA8 = 0,   /* 4 Bpp: SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR */
    MELEE_VITA_TEX_U8_RRRR = 1, /* 1 Bpp: SCE_GXM_TEXTURE_FORMAT_U8_RRRR */
    MELEE_VITA_TEX_A8L8 = 2,    /* 2 Bpp: SCE_GXM_TEXTURE_FORMAT_A8L8 (U8U8_GRRR) */
    MELEE_VITA_TEX_RGB565 = 3,  /* 2 Bpp: SCE_GXM_TEXTURE_FORMAT_U5U6U5_RGB */
    MELEE_VITA_TEX_UBC1 = 4     /* 0.5 Bpp: SCE_GXM_TEXTURE_FORMAT_UBC1_ABGR (DXT1) */
} MeleeVitaTexLayout;

static inline uint32_t melee_vita_tex_bpp(MeleeVitaTexLayout layout)
{
    switch (layout) {
    case MELEE_VITA_TEX_U8_RRRR: return 1u;
    case MELEE_VITA_TEX_A8L8:
    case MELEE_VITA_TEX_RGB565:  return 2u;
    case MELEE_VITA_TEX_RGBA8:   return 4u;
    case MELEE_VITA_TEX_UBC1:
    default:                     return 0u;
    }
}

/* Choose the most compact lossless (or hardware-native compressed) GXM format
 * for a GameCube GX texture.  UBC1 requires POT >= 8x8 so SGX543 supports all
 * wrap modes (REPEAT/MIRROR/CLAMP) natively. */
static inline MeleeVitaTexLayout melee_vita_tex_choose_layout(
    uint32_t gx_format, uint32_t palette_format, bool has_palette,
    uint32_t width, uint32_t height, bool is_yuv, bool allow_swizzle)
{
    if (is_yuv)
        return MELEE_VITA_TEX_RGBA8;
    switch (gx_format) {
    case 0x0u: /* GX_TF_I4 */
    case 0x1u: /* GX_TF_I8 */
        return MELEE_VITA_TEX_U8_RRRR;
    case 0x2u: /* GX_TF_IA4 */
    case 0x3u: /* GX_TF_IA8 */
        return MELEE_VITA_TEX_A8L8;
    case 0x4u: /* GX_TF_RGB565 */
        return MELEE_VITA_TEX_RGB565;
    case 0xeu: /* GX_TF_CMPR */
        if (allow_swizzle && melee_vita_swizzle_supported(width, height))
            return MELEE_VITA_TEX_UBC1;
        return MELEE_VITA_TEX_RGBA8;
    case 0x8u: /* GX_TF_C4 */
    case 0x9u: /* GX_TF_C8 */
    case 0xau: /* GX_TF_C14X2 */
        if (has_palette) {
            if (palette_format == 0u) /* GX_TL_IA8 */
                return MELEE_VITA_TEX_A8L8;
            if (palette_format == 1u) /* GX_TL_RGB565 */
                return MELEE_VITA_TEX_RGB565;
        }
        return MELEE_VITA_TEX_RGBA8;
    default:
        return MELEE_VITA_TEX_RGBA8;
    }
}

/* Number of mip levels for a texture.  Only generated for swizzled POT
 * uncompressed textures >= 64x64 with linear minification, stopping while
 * both dimensions remain >= 8 so every mip level is POT and >= 64 bytes
 * (naturally aligned to 16/32/64 bytes with zero packing ambiguity). */
static inline uint32_t melee_vita_tex_mip_count(
    MeleeVitaTexLayout layout, uint32_t width, uint32_t height,
    bool swizzled, bool linear_min)
{
    if (!swizzled || !linear_min || layout == MELEE_VITA_TEX_UBC1 ||
        width < 64u || height < 64u ||
        !melee_vita_swizzle_supported(width, height)) {
        return 1u;
    }
    uint32_t mips = 1u;
    uint32_t w = width;
    uint32_t h = height;
    while (w >= 16u && h >= 16u) {
        w >>= 1;
        h >>= 1;
        ++mips;
    }
    return mips;
}

static inline size_t melee_vita_tex_total_bytes(
    MeleeVitaTexLayout layout, uint32_t width, uint32_t height,
    bool swizzled, uint32_t mip_count, uint32_t* out_stride_bytes)
{
    if (layout == MELEE_VITA_TEX_UBC1) {
        const size_t bw = (size_t) (width + 3u) / 4u;
        const size_t bh = (size_t) (height + 3u) / 4u;
        if (out_stride_bytes != NULL)
            *out_stride_bytes = (uint32_t) (bw * 8u);
        return bw * bh * 8u;
    }
    const uint32_t bpp = melee_vita_tex_bpp(layout);
    if (!swizzled) {
        const uint32_t stride_px = (width + 7u) & ~7u;
        const uint32_t stride_bytes = stride_px * bpp;
        if (out_stride_bytes != NULL)
            *out_stride_bytes = stride_bytes;
        return (size_t) stride_bytes * height;
    }
    if (out_stride_bytes != NULL)
        *out_stride_bytes = width * bpp;
    size_t total = 0u;
    uint32_t w = width;
    uint32_t h = height;
    const uint32_t levels = mip_count > 0u ? mip_count : 1u;
    for (uint32_t m = 0u; m < levels; ++m) {
        total += (size_t) w * h * bpp;
        if (w > 1u) w >>= 1;
        if (h > 1u) h >>= 1;
    }
    return total;
}

static inline uint16_t melee_vita_be16(const uint8_t* p)
{
    return (uint16_t) (((uint16_t) p[0] << 8) | p[1]);
}

static inline uint8_t melee_vita_expand4(uint32_t v)
{
    return (uint8_t) ((v << 4) | v);
}

/* Swizzle helpers for 1, 2, 4, and 8 byte elements. */
static inline void melee_vita_swizzle_u8(
    uint8_t* dst, const uint8_t* src, uint32_t w, uint32_t h)
{
    for (uint32_t y = 0u; y < h; ++y) {
        const uint8_t* row = src + (size_t) y * w;
        for (uint32_t x = 0u; x < w; ++x)
            dst[melee_vita_swizzle_index(x, y, w, h)] = row[x];
    }
}

static inline void melee_vita_swizzle_u16(
    uint16_t* dst, const uint16_t* src, uint32_t w, uint32_t h)
{
    for (uint32_t y = 0u; y < h; ++y) {
        const uint16_t* row = src + (size_t) y * w;
        for (uint32_t x = 0u; x < w; ++x)
            dst[melee_vita_swizzle_index(x, y, w, h)] = row[x];
    }
}

/* Convert one GameCube 4x4 CMPR subblock (8 bytes, big-endian RGB565 +
 * MSB-first 2-bit selectors per row) into one standard little-endian DXT1 /
 * GXM UBC1_ABGR 4x4 block (8 bytes, little-endian RGB565 + LSB-first 2-bit
 * selectors per row). */
static inline void melee_vita_cmpr_subblock_to_ubc1(
    uint8_t dst[8], const uint8_t src[8])
{
    dst[0] = src[1];
    dst[1] = src[0];
    dst[2] = src[3];
    dst[3] = src[2];
    for (uint32_t y = 0u; y < 4u; ++y) {
        const uint8_t b = src[4u + y];
        dst[4u + y] = (uint8_t) (((b & 0x03u) << 6) |
                                 ((b & 0x0Cu) << 2) |
                                 ((b & 0x30u) >> 2) |
                                 ((b & 0xC0u) >> 6));
    }
}

/* Convert a POT >= 8x8 GameCube GX_TF_CMPR texture directly into SGX543
 * Morton-swizzled UBC1_ABGR memory. */
static inline int melee_vita_cmpr_to_ubc1_swizzled(
    uint8_t* dst, const uint8_t* src, uint32_t width, uint32_t height)
{
    if (dst == NULL || src == NULL ||
        !melee_vita_swizzle_supported(width, height)) {
        return -1;
    }
    const uint32_t bw = width >> 2;
    const uint32_t bh = height >> 2;
    const uint32_t macro_x = width >> 3;
    const uint32_t macro_y = height >> 3;
    for (uint32_t by = 0u; by < macro_y; ++by) {
        for (uint32_t bx = 0u; bx < macro_x; ++bx) {
            const uint8_t* mb = src + ((size_t) by * macro_x + bx) * 32u;
            const uint32_t dx = bx << 1;
            const uint32_t dy = by << 1;
            melee_vita_cmpr_subblock_to_ubc1(
                dst + (size_t) melee_vita_swizzle_index(dx, dy, bw, bh) * 8u,
                mb + 0u);
            melee_vita_cmpr_subblock_to_ubc1(
                dst + (size_t) melee_vita_swizzle_index(dx + 1u, dy, bw, bh) * 8u,
                mb + 8u);
            melee_vita_cmpr_subblock_to_ubc1(
                dst + (size_t) melee_vita_swizzle_index(dx, dy + 1u, bw, bh) * 8u,
                mb + 16u);
            melee_vita_cmpr_subblock_to_ubc1(
                dst + (size_t) melee_vita_swizzle_index(dx + 1u, dy + 1u, bw, bh) * 8u,
                mb + 24u);
        }
    }
    return 0;
}

/* Direct compact decoders into linear scratch buffers (1 Bpp / 2 Bpp). */
static inline int melee_vita_decode_to_u8(
    const uint8_t* src, uint32_t width, uint32_t height, uint32_t gx_format,
    uint8_t* out)
{
    if (gx_format == 0x0u) { /* GX_TF_I4 */
        const uint32_t blocks_x = (width + 7u) / 8u;
        const uint32_t blocks_y = (height + 7u) / 8u;
        for (uint32_t by = 0u; by < blocks_y; ++by) {
            for (uint32_t bx = 0u; bx < blocks_x; ++bx) {
                const uint8_t* block = src + ((size_t) by * blocks_x + bx) * 32u;
                for (uint32_t y = 0u; y < 8u; ++y) {
                    const uint32_t py = by * 8u + y;
                    if (py >= height) break;
                    uint8_t* dst_row = out + (size_t) py * width;
                    for (uint32_t x = 0u; x < 8u; ++x) {
                        const uint32_t px = bx * 8u + x;
                        if (px >= width) break;
                        const uint8_t pair = block[y * 4u + (x >> 1)];
                        const uint32_t i4 = (x & 1u) == 0u ? (pair >> 4) : (pair & 0x0fu);
                        dst_row[px] = (uint8_t) (i4 * 17u);
                    }
                }
            }
        }
        return 0;
    }
    if (gx_format == 0x1u) { /* GX_TF_I8 */
        const uint32_t blocks_x = (width + 7u) / 8u;
        const uint32_t blocks_y = (height + 3u) / 4u;
        for (uint32_t by = 0u; by < blocks_y; ++by) {
            for (uint32_t bx = 0u; bx < blocks_x; ++bx) {
                const uint8_t* block = src + ((size_t) by * blocks_x + bx) * 32u;
                for (uint32_t y = 0u; y < 4u; ++y) {
                    const uint32_t py = by * 4u + y;
                    if (py >= height) break;
                    uint8_t* dst_row = out + (size_t) py * width;
                    for (uint32_t x = 0u; x < 8u; ++x) {
                        const uint32_t px = bx * 8u + x;
                        if (px >= width) break;
                        dst_row[px] = block[y * 8u + x];
                    }
                }
            }
        }
        return 0;
    }
    return -1;
}

static inline int melee_vita_decode_to_u16(
    const uint8_t* src, uint32_t width, uint32_t height, uint32_t gx_format,
    const uint8_t* palette, uint32_t palette_format, uint32_t palette_entries,
    uint16_t* out)
{
    if (gx_format == 0x2u) { /* GX_TF_IA4 -> A8L8 ((a << 8) | l) */
        const uint32_t blocks_x = (width + 7u) / 8u;
        const uint32_t blocks_y = (height + 3u) / 4u;
        for (uint32_t by = 0u; by < blocks_y; ++by) {
            for (uint32_t bx = 0u; bx < blocks_x; ++bx) {
                const uint8_t* block = src + ((size_t) by * blocks_x + bx) * 32u;
                for (uint32_t y = 0u; y < 4u; ++y) {
                    const uint32_t py = by * 4u + y;
                    if (py >= height) break;
                    uint16_t* dst_row = out + (size_t) py * width;
                    for (uint32_t x = 0u; x < 8u; ++x) {
                        const uint32_t px = bx * 8u + x;
                        if (px >= width) break;
                        const uint8_t v = block[y * 8u + x];
                        const uint8_t i = melee_vita_expand4(v & 0x0fu);
                        const uint8_t a = melee_vita_expand4(v >> 4);
                        dst_row[px] = (uint16_t) (((uint16_t) a << 8) | i);
                    }
                }
            }
        }
        return 0;
    }
    if (gx_format == 0x3u || gx_format == 0x4u) { /* GX_TF_IA8 / GX_TF_RGB565 */
        const uint32_t blocks_x = (width + 3u) / 4u;
        const uint32_t blocks_y = (height + 3u) / 4u;
        for (uint32_t by = 0u; by < blocks_y; ++by) {
            for (uint32_t bx = 0u; bx < blocks_x; ++bx) {
                const uint8_t* block = src + ((size_t) by * blocks_x + bx) * 32u;
                for (uint32_t y = 0u; y < 4u; ++y) {
                    const uint32_t py = by * 4u + y;
                    if (py >= height) break;
                    uint16_t* dst_row = out + (size_t) py * width;
                    for (uint32_t x = 0u; x < 4u; ++x) {
                        const uint32_t px = bx * 4u + x;
                        if (px >= width) break;
                        /* Both GX_TF_IA8 (hi=A, lo=I) and GX_TF_RGB565 (R5G6B5)
                         * match GXM A8L8 / R5G6B5 directly once byte-swapped! */
                        dst_row[px] = melee_vita_be16(block + (y * 4u + x) * 2u);
                    }
                }
            }
        }
        return 0;
    }
    if ((gx_format == 0x8u || gx_format == 0x9u || gx_format == 0xau) &&
        palette != NULL && (palette_format == 0u || palette_format == 1u)) {
        const uint32_t bw = (gx_format == 0xau) ? 4u : 8u;
        const uint32_t bh = (gx_format == 0x8u) ? 8u : 4u;
        const uint32_t blocks_x = (width + bw - 1u) / bw;
        const uint32_t blocks_y = (height + bh - 1u) / bh;
        for (uint32_t by = 0u; by < blocks_y; ++by) {
            for (uint32_t bx = 0u; bx < blocks_x; ++bx) {
                const uint8_t* block = src + ((size_t) by * blocks_x + bx) * 32u;
                for (uint32_t y = 0u; y < bh; ++y) {
                    const uint32_t py = by * bh + y;
                    if (py >= height) break;
                    uint16_t* dst_row = out + (size_t) py * width;
                    for (uint32_t x = 0u; x < bw; ++x) {
                        const uint32_t px = bx * bw + x;
                        if (px >= width) break;
                        const uint32_t pixel = y * bw + x;
                        uint32_t index;
                        if (gx_format == 0x8u) {
                            const uint8_t pair = block[pixel >> 1];
                            index = (pixel & 1u) == 0u ? (pair >> 4) : (pair & 15u);
                        } else if (gx_format == 0x9u) {
                            index = block[pixel];
                        } else {
                            index = melee_vita_be16(block + pixel * 2u) & 0x3fffu;
                        }
                        dst_row[px] = (index < palette_entries)
                            ? melee_vita_be16(palette + index * 2u)
                            : 0u;
                    }
                }
            }
        }
        return 0;
    }
    return -1;
}

/* 2x2 box downsamplers for POT swizzled mipmaps. */
static inline void melee_vita_downsample_u8(
    uint8_t* dst, const uint8_t* src, uint32_t src_w, uint32_t src_h)
{
    const uint32_t dw = src_w >> 1;
    const uint32_t dh = src_h >> 1;
    for (uint32_t y = 0u; y < dh; ++y) {
        const uint8_t* r0 = src + (size_t) (y * 2u) * src_w;
        const uint8_t* r1 = r0 + src_w;
        uint8_t* out = dst + (size_t) y * dw;
        for (uint32_t x = 0u; x < dw; ++x) {
            const uint32_t sx = x * 2u;
            out[x] = (uint8_t) (((uint32_t) r0[sx] + r0[sx + 1u] +
                                 r1[sx] + r1[sx + 1u] + 2u) >> 2);
        }
    }
}

static inline void melee_vita_downsample_a8l8(
    uint16_t* dst, const uint16_t* src, uint32_t src_w, uint32_t src_h)
{
    const uint32_t dw = src_w >> 1;
    const uint32_t dh = src_h >> 1;
    for (uint32_t y = 0u; y < dh; ++y) {
        const uint16_t* r0 = src + (size_t) (y * 2u) * src_w;
        const uint16_t* r1 = r0 + src_w;
        uint16_t* out = dst + (size_t) y * dw;
        for (uint32_t x = 0u; x < dw; ++x) {
            const uint32_t sx = x * 2u;
            const uint16_t p[4] = { r0[sx], r0[sx + 1u], r1[sx], r1[sx + 1u] };
            const uint32_t a0 = p[0] >> 8, a1 = p[1] >> 8,
                           a2 = p[2] >> 8, a3 = p[3] >> 8;
            const uint32_t a_sum = a0 + a1 + a2 + a3;
            const uint32_t a_avg = (a_sum + 2u) >> 2;
            uint32_t l_avg;
            if (a_sum > 0u) {
                l_avg = ((p[0] & 0xffu) * a0 + (p[1] & 0xffu) * a1 +
                         (p[2] & 0xffu) * a2 + (p[3] & 0xffu) * a3 +
                         (a_sum >> 1)) / a_sum;
            } else {
                l_avg = (((p[0] & 0xffu) + (p[1] & 0xffu) +
                          (p[2] & 0xffu) + (p[3] & 0xffu) + 2u) >> 2);
            }
            out[x] = (uint16_t) ((a_avg << 8) | (l_avg & 0xffu));
        }
    }
}

static inline void melee_vita_downsample_rgb565(
    uint16_t* dst, const uint16_t* src, uint32_t src_w, uint32_t src_h)
{
    const uint32_t dw = src_w >> 1;
    const uint32_t dh = src_h >> 1;
    for (uint32_t y = 0u; y < dh; ++y) {
        const uint16_t* r0 = src + (size_t) (y * 2u) * src_w;
        const uint16_t* r1 = r0 + src_w;
        uint16_t* out = dst + (size_t) y * dw;
        for (uint32_t x = 0u; x < dw; ++x) {
            const uint32_t sx = x * 2u;
            const uint32_t p0 = r0[sx], p1 = r0[sx + 1u],
                           p2 = r1[sx], p3 = r1[sx + 1u];
            const uint32_t r = (((p0 >> 11) + (p1 >> 11) +
                                 (p2 >> 11) + (p3 >> 11) + 2u) >> 2) & 0x1fu;
            const uint32_t g = ((((p0 >> 5) & 0x3fu) + ((p1 >> 5) & 0x3fu) +
                                 ((p2 >> 5) & 0x3fu) + ((p3 >> 5) & 0x3fu) + 2u) >> 2) & 0x3fu;
            const uint32_t b = (((p0 & 0x1fu) + (p1 & 0x1fu) +
                                 (p2 & 0x1fu) + (p3 & 0x1fu) + 2u) >> 2) & 0x1fu;
            out[x] = (uint16_t) ((r << 11) | (g << 5) | b);
        }
    }
}

static inline void melee_vita_downsample_rgba8(
    uint32_t* dst, const uint32_t* src, uint32_t src_w, uint32_t src_h)
{
    const uint32_t dw = src_w >> 1;
    const uint32_t dh = src_h >> 1;
    for (uint32_t y = 0u; y < dh; ++y) {
        const uint32_t* r0 = src + (size_t) (y * 2u) * src_w;
        const uint32_t* r1 = r0 + src_w;
        uint32_t* out = dst + (size_t) y * dw;
        for (uint32_t x = 0u; x < dw; ++x) {
            const uint32_t sx = x * 2u;
            const uint32_t p0 = r0[sx], p1 = r0[sx + 1u],
                           p2 = r1[sx], p3 = r1[sx + 1u];
            const uint32_t a0 = p0 >> 24, a1 = p1 >> 24,
                           a2 = p2 >> 24, a3 = p3 >> 24;
            const uint32_t a_sum = a0 + a1 + a2 + a3;
            const uint32_t a = (a_sum + 2u) >> 2;
            uint32_t r, g, b;
            if (a_sum > 0u) {
                const uint32_t half = a_sum >> 1;
                r = (((p0 & 0xffu) * a0 + (p1 & 0xffu) * a1 +
                      (p2 & 0xffu) * a2 + (p3 & 0xffu) * a3 + half) / a_sum) & 0xffu;
                g = ((((p0 >> 8) & 0xffu) * a0 + ((p1 >> 8) & 0xffu) * a1 +
                      ((p2 >> 8) & 0xffu) * a2 + ((p3 >> 8) & 0xffu) * a3 + half) / a_sum) & 0xffu;
                b = ((((p0 >> 16) & 0xffu) * a0 + ((p1 >> 16) & 0xffu) * a1 +
                      ((p2 >> 16) & 0xffu) * a2 + ((p3 >> 16) & 0xffu) * a3 + half) / a_sum) & 0xffu;
            } else {
                r = (((p0 & 0xffu) + (p1 & 0xffu) + (p2 & 0xffu) + (p3 & 0xffu) + 2u) >> 2);
                g = ((((p0 >> 8) & 0xffu) + ((p1 >> 8) & 0xffu) +
                      ((p2 >> 8) & 0xffu) + ((p3 >> 8) & 0xffu) + 2u) >> 2);
                b = ((((p0 >> 16) & 0xffu) + ((p1 >> 16) & 0xffu) +
                      ((p2 >> 16) & 0xffu) + ((p3 >> 16) & 0xffu) + 2u) >> 2);
            }
            out[x] = r | (g << 8) | (b << 16) | (a << 24);
        }
    }
}

/* Upload a linear base image of `layout` into GPU destination (linear or
 * swizzled, plus optional POT mipmap chain).  May mutate `base_buf` in place
 * when generating mips > 1, using only one quarter-size scratch buffer. */
static inline int melee_vita_upload_compact_mips(
    uint8_t* dst, uint32_t stride_bytes,
    void* base_buf, uint32_t width, uint32_t height,
    MeleeVitaTexLayout layout, bool swizzled, uint32_t mip_count)
{
    const uint32_t bpp = melee_vita_tex_bpp(layout);
    if (bpp == 0u || dst == NULL || base_buf == NULL)
        return -1;
    if (!swizzled) {
        const size_t row_bytes = (size_t) width * bpp;
        const uint8_t* src = (const uint8_t*) base_buf;
        for (uint32_t y = 0u; y < height; ++y)
            memcpy(dst + (size_t) y * stride_bytes, src + (size_t) y * row_bytes, row_bytes);
        return 0;
    }

    uint8_t* out = dst;
    uint32_t lw = width;
    uint32_t lh = height;
    const uint32_t levels = mip_count > 0u ? mip_count : 1u;

    /* Swizzle level 0 */
    if (layout == MELEE_VITA_TEX_U8_RRRR)
        melee_vita_swizzle_u8(out, (const uint8_t*) base_buf, lw, lh);
    else if (layout == MELEE_VITA_TEX_A8L8 || layout == MELEE_VITA_TEX_RGB565)
        melee_vita_swizzle_u16((uint16_t*) out, (const uint16_t*) base_buf, lw, lh);
    else
        melee_vita_swizzle_rgba8((uint32_t*) out, (const uint32_t*) base_buf, lw, lh);

    if (levels <= 1u)
        return 0;

    out += (size_t) lw * lh * bpp;
    void* cur = base_buf;
    void* tmp = malloc((size_t) (width >> 1) * (height >> 1) * bpp);
    if (tmp == NULL)
        return -1;

    for (uint32_t m = 1u; m < levels; ++m) {
        const uint32_t nw = lw >> 1;
        const uint32_t nh = lh >> 1;
        if (layout == MELEE_VITA_TEX_U8_RRRR) {
            melee_vita_downsample_u8((uint8_t*) tmp, (const uint8_t*) cur, lw, lh);
            melee_vita_swizzle_u8(out, (const uint8_t*) tmp, nw, nh);
        } else if (layout == MELEE_VITA_TEX_A8L8) {
            melee_vita_downsample_a8l8((uint16_t*) tmp, (const uint16_t*) cur, lw, lh);
            melee_vita_swizzle_u16((uint16_t*) out, (const uint16_t*) tmp, nw, nh);
        } else if (layout == MELEE_VITA_TEX_RGB565) {
            melee_vita_downsample_rgb565((uint16_t*) tmp, (const uint16_t*) cur, lw, lh);
            melee_vita_swizzle_u16((uint16_t*) out, (const uint16_t*) tmp, nw, nh);
        } else {
            melee_vita_downsample_rgba8((uint32_t*) tmp, (const uint32_t*) cur, lw, lh);
            melee_vita_swizzle_rgba8((uint32_t*) out, (const uint32_t*) tmp, nw, nh);
        }
        out += (size_t) nw * nh * bpp;
        /* Copy downsampled result back into base_buf for the next level. */
        memcpy(base_buf, tmp, (size_t) nw * nh * bpp);
        cur = base_buf;
        lw = nw;
        lh = nh;
    }

    free(tmp);
    return 0;
}

#endif /* MELEE_VITA_TEXTURE_COMPACT_H */
