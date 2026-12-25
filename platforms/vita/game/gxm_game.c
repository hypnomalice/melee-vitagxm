/* SPDX-License-Identifier: GPL-3.0-or-later */
/* GXM-backed frame sink used by the original game's GX compatibility layer. */
#include "gxm_game.h"
#include "copy_texture_lifetime.h"
#include "texture_compact.h"
#include "heap.h"
#include "../texture_decoder.h"
#include "gx_render.h"
#include "gx_submit.h"
#include "profiler_live.h"
#include "vgxm_bridge.h"
#include "vita_options.h"
#include "vita_ui_draw.h"
#include "../vita_log.h"

#include <dolphin/gx/GXEnum.h>
#include <psp2/gxm.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>

#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#ifndef MELEE_VITA_INTERNAL_WIDTH
#define MELEE_VITA_INTERNAL_WIDTH MELEE_VITA_DISPLAY_WIDTH
#endif
#ifndef MELEE_VITA_INTERNAL_HEIGHT
#define MELEE_VITA_INTERNAL_HEIGHT MELEE_VITA_DISPLAY_HEIGHT
#endif
#ifndef MELEE_VITA_GAMEPLAY_INTERNAL_WIDTH
#define MELEE_VITA_GAMEPLAY_INTERNAL_WIDTH MELEE_VITA_INTERNAL_WIDTH
#endif
#ifndef MELEE_VITA_GAMEPLAY_INTERNAL_HEIGHT
#define MELEE_VITA_GAMEPLAY_INTERNAL_HEIGHT MELEE_VITA_INTERNAL_HEIGHT
#endif
#if MELEE_VITA_INTERNAL_WIDTH < 320 || MELEE_VITA_INTERNAL_WIDTH > 960 || \
    (MELEE_VITA_INTERNAL_WIDTH % 16) != 0
#error "MELEE_VITA_INTERNAL_WIDTH must be 320..960 and 16-pixel aligned"
#endif
#if MELEE_VITA_INTERNAL_HEIGHT < 240 || MELEE_VITA_INTERNAL_HEIGHT > 544 || \
    (MELEE_VITA_INTERNAL_HEIGHT % 8) != 0
#error "MELEE_VITA_INTERNAL_HEIGHT must be 240..544 and 8-pixel aligned"
#endif
#if MELEE_VITA_GAMEPLAY_INTERNAL_WIDTH < 320 || \
    MELEE_VITA_GAMEPLAY_INTERNAL_WIDTH > 960 || \
    (MELEE_VITA_GAMEPLAY_INTERNAL_WIDTH % 16) != 0
#error "MELEE_VITA_GAMEPLAY_INTERNAL_WIDTH must be 320..960 and 16-pixel aligned"
#endif
#if MELEE_VITA_GAMEPLAY_INTERNAL_HEIGHT < 240 || \
    MELEE_VITA_GAMEPLAY_INTERNAL_HEIGHT > 544 || \
    (MELEE_VITA_GAMEPLAY_INTERNAL_HEIGHT % 8) != 0
#error "MELEE_VITA_GAMEPLAY_INTERNAL_HEIGHT must be 240..544 and 8-pixel aligned"
#endif
#ifndef MELEE_VITA_DEFAULT_MENU_RESOLUTION_OPTION
#if MELEE_VITA_INTERNAL_WIDTH == 720 && MELEE_VITA_INTERNAL_HEIGHT == 408
#define MELEE_VITA_DEFAULT_MENU_RESOLUTION_OPTION MELEE_VITA_RESOLUTION_75
#elif MELEE_VITA_INTERNAL_WIDTH == 576 && MELEE_VITA_INTERNAL_HEIGHT == 328
#define MELEE_VITA_DEFAULT_MENU_RESOLUTION_OPTION MELEE_VITA_RESOLUTION_60
#elif MELEE_VITA_INTERNAL_WIDTH == 480 && MELEE_VITA_INTERNAL_HEIGHT == 272
#define MELEE_VITA_DEFAULT_MENU_RESOLUTION_OPTION MELEE_VITA_RESOLUTION_50
#else
#define MELEE_VITA_DEFAULT_MENU_RESOLUTION_OPTION MELEE_VITA_RESOLUTION_NATIVE
#endif
#endif
#ifndef MELEE_VITA_DEFAULT_GAMEPLAY_RESOLUTION_OPTION
#if MELEE_VITA_GAMEPLAY_INTERNAL_WIDTH == 720 && \
    MELEE_VITA_GAMEPLAY_INTERNAL_HEIGHT == 408
#define MELEE_VITA_DEFAULT_GAMEPLAY_RESOLUTION_OPTION MELEE_VITA_RESOLUTION_75
#elif MELEE_VITA_GAMEPLAY_INTERNAL_WIDTH == 576 && \
    MELEE_VITA_GAMEPLAY_INTERNAL_HEIGHT == 328
#define MELEE_VITA_DEFAULT_GAMEPLAY_RESOLUTION_OPTION MELEE_VITA_RESOLUTION_60
#elif MELEE_VITA_GAMEPLAY_INTERNAL_WIDTH == 480 && \
    MELEE_VITA_GAMEPLAY_INTERNAL_HEIGHT == 272
#define MELEE_VITA_DEFAULT_GAMEPLAY_RESOLUTION_OPTION MELEE_VITA_RESOLUTION_50
#else
#define MELEE_VITA_DEFAULT_GAMEPLAY_RESOLUTION_OPTION \
    MELEE_VITA_RESOLUTION_NATIVE
#endif
#endif

static int s_initialized;
static int s_texture_invalidation_pending;
static u32 s_texture_content_generation = 1;
static void* s_main_color_data;
static u32 s_main_color_stride;
static void* s_main_depth_data;
typedef struct MeleeVitaResolutionTarget {
    MeleeVitaTexture* texture;
} MeleeVitaResolutionTarget;
static MeleeVitaResolutionTarget
    s_resolution_targets[MELEE_VITA_RESOLUTION_OPTION_COUNT];
#ifdef MELEE_VITA_RUNTIME_RESOLUTION_MENU
int g_melee_vita_menu_resolution_option =
    MELEE_VITA_DEFAULT_MENU_RESOLUTION_OPTION;
int g_melee_vita_gameplay_resolution_option =
    MELEE_VITA_DEFAULT_GAMEPLAY_RESOLUTION_OPTION;
#endif
static int s_menu_resolution_option =
    MELEE_VITA_DEFAULT_MENU_RESOLUTION_OPTION;
static int s_gameplay_resolution_option =
    MELEE_VITA_DEFAULT_GAMEPLAY_RESOLUTION_OPTION;
static int s_active_resolution_option = MELEE_VITA_RESOLUTION_NATIVE;
static MeleeVitaTexture* s_active_internal_target;
static bool s_rendering_internal;
static u32 s_render_width = MELEE_VITA_DISPLAY_WIDTH;
static u32 s_render_height = MELEE_VITA_DISPLAY_HEIGHT;

#define VITA_MAIN_SCENES_PER_FRAME 8u

/* A frame is split into several GXM scenes whenever it copies the frame
 * mid-way (GXCopyTex: refraction for the Cloaking Device, results
 * portraits, stage monitors) or renders an offscreen pass.  For split
 * frames, VitaGXM's target pass helper explicitly enables depth
 * ForceStore/ForceLoad without any --wrap linker hacks. */
static int s_rt_split_frame;
static int s_rt_frame_open;

typedef struct VitaTextureCacheEntry {
    MeleeVitaTextureSource source;
    MeleeVitaTexture* texture;
    u32 content_generation;
    u32 sample_hash;
    u32 last_used_frame;
    u32 hash_frame;
    u8 swizzled;
    u8 tex_layout;
    u8 mip_count;
    u32 light_hash;
    struct VitaTextureCacheEntry* next;
    struct VitaTextureCacheEntry* hash_next;
} VitaTextureCacheEntry;

static VitaTextureCacheEntry* s_textures;
/* Direct-mapped lookup in front of the entry list: a match draws hundreds of
 * textured primitives per frame and a list walk per draw was measurable. */
/* GXCopyTex destinations: the copied picture lives in a GPU texture keyed by
 * the destination buffer address (as aurora does), so sampling that buffer
 * binds the copy directly instead of decoding CPU memory. */
#define VITA_COPY_TEXTURES 16u
static struct {
    MeleeVitaCopyTextureBinding binding;
    MeleeVitaTexture* texture;
    u32 width, height, frame;
} s_copy_textures[VITA_COPY_TEXTURES];
static void retire_texture(struct MeleeVitaTexture* texture);

/* Chained hash over the texture cache.  This used to be a direct-mapped
 * "last hit" table in front of the entry list: two textures sharing a slot
 * (or a slot wiped by eviction) fell back to walking every cached texture,
 * which cost 10+ ms per frame on busy stages. */
#define VITA_TEXTURE_HASH_SIZE 2048u
static VitaTextureCacheEntry* s_texture_hash[VITA_TEXTURE_HASH_SIZE];
static inline u32 texture_hash_slot(const MeleeVitaTextureSource* source)
{
    u32 key = (u32) (uintptr_t) source->data ^
              ((u32) (uintptr_t) source->palette * 0x9e3779b1u) ^
              ((u32) source->format << 27);
    key ^= key >> 16;
    key *= 0x7feb352du;
    key ^= key >> 15;
    return key & (VITA_TEXTURE_HASH_SIZE - 1u);
}
static void texture_hash_remove(VitaTextureCacheEntry* entry)
{
    VitaTextureCacheEntry** link =
        &s_texture_hash[texture_hash_slot(&entry->source)];
    while (*link != NULL) {
        if (*link == entry) {
            *link = entry->hash_next;
            entry->hash_next = NULL;
            return;
        }
        link = &(*link)->hash_next;
    }
}
static u32 s_frame_counter;
static u32 s_texture_uploads;
static u32 s_texture_failures;

/* Archives are frequently reloaded at the same address with different
 * contents, so a cheap content sample is part of cache validation. */
static u32 texture_sample_hash_n(const MeleeVitaTextureSource* source,
                                 u32 samples)
{
    const u8* data = source->data;
    u32 hash = 2166136261u;
    /* Sample bytes spread over the whole (compressed) image so mutable
     * textures such as movie planes are noticed without hashing everything. */
    const u32 bytes = (u32) source->width * source->height / 2u;
    const u32 step = bytes > samples ? bytes / samples : 1u;
    u32 i;
    if (data == NULL) return 0;
    for (i = 0; i < bytes; i += step) { hash ^= data[i]; hash *= 16777619u; }
    if (source->palette != NULL) {
        const u8* palette = source->palette;
        for (i = 0; i < 32u; ++i) { hash ^= palette[i]; hash *= 16777619u; }
    }
    return hash;
}

static u32 texture_sample_hash(const MeleeVitaTextureSource* source)
{
    return texture_sample_hash_n(source, 256u);
}

static SceGxmTextureAddrMode address_mode(u32 mode)
{
    if (mode == 1u) return SCE_GXM_TEXTURE_ADDR_REPEAT;
    /* GXM rejects ADDR_MIRROR (0x805b0009) for these textures; the shader
     * folds mirrored coordinates into [0, 1], which must then be clamped so
     * the 1.0 edge does not wrap back to the opposite texel. */
    if (mode == 2u) return SCE_GXM_TEXTURE_ADDR_CLAMP;
    return SCE_GXM_TEXTURE_ADDR_CLAMP;
}

static void free_textures(void)
{
    VitaTextureCacheEntry* entry = s_textures;
    while (entry != NULL) {
        VitaTextureCacheEntry* next = entry->next;
        if (entry->texture != NULL) melee_vgxm_texture_destroy(entry->texture);
        free(entry);
        entry = next;
    }
    s_textures = NULL;
    memset(s_texture_hash, 0, sizeof(s_texture_hash));
}

static void rq_wait_idle(void);
void melee_vita_gxm_mark_texture_data_dirty(void)
{
    if (++s_texture_content_generation == 0) s_texture_content_generation = 1;
}

static int same_texture(const MeleeVitaTextureSource* a,
                        const MeleeVitaTextureSource* b)
{
    return a->key == b->key && a->data == b->data &&
           a->width == b->width && a->height == b->height &&
           a->format == b->format && a->wrap_s == b->wrap_s &&
           a->wrap_t == b->wrap_t &&
           a->min_filter == b->min_filter &&
           a->mag_filter == b->mag_filter &&
           a->palette == b->palette &&
           a->palette_format == b->palette_format &&
           a->palette_entries == b->palette_entries &&
           a->chroma_u == b->chroma_u && a->chroma_v == b->chroma_v &&
           a->chroma_width == b->chroma_width &&
           a->chroma_height == b->chroma_height;
}

static u8 tiled_i8_sample(const u8* data, u32 width, u32 x, u32 y)
{
    const u32 tiles_per_row = (width + 7u) / 8u;
    const u32 tile = (y / 4u) * tiles_per_row + x / 8u;
    return data[tile * 32u + (y & 3u) * 8u + (x & 7u)];
}

static u8 clamp_color(s32 value)
{
    return value < 0 ? 0 : value > 255 ? 255 : (u8) value;
}

static s32 s_yuv_luma[256];
static s32 s_yuv_red[256];
static s32 s_yuv_green_u[256];
static s32 s_yuv_green_v[256];
static s32 s_yuv_blue[256];
static int s_yuv_tables_ready;

static void initialize_yuv_tables(void)
{
    u32 value;
    if (s_yuv_tables_ready) return;
    for (value = 0; value < 256; ++value) {
        const s32 chroma = (s32) value - 128;
        const s32 luma = value > 16 ? (s32) value - 16 : 0;
        s_yuv_luma[value] = 298 * luma + 128;
        s_yuv_red[value] = 409 * chroma;
        s_yuv_green_u[value] = -100 * chroma;
        s_yuv_green_v[value] = -208 * chroma;
        s_yuv_blue[value] = 516 * chroma;
    }
    s_yuv_tables_ready = 1;
}

static u32 yuv_pixel(u8 luma, u8 chroma_u, u8 chroma_v)
{
    const s32 y = s_yuv_luma[luma];
    const u8 r = clamp_color((y + s_yuv_red[chroma_v]) >> 8);
    const u8 g = clamp_color(
        (y + s_yuv_green_u[chroma_u] + s_yuv_green_v[chroma_v]) >> 8);
    const u8 b = clamp_color((y + s_yuv_blue[chroma_u]) >> 8);
    return (u32) r | (u32) g << 8 | (u32) b << 16 | 0xff000000u;
}

static int decode_yuv420(const MeleeVitaTextureSource* source,
                         u8* destination, u32 stride)
{
    const u8* y_plane = source->data;
    const u8* u_plane = source->chroma_u;
    const u8* v_plane = source->chroma_v;
    u32 y;
    if (y_plane == NULL || u_plane == NULL || v_plane == NULL ||
        source->chroma_width == 0 || source->chroma_height == 0) return -1;
    initialize_yuv_tables();
    for (y = 0; y < source->height; ++y) {
        u32 x;
        u32* output = (u32*) (destination + (size_t) y * stride);
        for (x = 0; x < source->width; x += 2u) {
            const u8 chroma_u = tiled_i8_sample(
                u_plane, source->chroma_width, x >> 1, y >> 1);
            const u8 chroma_v = tiled_i8_sample(
                v_plane, source->chroma_width, x >> 1, y >> 1);
            output[x] = yuv_pixel(
                tiled_i8_sample(y_plane, source->width, x, y),
                chroma_u, chroma_v);
            if (x + 1u < source->width) {
                output[x + 1u] = yuv_pixel(
                    tiled_i8_sample(y_plane, source->width, x + 1u, y),
                    chroma_u, chroma_v);
            }
        }
    }
    return 0;
}

static int refresh_texture_impl(VitaTextureCacheEntry* entry,
                                const MeleeVitaTextureSource* source);
void melee_vita_prof_add(int zone, u64 us);
static int refresh_texture(VitaTextureCacheEntry* entry,
                           const MeleeVitaTextureSource* source)
{
    const u64 t0 = sceKernelGetProcessTimeWide();
    const int r = refresh_texture_impl(entry, source);
    melee_vita_prof_add(4 /* VPZ_TEXUPLOAD */, sceKernelGetProcessTimeWide() - t0);
    return r;
}

static int refresh_texture_impl(VitaTextureCacheEntry* entry,
                                const MeleeVitaTextureSource* source)
{
    u8* destination;
    u32 stride;
    const MeleeVitaTexLayout layout = (MeleeVitaTexLayout) entry->tex_layout;
    destination = melee_vgxm_texture_data(entry->texture);
    stride = melee_vgxm_texture_stride(entry->texture);
    if (source->chroma_u != NULL) {
        if (decode_yuv420(source, destination, stride) != 0) return -1;
        entry->content_generation = s_texture_content_generation;
        return 0;
    }
    if (layout == MELEE_VITA_TEX_UBC1) {
        if (melee_vita_cmpr_to_ubc1_swizzled(
                destination, source->data,
                source->width, source->height) != 0) {
            return -1;
        }
        entry->content_generation = s_texture_content_generation;
        return 0;
    }
    if (layout == MELEE_VITA_TEX_U8_RRRR) {
        u8* pixels = malloc((size_t) source->width * source->height);
        if (pixels == NULL ||
            melee_vita_decode_to_u8(source->data, source->width, source->height,
                                    source->format, pixels) != 0 ||
            melee_vita_upload_compact_mips(destination, stride, pixels,
                                           source->width, source->height,
                                           layout, entry->swizzled != 0u,
                                           entry->mip_count) != 0) {
            free(pixels);
            return -1;
        }
        free(pixels);
        entry->content_generation = s_texture_content_generation;
        return 0;
    }
    if (layout == MELEE_VITA_TEX_A8L8 || layout == MELEE_VITA_TEX_RGB565) {
        u16* pixels = malloc((size_t) source->width * source->height * sizeof(*pixels));
        if (pixels == NULL ||
            melee_vita_decode_to_u16(source->data, source->width, source->height,
                                     source->format, source->palette,
                                     source->palette_format,
                                     source->palette_entries, pixels) != 0 ||
            melee_vita_upload_compact_mips(destination, stride, pixels,
                                           source->width, source->height,
                                           layout, entry->swizzled != 0u,
                                           entry->mip_count) != 0) {
            free(pixels);
            return -1;
        }
        free(pixels);
        entry->content_generation = s_texture_content_generation;
        return 0;
    }
    {
        u32* pixels = malloc((size_t) source->width * source->height * sizeof(*pixels));
        if (pixels == NULL || melee_vita_decode_texture_raw(
                source->data, source->width, source->height, source->format,
                source->palette, source->palette_format, source->palette_entries,
                pixels, (u32) source->width * source->height) != 0 ||
            melee_vita_upload_compact_mips(destination, stride, pixels,
                                           source->width, source->height,
                                           MELEE_VITA_TEX_RGBA8,
                                           entry->swizzled != 0u,
                                           entry->mip_count) != 0) {
            free(pixels);
            return -1;
        }
#ifdef MELEE_VITA_RENDER_TRACE
        {
            u32 min_r = 255u, min_g = 255u, min_b = 255u, min_a = 255u;
            u32 max_r = 0u, max_g = 0u, max_b = 0u, max_a = 0u;
            u32 alpha_zero = 0u, alpha_full = 0u;
            const u32 count = (u32) source->width * source->height;
            for (u32 i = 0; i < count; ++i) {
                const u32 pixel = pixels[i];
                const u32 r = pixel & 0xffu;
                const u32 g = pixel >> 8 & 0xffu;
                const u32 b = pixel >> 16 & 0xffu;
                const u32 a = pixel >> 24;
                if (r < min_r) min_r = r;
                if (g < min_g) min_g = g;
                if (b < min_b) min_b = b;
                if (a < min_a) min_a = a;
                if (r > max_r) max_r = r;
                if (g > max_g) max_g = g;
                if (b > max_b) max_b = b;
                if (a > max_a) max_a = a;
                if (a == 0u) ++alpha_zero;
                if (a == 255u) ++alpha_full;
            }
            melee_vita_log_info(
                "[TEXSTAT] data=%p fmt=%u size=%ux%u pal=%p palfmt=%u "
                "entries=%u rgba=%u-%u,%u-%u,%u-%u,%u-%u a0=%u a255=%u",
                source->data, source->format, source->width, source->height,
                source->palette, source->palette_format, source->palette_entries,
                min_r, max_r, min_g, max_g, min_b, max_b, min_a, max_a,
                alpha_zero, alpha_full);
        }
#endif
        free(pixels);
    }
    entry->content_generation = s_texture_content_generation;
    return 0;
}

static MeleeVitaTexture* get_texture(const MeleeVitaTextureSource* source)
{
    VitaTextureCacheEntry* entry;
    u32 sample;
    if (source == NULL || source->data == NULL || source->width == 0 ||
        source->height == 0) return NULL;
    for (u32 c = 0; c < VITA_COPY_TEXTURES; ++c)
        if (s_copy_textures[c].binding.key == source->data &&
            s_copy_textures[c].texture != NULL) {
            const u32 generation =
                melee_vita_heap_allocation_generation(source->data);
            if (melee_vita_copy_texture_binding_matches(
                    &s_copy_textures[c].binding, source->data, generation))
                return s_copy_textures[c].texture;
#ifdef MELEE_VITA_RENDER_TRACE
            melee_vita_log_info(
                "[COPYREUSE] key=%p owner=%u current=%u copy=%ux%u "
                "sample=%ux%u fmt=%u",
                source->data,
                s_copy_textures[c].binding.allocation_generation, generation,
                s_copy_textures[c].width, s_copy_textures[c].height,
                source->width, source->height, source->format);
#endif
            retire_texture(s_copy_textures[c].texture);
            s_copy_textures[c].texture = NULL;
            melee_vita_copy_texture_bind(
                &s_copy_textures[c].binding, NULL, 0);
        }
    /* Only formats the decoder understands are hashed/uploaded; copy
     * textures and other special formats (e.g. 0x11) point at buffers that
     * may not be readable for width*height/2 bytes. */
    switch (source->format) {
    case 0x0: case 0x1: case 0x2: case 0x3: case 0x4: case 0x5: case 0x6:
    case 0x8: case 0x9: case 0xa: case 0xe:
        break;
    default:
        return NULL;
    }
    for (entry = s_texture_hash[texture_hash_slot(source)]; entry != NULL;
         entry = entry->hash_next)
        if (same_texture(&entry->source, source)) break;
    if (entry != NULL) {
        {
            entry->last_used_frame = s_frame_counter;
            /* Content sampling once per frame per texture is enough to see
             * mutable textures change between frames. */
            if (entry->hash_frame == s_frame_counter &&
                entry->content_generation == s_texture_content_generation)
                return entry->texture;
            entry->hash_frame = s_frame_counter;
            /* Every sampled byte is a likely cache miss in game memory, and
             * this runs for every texture every frame: do a light 32-sample
             * check per frame (8 samples; it catches edits that touch the
             * image broadly) and the full 256-sample check every 16 frames,
             * staggered per texture.  Movie planes always get the full
             * check. */
            {
                const bool full =
                    source->chroma_u != NULL ||
                    entry->content_generation != s_texture_content_generation ||
                    ((s_frame_counter + ((u32) (uintptr_t) entry >> 4)) & 15u) == 0u;
#ifdef MELEE_VITA_PROFILER
                const u64 sample_started = sceKernelGetProcessTimeWide();
#endif
                const u32 light = texture_sample_hash_n(source, 8u);
                if (!full && light == entry->light_hash) {
#ifdef MELEE_VITA_PROFILER
                    melee_vita_profiler_record_duration(
                        42u, sceKernelGetProcessTimeWide() - sample_started);
#endif
                    return entry->texture;
                }
                sample = texture_sample_hash(source);
                entry->light_hash = light;
#ifdef MELEE_VITA_PROFILER
                melee_vita_profiler_record_duration(
                    42u, sceKernelGetProcessTimeWide() - sample_started);
#endif
            }
            if (entry->content_generation != s_texture_content_generation ||
                entry->sample_hash != sample) {
#ifdef MELEE_VITA_RENDER_TRACE
                melee_vita_log_info(
                    "[TEXREFRESH] data=%p fmt=%u size=%ux%u pal=%p "
                    "old=%08x new=%08x generation=%u,%u",
                    source->data, source->format, source->width, source->height,
                    source->palette, entry->sample_hash, sample,
                    entry->content_generation, s_texture_content_generation);
#endif
                ++s_texture_uploads;
                entry->sample_hash = sample;
                if (refresh_texture(entry, source) != 0) { ++s_texture_failures; return NULL; }
            }
            return entry->texture;
        }
    }
    entry = calloc(1, sizeof(*entry));
    if (entry == NULL) return NULL;
    entry->source = *source;
    sample = texture_sample_hash(source);
    entry->sample_hash = sample;
    entry->light_hash = texture_sample_hash_n(source, 8u);
    entry->hash_frame = s_frame_counter;
    entry->last_used_frame = s_frame_counter;
    {
#ifndef MELEE_VITA_LINEAR_TEXTURES
        const bool allow_swizzle = true;
#else
        const bool allow_swizzle = false;
#endif
        const bool is_yuv = (source->chroma_u != NULL);
        const bool want_swizzle = allow_swizzle && !is_yuv &&
            melee_vita_swizzle_supported(source->width, source->height);
        MeleeVitaTexLayout layout = melee_vita_tex_choose_layout(
            source->format, source->palette_format, source->palette != NULL,
            source->width, source->height, is_yuv, allow_swizzle);
        u32 mip_count = melee_vita_tex_mip_count(
            layout, source->width, source->height,
            want_swizzle, source->min_filter != 0u);
        entry->texture = melee_vgxm_texture_create_ex(
            source->width, source->height, (u32) layout,
            want_swizzle ? 1 : 0, mip_count);
        if (entry->texture == NULL && layout != MELEE_VITA_TEX_RGBA8) {
            layout = MELEE_VITA_TEX_RGBA8;
            mip_count = 1u;
            entry->texture = melee_vgxm_texture_create_ex(
                source->width, source->height, (u32) layout,
                want_swizzle ? 1 : 0, mip_count);
        }
        entry->tex_layout = (u8) layout;
        entry->swizzled = want_swizzle ? 1u : 0u;
        entry->mip_count = (u8) mip_count;
    }
    ++s_texture_uploads;
    if (entry->texture == NULL || refresh_texture(entry, source) != 0) {
        static u32 logged;
        ++s_texture_failures;
        if (logged++ < 16u)
            melee_vita_log_info("[GXR] texture decode failed fmt=%u %ux%u pal=%p",
                                (unsigned) source->format, source->width,
                                source->height, source->palette);
        if (entry->texture != NULL) melee_vgxm_texture_destroy(entry->texture);
        free(entry);
        return NULL;
    }
    melee_vgxm_texture_set_filters(entry->texture,
        source->min_filter != 0u,
        source->mag_filter != 0u);
    {
        const int ru = sceGxmTextureSetUAddrMode(&entry->texture->gxm_tex,
                                                 address_mode(source->wrap_s));
        const int rv = sceGxmTextureSetVAddrMode(&entry->texture->gxm_tex,
                                                 address_mode(source->wrap_t));
        if (source->wrap_s != 0u || source->wrap_t != 0u) {
            static u32 logged;
            if (logged++ < 24u)
                melee_vita_log_info("[GXR] wrap tex %ux%u fmt=%u wrap=%u,%u set=0x%08x,0x%08x",
                                    source->width, source->height,
                                    (unsigned) source->format,
                                    (unsigned) source->wrap_s,
                                    (unsigned) source->wrap_t,
                                    (unsigned) ru, (unsigned) rv);
        }
    }
    entry->next = s_textures;
    s_textures = entry;
    {
        const u32 slot = texture_hash_slot(source);
        entry->hash_next = s_texture_hash[slot];
        s_texture_hash[slot] = entry;
    }
    return entry->texture;
}

/* ===================================================================
 * Render thread
 *
 * The game thread records a frame as a list of commands (each an execute
 * callback plus a payload) and places vertex/index data in a per-frame GPU
 * arena.  At present time the frame is handed to a render thread on the second
 * CPU core, which issues every vita2d/GXM call, while the game thread moves on
 * to the next frame.  At most one frame is in flight: presenting waits for the
 * render thread to finish the previous one.  All GXM context use happens on the
 * render thread; the game thread only creates/uploads textures and compiles
 * shader programs.
 * =================================================================== */
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/sysmem.h>

#define RQ_GPU_ARENA_SIZE (16u * 1024u * 1024u)
#define RQ_CPU_MASK_USER_0 0x10000
#define RQ_CPU_MASK_USER_1 0x20000

typedef struct RqCommand {
    MeleeVitaRqExec exec;
    u32 size; /* payload bytes, aligned to 8 */
} RqCommand;

typedef struct RqFrame {
    u8* cmds;
    u32 size, capacity;
    u8* gpu;
    u32 gpu_used;
    SceUID gpu_uid;
    u32 clear_color;
    u32 native_reasons;
} RqFrame;

static RqFrame s_frames[2];
static u32 s_record;
static RqFrame* s_exec_frame;
static SceUID s_rq_work = -1, s_rq_done = -1, s_rq_thread = -1;
static volatile int s_rq_quit;
static u32 s_next_clear_color = 0xff000000u;
static u32 s_rq_gpu_overflow;

u32 g_melee_vita_gxm_state_epoch;
void melee_vita_prof_add(int zone, u64 us);
#define VPZ_SWAP 2
#define VPZ_TEXUPLOAD 4
#define VPZ_RT_EXEC 11

static SceGxmDepthFunc depth_function(u32 function) __attribute__((unused));
static SceGxmDepthFunc depth_function(u32 function)
{
    static const SceGxmDepthFunc functions[8] = {
        SCE_GXM_DEPTH_FUNC_NEVER, SCE_GXM_DEPTH_FUNC_LESS,
        SCE_GXM_DEPTH_FUNC_EQUAL, SCE_GXM_DEPTH_FUNC_LESS_EQUAL,
        SCE_GXM_DEPTH_FUNC_GREATER, SCE_GXM_DEPTH_FUNC_NOT_EQUAL,
        SCE_GXM_DEPTH_FUNC_GREATER_EQUAL, SCE_GXM_DEPTH_FUNC_ALWAYS,
    };
    return functions[function < 8u ? function : 7u];
}

/* ---- render-thread helpers ---- */

static void rt_default_depth(void)
{
    SceGxmContext* context = melee_vgxm_get_context();
    sceGxmSetFrontDepthFunc(context, SCE_GXM_DEPTH_FUNC_ALWAYS);
    sceGxmSetBackDepthFunc(context, SCE_GXM_DEPTH_FUNC_ALWAYS);
    sceGxmSetFrontDepthWriteEnable(context, SCE_GXM_DEPTH_WRITE_DISABLED);
    sceGxmSetBackDepthWriteEnable(context, SCE_GXM_DEPTH_WRITE_DISABLED);
}

static void rt_set_viewport(u32 width, u32 height, bool clear_depth)
{
    const f32 half_width = (f32) width * 0.5f;
    const f32 half_height = (f32) height * 0.5f;
    sceGxmSetViewport(
        melee_vgxm_get_context(), half_width, half_width,
        half_height, -half_height, clear_depth ? 1.0f : 0.0f,
        clear_depth ? 0.0f : 1.0f);
}

static u32 effective_native_reasons(u32 native_reasons)
{
    bool scaled_shadow_frames = false;
    bool scaled_gx_copy_frames = false;
#ifdef MELEE_VITA_SCALED_SHADOW_FRAMES
    scaled_shadow_frames = true;
#endif
#ifdef MELEE_VITA_SCALED_GX_COPY_FRAMES
    scaled_gx_copy_frames = true;
#endif
    return melee_vita_resolution_filter_native_reasons(
        native_reasons, scaled_shadow_frames, scaled_gx_copy_frames);
}

static bool resolution_target_create_ex(int option, bool allow_native)
{
    MeleeVitaResolutionTarget* target;
    u32 width;
    u32 height;

    if (option == MELEE_VITA_RESOLUTION_NATIVE && !allow_native)
        return true;
    if (!melee_vita_resolution_option_dimensions(option, &width, &height))
        return false;
    target = &s_resolution_targets[option];
    if (target->texture != NULL)
        return true;
    target->texture = melee_vgxm_target_create(
        width, height, VITA_MAIN_SCENES_PER_FRAME, 1);
    if (target->texture == NULL) {
        melee_vita_log_info(
            "[GXM] internal EFB allocation failed for %ux%u; setting unchanged",
            width, height);
        return false;
    }
    melee_vgxm_texture_set_filters(target->texture, 1, 1);
    melee_vita_log_info(
        "[GXM] internal EFB target ready %ux%u", width, height);
    return true;
}

static bool resolution_target_create(int option)
{
    return resolution_target_create_ex(option, false);
}

static bool resolution_scaling_enabled(void)
{
    return s_menu_resolution_option != MELEE_VITA_RESOLUTION_NATIVE ||
           s_gameplay_resolution_option != MELEE_VITA_RESOLUTION_NATIVE;
}

static void rt_begin_scene_impl(u32 clear_color, int clear);
static void rt_begin_scene(u32 clear_color, int clear)
{
    const u64 profile_start = sceKernelGetProcessTimeWide();
    rt_begin_scene_impl(clear_color, clear);
    melee_vita_profiler_record_duration(
        24u, sceKernelGetProcessTimeWide() - profile_start);
}

static void rt_begin_scene_impl(u32 clear_color, int clear)
{
    extern u8 melee_vita_current_scene_kind(void);
    SceGxmContext* context;
    const u32 raw_native_reasons =
        s_exec_frame != NULL ? s_exec_frame->native_reasons : 0u;
    const u32 native_reasons =
        effective_native_reasons(raw_native_reasons);
    const u8 scene_kind = melee_vita_current_scene_kind();
    /* Per-scene smart resolution: only heavy translucent Title (0) & Main
     * Menu (1) use s_menu_resolution_option; Gameplay, CSS, SSS, Results use
     * s_gameplay_resolution_option (default native 960x544 @ 60 FPS). */
    const bool heavy_menu = (scene_kind == 0u || scene_kind == 1u) &&
        !melee_vita_resolution_is_gameplay_frame(raw_native_reasons);
    int option = heavy_menu ? s_menu_resolution_option
                            : s_gameplay_resolution_option;
    s_active_internal_target = NULL;
    if (native_reasons == 0u &&
        option > MELEE_VITA_RESOLUTION_NATIVE &&
        option < MELEE_VITA_RESOLUTION_OPTION_COUNT) {
        s_active_internal_target = s_resolution_targets[option].texture;
    }
    /* Split native 960x544 frames (EFB copy or shadow map) use an offscreen
     * 960x544 target so depth ForceStore/ForceLoad and color/depth readback
     * pointers are exact without --wrap linker hacks. */
    if (s_active_internal_target == NULL && s_rt_split_frame != 0) {
        if (resolution_target_create_ex(MELEE_VITA_RESOLUTION_NATIVE, true)) {
            s_active_internal_target =
                s_resolution_targets[MELEE_VITA_RESOLUTION_NATIVE].texture;
            option = MELEE_VITA_RESOLUTION_NATIVE;
        }
    }
    s_rendering_internal = s_active_internal_target != NULL;
    s_active_resolution_option = s_rendering_internal
        ? option : MELEE_VITA_RESOLUTION_NATIVE;
    if (!melee_vita_resolution_option_dimensions(
            s_active_resolution_option, &s_render_width, &s_render_height)) {
        s_active_resolution_option = MELEE_VITA_RESOLUTION_NATIVE;
        s_active_internal_target = NULL;
        s_rendering_internal = false;
        s_render_width = MELEE_VITA_DISPLAY_WIDTH;
        s_render_height = MELEE_VITA_DISPLAY_HEIGHT;
    }
    if (s_rendering_internal) {
        melee_vgxm_begin_target_scene(
            s_active_internal_target, s_rt_split_frame, !clear,
            &s_main_color_data, &s_main_color_stride, &s_main_depth_data);
    } else {
        s_main_color_data = NULL;
        s_main_color_stride = 0u;
        s_main_depth_data = NULL;
        melee_vgxm_begin_display_scene();
    }
    ++g_melee_vita_gxm_state_epoch;
    context = melee_vgxm_get_context();
    rt_set_viewport(s_render_width, s_render_height, false);
    if (clear) {
        /* GXCopyDisp(..., GX_TRUE) clears the EFB depth buffer as well as
         * color.  Force the clear quad to the far plane so depth from the
         * previous frame cannot occlude the next one. */
        sceGxmSetFrontDepthFunc(context, SCE_GXM_DEPTH_FUNC_ALWAYS);
        sceGxmSetBackDepthFunc(context, SCE_GXM_DEPTH_FUNC_ALWAYS);
        sceGxmSetFrontDepthWriteEnable(context, SCE_GXM_DEPTH_WRITE_ENABLED);
        sceGxmSetBackDepthWriteEnable(context, SCE_GXM_DEPTH_WRITE_ENABLED);
        sceGxmSetCullMode(context, SCE_GXM_CULL_NONE);
        rt_set_viewport(s_render_width, s_render_height, true);
        melee_vgxm_draw_rect(0.0f, 0.0f,
                             (f32) s_render_width, (f32) s_render_height,
                             s_render_width, s_render_height,
                             clear_color, MELEE_VGXM_BLEND_OPAQUE);
        rt_set_viewport(s_render_width, s_render_height, false);
    }
    rt_default_depth();
}

static void exec_copy(const void* payload);
static void exec_target(const void* payload);

/* Does this recorded frame end and resume the main scene part-way? */
static int rq_frame_splits(const RqFrame* frame)
{
    u32 offset = 0;
    while (offset < frame->size) {
        const RqCommand* command = (const RqCommand*) (frame->cmds + offset);
        if (command->exec == exec_copy || command->exec == exec_target)
            return 1;
        offset += sizeof(RqCommand) + command->size;
    }
    return 0;
}

static int render_thread(SceSize args, void* argp)
{
    (void) args;
    (void) argp;
    for (;;) {
        RqFrame* frame;
        u32 offset = 0;
        u64 t0;
        sceKernelWaitSema(s_rq_work, 1, NULL);
        if (s_rq_quit) break;
        frame = s_exec_frame;
        t0 = sceKernelGetProcessTimeWide();
        s_rt_split_frame = rq_frame_splits(frame);
        melee_vgxm_begin_frame();
        s_rt_frame_open = 1;
        rt_begin_scene(frame->clear_color, 1);
        while (offset < frame->size) {
            const RqCommand* command = (const RqCommand*) (frame->cmds + offset);
            offset += sizeof(RqCommand);
            command->exec(frame->cmds + offset);
            offset += command->size;
        }
        if (s_rt_frame_open) {
            if (s_rendering_internal)
                melee_vgxm_end_target_scene();
            else
                melee_vgxm_end_display_scene();
            melee_vgxm_end_frame();
            s_rt_frame_open = 0;
        }
        melee_vita_prof_add(VPZ_RT_EXEC, sceKernelGetProcessTimeWide() - t0);
        sceKernelSignalSema(s_rq_done, 1);
    }
    sceKernelSignalSema(s_rq_done, 1);
    return 0;
}

/* Blocks until the render thread is idle (no frame in flight). */
static void rq_wait_idle(void)
{
    gxs_drain();
    if (s_rq_done < 0) return;
    sceKernelWaitSema(s_rq_done, 1, NULL);
    sceKernelSignalSema(s_rq_done, 1);
}

void melee_vita_gxm_wait_idle(void)
{
    if (s_initialized) rq_wait_idle();
}

/* ---- game-thread recording API ---- */

/* Game-thread pushes go through the submit worker's ring while it runs, so
 * they stay ordered with the draws queued before them. */
typedef struct RqRaw {
    MeleeVitaRqExec exec;
    u32 size;
    u8 payload[];
} RqRaw;

static void run_raw(void* payload)
{
    const RqRaw* raw = payload;
    void* out = melee_vita_rq_push_direct(raw->exec, raw->size);
    if (out != NULL) memcpy(out, raw->payload, raw->size);
}

void* melee_vita_rq_push(MeleeVitaRqExec exec, u32 payload_size)
{
    if (gxs_active()) {
        RqRaw* raw = gxs_alloc(run_raw, sizeof(RqRaw) + payload_size);
        if (raw != NULL) {
            raw->exec = exec;
            raw->size = payload_size;
            memset(raw->payload, 0, payload_size);
            return raw->payload;
        }
        gxs_drain();
    }
    return melee_vita_rq_push_direct(exec, payload_size);
}

void* melee_vita_rq_push_direct(MeleeVitaRqExec exec, u32 payload_size)
{
    RqFrame* frame = &s_frames[s_record];
    const u32 aligned = (payload_size + 7u) & ~7u;
    const u32 needed = frame->size + sizeof(RqCommand) + aligned;
    RqCommand* command;
    if (!s_initialized) return NULL;
    if (needed > frame->capacity) {
        u32 capacity = frame->capacity ? frame->capacity : 1u << 20;
        u8* grown;
        while (capacity < needed) capacity *= 2u;
        grown = realloc(frame->cmds, capacity);
        if (grown == NULL) return NULL;
        frame->cmds = grown;
        frame->capacity = capacity;
    }
    command = (RqCommand*) (frame->cmds + frame->size);
    command->exec = exec;
    command->size = aligned;
    frame->size = needed;
    return (u8*) command + sizeof(RqCommand);
}

void* melee_vita_rq_alloc_gpu(u32 size, u32 align)
{
    RqFrame* frame = &s_frames[s_record];
    u32 offset;
    if (!s_initialized || frame->gpu == NULL || size == 0) return NULL;
    if (align < 4u) align = 4u;
    offset = (frame->gpu_used + align - 1u) & ~(align - 1u);
    if (offset + size > RQ_GPU_ARENA_SIZE) {
        if (s_rq_gpu_overflow++ < 4u)
            melee_vita_log_info("[RQ] per-frame GPU arena full (%u bytes requested)", size);
        return NULL;
    }
    frame->gpu_used = offset + size;
    return frame->gpu + offset;
}

void melee_vita_gxm_begin_frame(void) {}

void melee_vita_gxm_require_full_resolution(u32 reason)
{
    RqFrame* frame;
    if (!resolution_scaling_enabled() || reason == 0u) return;
    frame = &s_frames[s_record];
    frame->native_reasons |= reason;
}

u32 melee_vita_gxm_render_width(void) { return s_render_width; }
u32 melee_vita_gxm_render_height(void) { return s_render_height; }

#ifdef MELEE_VITA_RUNTIME_RESOLUTION_MENU
#define VITA_RESOLUTION_CONFIG_PATH "ux0:data/melee/resolution-settings-vitagxm.bin"
#define VITA_RESOLUTION_CONFIG_TEMP_PATH \
    "ux0:data/melee/resolution-settings-vitagxm.tmp"
#define VITA_RESOLUTION_CONFIG_MAGIC 0x31525356u
#define VITA_RESOLUTION_CONFIG_VERSION 1u

typedef struct MeleeVitaResolutionConfig {
    u32 magic;
    u32 version;
    s32 menu_option;
    s32 gameplay_option;
} MeleeVitaResolutionConfig;

static void resolution_config_load(void)
{
    MeleeVitaResolutionConfig config;
    FILE* file = fopen(VITA_RESOLUTION_CONFIG_PATH, "rb");
    bool valid;
    if (file == NULL)
        return;
    valid = fread(&config, sizeof(config), 1u, file) == 1u &&
            fgetc(file) == EOF &&
            config.magic == VITA_RESOLUTION_CONFIG_MAGIC &&
            config.version == VITA_RESOLUTION_CONFIG_VERSION &&
            config.menu_option >= MELEE_VITA_RESOLUTION_NATIVE &&
            config.menu_option < MELEE_VITA_RESOLUTION_OPTION_COUNT &&
            config.gameplay_option >= MELEE_VITA_RESOLUTION_NATIVE &&
            config.gameplay_option < MELEE_VITA_RESOLUTION_OPTION_COUNT;
    fclose(file);
    if (!valid) {
        melee_vita_log_info(
            "[GXM] ignored malformed resolution settings; using build defaults");
        return;
    }
    g_melee_vita_menu_resolution_option = config.menu_option;
    g_melee_vita_gameplay_resolution_option = config.gameplay_option;
}

static void resolution_config_save(void)
{
    const MeleeVitaResolutionConfig config = {
        VITA_RESOLUTION_CONFIG_MAGIC,
        VITA_RESOLUTION_CONFIG_VERSION,
        g_melee_vita_menu_resolution_option,
        g_melee_vita_gameplay_resolution_option,
    };
    FILE* file = fopen(VITA_RESOLUTION_CONFIG_TEMP_PATH, "wb");
    bool valid = file != NULL;
    if (valid)
        valid = fwrite(&config, sizeof(config), 1u, file) == 1u;
    if (file != NULL && fclose(file) != 0)
        valid = false;
    if (valid) {
        remove(VITA_RESOLUTION_CONFIG_PATH);
        valid = rename(
                    VITA_RESOLUTION_CONFIG_TEMP_PATH,
                    VITA_RESOLUTION_CONFIG_PATH) == 0;
    }
    if (!valid) {
        remove(VITA_RESOLUTION_CONFIG_TEMP_PATH);
        melee_vita_log_info("[GXM] failed to persist resolution settings");
    }
}

bool melee_vita_gxm_apply_resolution_options(void)
{
    const int requested_menu = g_melee_vita_menu_resolution_option;
    const int requested_gameplay =
        g_melee_vita_gameplay_resolution_option;
    u32 menu_width;
    u32 menu_height;
    u32 gameplay_width;
    u32 gameplay_height;

    if (!s_initialized ||
        !melee_vita_resolution_option_dimensions(
            requested_menu, &menu_width, &menu_height) ||
        !melee_vita_resolution_option_dimensions(
            requested_gameplay, &gameplay_width, &gameplay_height)) {
        g_melee_vita_menu_resolution_option = s_menu_resolution_option;
        g_melee_vita_gameplay_resolution_option =
            s_gameplay_resolution_option;
        return false;
    }
    rq_wait_idle();
    melee_vgxm_wait_idle();
    if (!resolution_target_create(requested_menu) ||
        !resolution_target_create(requested_gameplay)) {
        g_melee_vita_menu_resolution_option = s_menu_resolution_option;
        g_melee_vita_gameplay_resolution_option =
            s_gameplay_resolution_option;
        return false;
    }
    s_menu_resolution_option = requested_menu;
    s_gameplay_resolution_option = requested_gameplay;
    resolution_config_save();
    melee_vita_log_info(
        "[GXM] live resolution menu=%ux%u gameplay=%ux%u",
        menu_width, menu_height, gameplay_width, gameplay_height);
    return true;
}
#endif

int melee_vita_gxm_init(void)
{
    if (s_initialized) return 0;
    if (melee_vgxm_init() != 0) return -1;
#ifdef MELEE_VITA_RUNTIME_RESOLUTION_MENU
    resolution_config_load();
    s_menu_resolution_option = g_melee_vita_menu_resolution_option;
    s_gameplay_resolution_option =
        g_melee_vita_gameplay_resolution_option;
#endif
    if (!resolution_target_create(s_menu_resolution_option))
        s_menu_resolution_option = MELEE_VITA_RESOLUTION_NATIVE;
    if (!resolution_target_create(s_gameplay_resolution_option))
        s_gameplay_resolution_option = MELEE_VITA_RESOLUTION_NATIVE;
#ifdef MELEE_VITA_RUNTIME_RESOLUTION_MENU
    g_melee_vita_menu_resolution_option = s_menu_resolution_option;
    g_melee_vita_gameplay_resolution_option =
        s_gameplay_resolution_option;
#endif
    {
        u32 menu_width = 0;
        u32 menu_height = 0;
        u32 gameplay_width = 0;
        u32 gameplay_height = 0;
        melee_vita_resolution_option_dimensions(
            s_menu_resolution_option, &menu_width, &menu_height);
        melee_vita_resolution_option_dimensions(
            s_gameplay_resolution_option,
            &gameplay_width, &gameplay_height);
        melee_vita_log_info(
            "[GXM] resolution menu=%ux%u gameplay=%ux%u; "
            "presentation remains %ux%u",
            menu_width, menu_height, gameplay_width, gameplay_height,
            MELEE_VITA_DISPLAY_WIDTH, MELEE_VITA_DISPLAY_HEIGHT);
    }
    for (u32 i = 0; i < 2u; ++i) {
        void* base = NULL;
        s_frames[i].gpu_uid = sceKernelAllocMemBlock("melee_rq", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
                                                    RQ_GPU_ARENA_SIZE, NULL);
        if (s_frames[i].gpu_uid < 0 || sceKernelGetMemBlockBase(s_frames[i].gpu_uid, &base) < 0 ||
            sceGxmMapMemory(base, RQ_GPU_ARENA_SIZE,
                            SCE_GXM_MEMORY_ATTRIB_READ | SCE_GXM_MEMORY_ATTRIB_WRITE) < 0) {
            melee_vita_log_info("[RQ] GPU arena allocation failed");
            return -1;
        }
        s_frames[i].gpu = base;
        s_frames[i].clear_color = 0xff000000u;
    }
    s_rq_work = sceKernelCreateSema("melee_rq_work", 0, 0, 1, NULL);
    s_rq_done = sceKernelCreateSema("melee_rq_done", 0, 1, 1, NULL);
    s_rq_thread = sceKernelCreateThread("melee_render", render_thread, 0x10000100,
                                        256 * 1024, 0, RQ_CPU_MASK_USER_1, NULL);
    if (s_rq_work < 0 || s_rq_done < 0 || s_rq_thread < 0 ||
        sceKernelStartThread(s_rq_thread, 0, NULL) < 0) {
        melee_vita_log_info("[RQ] render thread creation failed");
        return -1;
    }
    sceKernelChangeThreadCpuAffinityMask(sceKernelGetThreadId(), RQ_CPU_MASK_USER_0);
    s_initialized = 1;
    melee_vita_log_info("[RQ] render thread started on core 1");
#ifndef MELEE_VITA_GX_LEGACY_RENDERER
    if (gxr_init() != 0)
        melee_vita_log_info("[GXR] falling back to the legacy VitaGXM 2D GX path");
    else
        gxs_init();
#endif
    melee_vita_ui_init();
    return 0;
}

void melee_vita_gxm_shutdown(void)
{
    if (!s_initialized) return;
    rq_wait_idle();
    s_rq_quit = 1;
    sceKernelSignalSema(s_rq_work, 1);
    sceKernelWaitThreadEnd(s_rq_thread, NULL, NULL);
    melee_vgxm_wait_idle();
    free_textures();
    melee_vita_ui_shutdown();
    for (int option = MELEE_VITA_RESOLUTION_NATIVE;
         option < MELEE_VITA_RESOLUTION_OPTION_COUNT; ++option) {
        MeleeVitaResolutionTarget* target =
            &s_resolution_targets[option];
        if (target->texture != NULL) {
            melee_vgxm_texture_destroy(target->texture);
            target->texture = NULL;
        }
    }
    s_active_internal_target = NULL;
    melee_vgxm_shutdown();
    s_initialized = 0;
}

/* ---- deferred texture frees (the render thread may still sample them) ---- */

#define RQ_GRAVEYARD 32u
static struct { MeleeVitaTexture* texture; u32 frame; } s_graveyard[RQ_GRAVEYARD];

static void retire_texture(MeleeVitaTexture* texture)
{
    u32 i;
    if (texture == NULL) return;
    for (i = 0; i < RQ_GRAVEYARD; ++i)
        if (s_graveyard[i].texture == NULL) {
            s_graveyard[i].texture = texture;
            s_graveyard[i].frame = s_frame_counter;
            return;
        }
    rq_wait_idle();
    melee_vgxm_texture_destroy(texture);
}

static void collect_graveyard(void)
{
    for (u32 i = 0; i < RQ_GRAVEYARD; ++i)
        if (s_graveyard[i].texture != NULL && s_frame_counter - s_graveyard[i].frame >= 3u) {
            melee_vgxm_texture_destroy(s_graveyard[i].texture);
            s_graveyard[i].texture = NULL;
        }
}

static void free_copy_textures(void)
{
    for (u32 i = 0; i < VITA_COPY_TEXTURES; ++i) {
        if (s_copy_textures[i].texture != NULL)
            melee_vgxm_texture_destroy(s_copy_textures[i].texture);
    }
    memset(s_copy_textures, 0, sizeof(s_copy_textures));
    for (u32 i = 0; i < RQ_GRAVEYARD; ++i) {
        if (s_graveyard[i].texture != NULL)
            melee_vgxm_texture_destroy(s_graveyard[i].texture);
    }
    memset(s_graveyard, 0, sizeof(s_graveyard));
}

void melee_vita_gxm_prepare_texture_invalidation(void)
{
#ifndef MELEE_VITA_RELEASE
    const u64 started = sceKernelGetProcessTimeWide();
#endif
    if (s_texture_invalidation_pending) return;
    s_texture_invalidation_pending = 1;
    if (s_initialized) rq_wait_idle();
#ifndef MELEE_VITA_RELEASE
    melee_vita_log_info(
        "[TRANSITION] texture queue drain=%lluus",
        (unsigned long long) (sceKernelGetProcessTimeWide() - started));
#endif
}

void melee_vita_gxm_invalidate_textures(void)
{
    gxs_drain();
#ifndef MELEE_VITA_RELEASE
    u32 textures = 0;
    u32 copies = 0;
    u32 retired = 0;
    u64 gpu_done;
    const u64 started = sceKernelGetProcessTimeWide();
    for (VitaTextureCacheEntry* entry = s_textures; entry != NULL;
         entry = entry->next)
        ++textures;
    for (u32 i = 0; i < VITA_COPY_TEXTURES; ++i)
        if (s_copy_textures[i].texture != NULL) ++copies;
    for (u32 i = 0; i < RQ_GRAVEYARD; ++i)
        if (s_graveyard[i].texture != NULL) ++retired;
#endif
    if (!s_texture_invalidation_pending)
        melee_vita_gxm_prepare_texture_invalidation();
    if (s_initialized) {
        melee_vgxm_wait_idle();
    }
#ifndef MELEE_VITA_RELEASE
    gpu_done = sceKernelGetProcessTimeWide();
#endif
    free_textures();
    free_copy_textures();
    gxr_flush_warm_cache();
    s_texture_invalidation_pending = 0;
#ifndef MELEE_VITA_RELEASE
    melee_vita_log_info(
        "[TRANSITION] texture gpu-wait=%lluus free=%lluus "
        "textures=%u copies=%u retired=%u",
        (unsigned long long) (gpu_done - started),
        (unsigned long long) (sceKernelGetProcessTimeWide() - gpu_done),
        textures, copies, retired);
#endif
}

void melee_vita_gxm_log_memory(const char* phase)
{
#ifndef MELEE_VITA_RELEASE
    SceKernelFreeMemorySizeInfo memory = { 0 };
    u32 textures = 0;
    u32 copies = 0;
    u32 retired = 0;
    for (VitaTextureCacheEntry* entry = s_textures; entry != NULL;
         entry = entry->next)
        ++textures;
    for (u32 i = 0; i < VITA_COPY_TEXTURES; ++i)
        if (s_copy_textures[i].texture != NULL) ++copies;
    for (u32 i = 0; i < RQ_GRAVEYARD; ++i)
        if (s_graveyard[i].texture != NULL) ++retired;
    memory.size = sizeof(memory);
    if (sceKernelGetFreeMemorySize(&memory) < 0) {
        melee_vita_log_info("[MEM] %s query failed", phase);
        return;
    }
    melee_vita_log_info(
        "[MEM] %s free user=%uKiB cdram=%uKiB phycont=%uKiB "
        "textures=%u copies=%u retired=%u",
        phase, (unsigned) memory.size_user / 1024u,
        (unsigned) memory.size_cdram / 1024u,
        (unsigned) memory.size_phycont / 1024u, textures, copies, retired);
#else
    (void) phase;
#endif
}

/* A VitaGXM offscreen render target over its own color buffer, so a texture
 * copy or shadow pass can be drawn into it on the GPU. */
static MeleeVitaTexture* create_copy_target(u32 width, u32 height)
{
    MeleeVitaTexture* texture = melee_vgxm_target_create(width, height, 1u, 0);
    if (texture == NULL) {
        melee_vita_log_info("[GXCOPY] target alloc failed %ux%u", width, height);
        return NULL;
    }
    return texture;
}

MeleeVitaTexture* melee_vita_gxm_copy_texture(const void* key, u32 width,
                                              u32 height, bool* created)
{
    u32 c, free_slot = VITA_COPY_TEXTURES;
    /* Queued draws resolve textures through s_copy_textures. */
    gxs_drain();
    if (created != NULL) *created = false;
    for (c = 0; c < VITA_COPY_TEXTURES; ++c) {
        if (s_copy_textures[c].binding.key == key) {
            const u32 generation =
                melee_vita_heap_allocation_generation(key);
            if (s_copy_textures[c].width == width &&
                s_copy_textures[c].height == height &&
                s_copy_textures[c].texture != NULL &&
                melee_vita_copy_texture_binding_matches(
                    &s_copy_textures[c].binding, key, generation)) {
                s_copy_textures[c].frame = s_frame_counter;
                return s_copy_textures[c].texture;
            }
            retire_texture(s_copy_textures[c].texture);
            s_copy_textures[c].texture = NULL;
            free_slot = c;
            break;
        }
        if (s_copy_textures[c].binding.key == NULL &&
            free_slot == VITA_COPY_TEXTURES)
            free_slot = c;
    }
    if (free_slot == VITA_COPY_TEXTURES) {
        /* Recycle the map that has gone longest without a copy, so a live one
         * (the Pokemon Stadium monitor) is never the one dropped. */
        free_slot = 0;
        for (c = 1; c < VITA_COPY_TEXTURES; ++c)
            if (s_copy_textures[c].frame < s_copy_textures[free_slot].frame) free_slot = c;
        retire_texture(s_copy_textures[free_slot].texture);
        s_copy_textures[free_slot].texture = NULL;
    }
    melee_vita_copy_texture_bind(
        &s_copy_textures[free_slot].binding, key,
        melee_vita_heap_allocation_generation(key));
    s_copy_textures[free_slot].width = width;
    s_copy_textures[free_slot].height = height;
    s_copy_textures[free_slot].frame = s_frame_counter;
    s_copy_textures[free_slot].texture = create_copy_target(width, height);
    if (s_copy_textures[free_slot].texture != NULL) {
        if (created != NULL) *created = true;
        melee_vgxm_texture_set_filters(s_copy_textures[free_slot].texture, 1, 1);
        /* Copied maps are sampled by projection (HSD shadow maps especially),
         * so anything outside the map must clamp to its edge, not repeat. */
        sceGxmTextureSetUAddrMode(&s_copy_textures[free_slot].texture->gxm_tex, SCE_GXM_TEXTURE_ADDR_CLAMP);
        sceGxmTextureSetVAddrMode(&s_copy_textures[free_slot].texture->gxm_tex, SCE_GXM_TEXTURE_ADDR_CLAMP);
    } else
        melee_vita_copy_texture_bind(
            &s_copy_textures[free_slot].binding, NULL, 0);
    return s_copy_textures[free_slot].texture;
}

MeleeVitaTexture* melee_vita_gxm_texture(const MeleeVitaTextureSource* source)
{
#ifdef MELEE_VITA_PROFILER
    const u64 started = sceKernelGetProcessTimeWide();
    MeleeVitaTexture* texture = get_texture(source);
    melee_vita_profiler_record_duration(
        40u, sceKernelGetProcessTimeWide() - started);
    melee_vita_profiler_record_duration(41u, 1u);
    return texture;
#else
    return get_texture(source);
#endif
}

/* ---- EFB copy ---- */

typedef struct RqCopy {
    MeleeVitaTexture* target;
    GxrVertex* vertices;
    u16* indices;
    u32 width, height;
    f32 x0, y0, sx, sy;
    u32 format;
    u32 clear;
} RqCopy;

typedef struct RqCopyClear {
    f32 x, y, width, height;
} RqCopyClear;

static void* render_fb(void)
{
    return s_main_color_data;
}

static void clear_copy_region(f32 x, f32 y, f32 width, f32 height)
{
    SceGxmContext* context = melee_vgxm_get_context();
    const f32 scale_x =
        (f32) s_render_width / (f32) MELEE_VITA_DISPLAY_WIDTH;
    const f32 scale_y =
        (f32) s_render_height / (f32) MELEE_VITA_DISPLAY_HEIGHT;
    ++g_melee_vita_gxm_state_epoch;
    sceGxmSetFrontDepthFunc(context, SCE_GXM_DEPTH_FUNC_ALWAYS);
    sceGxmSetBackDepthFunc(context, SCE_GXM_DEPTH_FUNC_ALWAYS);
    sceGxmSetFrontDepthWriteEnable(context, SCE_GXM_DEPTH_WRITE_ENABLED);
    sceGxmSetBackDepthWriteEnable(context, SCE_GXM_DEPTH_WRITE_ENABLED);
    /* zScale 0 / zOffset 1 writes the far plane, as a GX clear does. */
    rt_set_viewport(s_render_width, s_render_height, true);
    melee_vgxm_draw_rect(x * scale_x, y * scale_y,
                         width > 0.0f ? width * scale_x : 1.0f,
                         height > 0.0f ? height * scale_y : 1.0f,
                         s_render_width, s_render_height,
                         s_exec_frame->clear_color, MELEE_VGXM_BLEND_OPAQUE);
    rt_set_viewport(s_render_width, s_render_height, false);
    rt_default_depth();
}

static void exec_copy_clear(const void* payload)
{
    const RqCopyClear* clear = payload;
    clear_copy_region(clear->x, clear->y, clear->width, clear->height);
}

static void exec_copy_impl(const void* payload);
static void exec_copy(const void* payload)
{
    const u64 profile_start = sceKernelGetProcessTimeWide();
    exec_copy_impl(payload);
    melee_vita_profiler_record_duration(
        25u, sceKernelGetProcessTimeWide() - profile_start);
}

static void exec_copy_impl(const void* payload)
{
    const RqCopy* c = payload;
    SceGxmContext* context = melee_vgxm_get_context();
    const bool depth_copy = c->format == GX_TF_Z24X8;
    const void* fb = depth_copy ? s_main_depth_data : render_fb();
    if (s_rendering_internal)
        melee_vgxm_end_target_scene();
    else
        melee_vgxm_end_display_scene();
#ifdef MELEE_VITA_RENDER_TRACE
    {
        static u32 logged, window;
        if (window != s_frame_counter / 600u) { window = s_frame_counter / 600u; logged = 0; }
        if (logged++ < 4u)
            melee_vita_log_info("[GXCOPY] exec %ux%u fmt=0x%x src=%.1f,%.1f step=%.3f,%.3f rt=%p",
                                c->width, c->height, (unsigned) c->format,
                                c->x0, c->y0, c->sx, c->sy,
                                c->target ? (void*) c->target->gxm_rtgt : NULL);
    }
#endif
    if (fb != NULL && c->target != NULL && c->target->gxm_rtgt != NULL) {
        /* GPU copy: sample the partially rendered back buffer, including its
         * alpha, into the render-target texture.  Results portraits and Snag
         * a Trophy composite these captures over another scene. */
        static SceGxmTexture source_tex;
        const f32 tex_w = (f32) c->width * c->sx;
        const f32 tex_h = (f32) c->height * c->sy;
        int texture_error;
        if (depth_copy)
            texture_error = sceGxmTextureInitTiled(
                &source_tex, fb, SCE_GXM_TEXTURE_FORMAT_U24X8_DS,
                s_render_width, s_render_height, 0);
        else
            texture_error = sceGxmTextureInitLinearStrided(
                &source_tex, fb, SCE_GXM_TEXTURE_FORMAT_A8B8G8R8,
                s_render_width, s_render_height,
                s_main_color_stride * sizeof(u32));
        if (texture_error < 0) {
            melee_vita_log_info(
                "[GXCOPY] source texture init failed fmt=0x%x error=0x%08x",
                (unsigned) c->format, (unsigned) texture_error);
        }
        sceGxmTextureSetMinFilter(
            &source_tex, depth_copy ? SCE_GXM_TEXTURE_FILTER_POINT
                                    : SCE_GXM_TEXTURE_FILTER_LINEAR);
        sceGxmTextureSetMagFilter(
            &source_tex, depth_copy ? SCE_GXM_TEXTURE_FILTER_POINT
                                    : SCE_GXM_TEXTURE_FILTER_LINEAR);
        {
            const int err = melee_vgxm_begin_target_scene(
                c->target, 0, 0, NULL, NULL, NULL);
            static u32 logged;
            if (err < 0 && logged++ < 8u)
                melee_vita_log_info("[GXCOPY] begin scene failed 0x%08x", (unsigned) err);
        }
        sceGxmSetViewport(context, (f32) c->width * 0.5f, (f32) c->width * 0.5f,
                          (f32) c->height * 0.5f, -(f32) c->height * 0.5f, 0.0f, 1.0f);
        sceGxmSetCullMode(context, SCE_GXM_CULL_NONE);
        rt_default_depth();
        if (depth_copy && texture_error >= 0) {
            if (!gxr_copy_depth(&source_tex, c->vertices, c->indices))
                melee_vita_log_info("[GXCOPY] depth copy draw unavailable");
        } else if (!depth_copy && texture_error >= 0 &&
                   tex_w > 0.0f && tex_h > 0.0f) {
            if (!gxr_copy_color(&source_tex, c->vertices, c->indices))
                melee_vita_log_info("[GXCOPY] color copy draw unavailable");
        }
        melee_vgxm_end_target_scene();
        rt_set_viewport(s_render_width, s_render_height, false);
    }
    /* GXCopyTex(clear) clears the rectangle it copied, not the whole frame:
     * clearing everything would wipe a scene that was already drawn (the
     * shadow map copy happens part-way through the frame). */
    rt_begin_scene(s_exec_frame->clear_color, 0);
    if (c->clear) {
        const f32 w = (f32) c->width * c->sx;
        const f32 h = (f32) c->height * c->sy;
        clear_copy_region(c->x0, c->y0, w, h);
    }
}
/* ---- offscreen passes -----------------------------------------------------
 *
 * HSD renders a shadow map by drawing silhouettes into a corner of the frame
 * and copying that rectangle out.  Doing the same here made the map depend on
 * whatever else had been drawn into that corner, so those passes are given
 * their own render target instead: the drawing goes straight into the map. */

typedef struct RqTarget {
    MeleeVitaTexture* target;
    u32 width, height;
    u32 clear_color;
    u32 begin;
} RqTarget;

static void exec_target(const void* payload)
{
    const RqTarget* t = payload;
    SceGxmContext* context = melee_vgxm_get_context();
#ifdef MELEE_VITA_RENDER_TRACE
    {
        static u32 logged, window;
        if (window != s_frame_counter / 600u) { window = s_frame_counter / 600u; logged = 0; }
        if (logged++ < 4u)
            melee_vita_log_info("[TARGET] %s %ux%u rt=%p", t->begin ? "begin" : "end", t->width, t->height,
                                t->target ? (void*) t->target->gxm_rtgt : NULL);
    }
#endif
    if (t->begin) {
        if (t->target == NULL || t->target->gxm_rtgt == NULL) return;
        if (s_rendering_internal)
            melee_vgxm_end_target_scene();
        else
            melee_vgxm_end_display_scene();
        s_render_width = t->width;
        s_render_height = t->height;
        melee_vgxm_begin_target_scene(t->target, 0, 0, NULL, NULL, NULL);
        ++g_melee_vita_gxm_state_epoch;
        {
            const f32 hw = (f32) t->width * 0.5f;
            const f32 hh = (f32) t->height * 0.5f;
            sceGxmSetViewport(context, hw, hw, hh, -hh, 0.0f, 1.0f);
        }
        sceGxmSetCullMode(context, SCE_GXM_CULL_NONE);
        rt_default_depth();
        /* The map starts fully lit; silhouettes darken it. */
        melee_vgxm_draw_rect(0.0f, 0.0f, (f32) t->width, (f32) t->height,
                             t->width, t->height, t->clear_color,
                             MELEE_VGXM_BLEND_OPAQUE);
    } else {
        melee_vgxm_end_target_scene();
        rt_begin_scene(s_exec_frame->clear_color, 0);
    }
}

void melee_vita_gxm_begin_target(struct MeleeVitaTexture* target, u32 width, u32 height,
                                 u32 clear_color)
{
    RqTarget* t = melee_vita_rq_push(exec_target, sizeof(RqTarget));
    if (t == NULL) return;
    t->target = target;
    t->width = width;
    t->height = height;
    t->clear_color = clear_color;
    t->begin = 1u;
}

void melee_vita_gxm_end_target(void)
{
    RqTarget* t = melee_vita_rq_push(exec_target, sizeof(RqTarget));
    if (t == NULL) return;
    t->target = NULL;
    t->width = t->height = 0u;
    t->clear_color = 0u;
    t->begin = 0u;
}

void melee_vita_gxm_queue_copy(struct MeleeVitaTexture* target, u32 width, u32 height,
                               f32 x0, f32 y0, f32 sx, f32 sy, u32 format,
                               int clear)
{
    RqCopy* c = melee_vita_rq_push(exec_copy, sizeof(RqCopy));
    if (c == NULL) {
        melee_vita_gxm_require_full_resolution(
            MELEE_VITA_NATIVE_REASON_UNSUPPORTED_COPY);
        return;
    }
    memset(c, 0, sizeof(*c));
    c->target = target;
    c->width = width;
    c->height = height;
    c->x0 = x0; c->y0 = y0; c->sx = sx; c->sy = sy;
    c->format = format;
    c->clear = clear ? 1u : 0u;
    if (target == NULL || width == 0u || height == 0u ||
        x0 < 0.0f || y0 < 0.0f || sx <= 0.0f || sy <= 0.0f ||
        x0 + (f32) width * sx > (f32) MELEE_VITA_DISPLAY_WIDTH ||
        y0 + (f32) height * sy > (f32) MELEE_VITA_DISPLAY_HEIGHT ||
        !gxr_available()) {
        melee_vita_gxm_require_full_resolution(
            MELEE_VITA_NATIVE_REASON_UNSUPPORTED_COPY);
    } else {
        static const u16 quad_indices[6] = { 0, 1, 2, 2, 3, 0 };
        const f32 u0 = x0 / 960.0f;
        const f32 v0 = y0 / 544.0f;
        const f32 u1 = (x0 + (f32) width * sx) / 960.0f;
        const f32 v1 = (y0 + (f32) height * sy) / 544.0f;
        c->vertices = gxr_alloc_vertices(4);
        c->indices = gxr_alloc_indices(6);
        if (c->vertices != NULL && c->indices != NULL) {
            memset(c->vertices, 0, 4u * sizeof(*c->vertices));
            c->vertices[0].position[0] = -1.0f;
            c->vertices[0].position[1] = 1.0f;
            c->vertices[1].position[0] = 1.0f;
            c->vertices[1].position[1] = 1.0f;
            c->vertices[2].position[0] = 1.0f;
            c->vertices[2].position[1] = -1.0f;
            c->vertices[3].position[0] = -1.0f;
            c->vertices[3].position[1] = -1.0f;
            for (u32 i = 0; i < 4u; ++i) {
                c->vertices[i].position[3] = 1.0f;
                c->vertices[i].color[0][0] = c->vertices[i].color[0][1] =
                    c->vertices[i].color[0][2] = c->vertices[i].color[0][3] =
                    1.0f;
                c->vertices[i].color[1][0] = c->vertices[i].color[1][1] =
                    c->vertices[i].color[1][2] = c->vertices[i].color[1][3] =
                    1.0f;
            }
            c->vertices[0].tex[0][0] = u0;
            c->vertices[0].tex[0][1] = v0;
            c->vertices[1].tex[0][0] = u1;
            c->vertices[1].tex[0][1] = v0;
            c->vertices[2].tex[0][0] = u1;
            c->vertices[2].tex[0][1] = v1;
            c->vertices[3].tex[0][0] = u0;
            c->vertices[3].tex[0][1] = v1;
            memcpy(c->indices, quad_indices, sizeof(quad_indices));
        } else {
            melee_vita_gxm_require_full_resolution(
                MELEE_VITA_NATIVE_REASON_UNSUPPORTED_COPY);
        }
    }
}

void melee_vita_gxm_queue_copy_clear(f32 x, f32 y, f32 width, f32 height)
{
    RqCopyClear* clear = melee_vita_rq_push(exec_copy_clear,
                                            sizeof(RqCopyClear));
    if (clear == NULL) {
        melee_vita_gxm_require_full_resolution(
            MELEE_VITA_NATIVE_REASON_UNSUPPORTED_COPY);
        return;
    }
    clear->x = x;
    clear->y = y;
    clear->width = width;
    clear->height = height;
}

/* ---- legacy 2D fallback draws (VitaGXM built-in shaders) ---- */

typedef struct RqLegacy {
    MeleeVitaRenderState state;
    u8 has_state;
    SceGxmPrimitiveType primitive;
    MeleeVitaTexture* texture;
    u32 tint;
    const MeleeVgxm2DVertex* vertices;
    u32 count;
} RqLegacy;

static int apply_render_state(const MeleeVitaRenderState* state)
{
    SceGxmContext* context = melee_vgxm_get_context();
    SceGxmDepthFunc function = SCE_GXM_DEPTH_FUNC_ALWAYS;
    SceGxmDepthWriteMode write = SCE_GXM_DEPTH_WRITE_DISABLED;
    u32 line_width = 1;
    u32 point_size = 1;
    int blend_mode = MELEE_VGXM_BLEND_ALPHA;
    if (state != NULL) {
#ifdef MELEE_VITA_GX_LEGACY_DEPTH /* legacy path: depth kept off, see gx_render.c */
        if (state->depth_compare) function = depth_function(state->depth_function);
#endif
        if (state->depth_write) write = SCE_GXM_DEPTH_WRITE_ENABLED;
        line_width = state->line_width != 0 ? state->line_width : 1;
        point_size = state->point_size != 0 ? state->point_size : 1;
        blend_mode = state->additive_blend != 0
            ? MELEE_VGXM_BLEND_ADDITIVE : MELEE_VGXM_BLEND_ALPHA;
    }
    sceGxmSetCullMode(context, SCE_GXM_CULL_NONE);
    sceGxmSetFrontDepthFunc(context, function);
    sceGxmSetBackDepthFunc(context, function);
    sceGxmSetFrontDepthWriteEnable(context, write);
    sceGxmSetBackDepthWriteEnable(context, write);
    if (point_size > line_width) line_width = point_size;
    sceGxmSetFrontPointLineWidth(context, line_width);
    sceGxmSetBackPointLineWidth(context, line_width);
    return blend_mode;
}

static void exec_legacy(const void* payload)
{
    const RqLegacy* d = payload;
    int blend_mode;
    ++g_melee_vita_gxm_state_epoch;
    blend_mode = apply_render_state(d->has_state ? &d->state : NULL);
    melee_vgxm_draw_legacy_array(
        d->texture != NULL ? &d->texture->gxm_tex : NULL,
        (u32) d->primitive, d->vertices, d->count,
        MELEE_VITA_DISPLAY_WIDTH, MELEE_VITA_DISPLAY_HEIGHT, blend_mode);
}

static RqLegacy* push_legacy(SceGxmPrimitiveType primitive, u32 count,
                             const MeleeVitaRenderState* state)
{
    RqLegacy* d = melee_vita_rq_push(exec_legacy, sizeof(RqLegacy));
    if (d == NULL) return NULL;
    memset(d, 0, sizeof(*d));
    d->primitive = primitive;
    d->count = count;
    if (state != NULL) { d->state = *state; d->has_state = 1; }
    return d;
}

static void draw_colored(const MeleeVitaScreenVertex* vertices, u32 count,
                         SceGxmPrimitiveType primitive,
                         const MeleeVitaRenderState* state)
{
    MeleeVgxm2DVertex* output;
    RqLegacy* d;
    u32 i;
    if (!s_initialized || vertices == NULL || count == 0) return;
    output = melee_vita_rq_alloc_gpu(count * sizeof(*output), 16);
    if (output == NULL) return;
    for (i = 0; i < count; ++i) {
        output[i].x = vertices[i].x;
        output[i].y = vertices[i].y;
        output[i].u = 0.0f;
        output[i].v = 0.0f;
        output[i].abgr = vertices[i].color;
    }
    d = push_legacy(primitive, count, state);
    if (d != NULL) d->vertices = output;
}

void melee_vita_gxm_draw_triangles(const MeleeVitaScreenVertex* vertices,
                                   u32 count,
                                   const MeleeVitaTextureSource* source,
                                   u32 tint,
                                   const MeleeVitaRenderState* state)
{
    MeleeVitaTexture* texture;
    u32 i;
    if (!s_initialized || vertices == NULL || count < 3) return;
    if (source != NULL && source->chroma_u != NULL)
        melee_vita_gxm_require_full_resolution(
            MELEE_VITA_NATIVE_REASON_THP);
    texture = get_texture(source);
    if (texture != NULL) {
        MeleeVgxm2DVertex* output = melee_vita_rq_alloc_gpu(count * sizeof(*output), 16);
        RqLegacy* d;
        if (output == NULL) return;
        for (i = 0; i < count; ++i) {
            output[i].x = vertices[i].x;
            output[i].y = vertices[i].y;
            output[i].u = vertices[i].u;
            output[i].v = vertices[i].v;
            output[i].abgr = tint;
        }
        d = push_legacy(SCE_GXM_PRIMITIVE_TRIANGLES, count, state);
        if (d != NULL) { d->vertices = output; d->texture = texture; d->tint = tint; }
        return;
    }
    draw_colored(vertices, count, SCE_GXM_PRIMITIVE_TRIANGLES, state);
}

void melee_vita_gxm_draw_lines(const MeleeVitaScreenVertex* vertices,
                               u32 count,
                               const MeleeVitaRenderState* state)
{
    draw_colored(vertices, count, SCE_GXM_PRIMITIVE_LINES, state);
}

void melee_vita_gxm_draw_points(const MeleeVitaScreenVertex* vertices,
                                u32 count,
                                const MeleeVitaRenderState* state)
{
    draw_colored(vertices, count, SCE_GXM_PRIMITIVE_POINTS, state);
}

typedef struct RqOverlay {
    MeleeVitaTexture* texture;
    u32 width;
    u32 height;
    bool fill_width;
} RqOverlay;

static void exec_overlay(const void* payload)
{
    const RqOverlay* overlay = payload;
    const f32 width = overlay->fill_width
        ? 960.0f : 544.0f * (73.0f / 60.0f);
    ++g_melee_vita_gxm_state_epoch;
    rt_default_depth();
    if (!overlay->fill_width || overlay->texture == NULL) {
        melee_vgxm_draw_rect(0.0f, 0.0f, 960.0f, 544.0f,
                             MELEE_VITA_DISPLAY_WIDTH,
                             MELEE_VITA_DISPLAY_HEIGHT,
                             melee_vgxm_rgba8(0, 0, 0, 255),
                             MELEE_VGXM_BLEND_OPAQUE);
    }
    if (overlay->texture != NULL) {
        melee_vgxm_draw_textured_rect(
            &overlay->texture->gxm_tex,
            (960.0f - width) * 0.5f, 0.0f, width, 544.0f,
            0.0f, 0.0f, 1.0f, 1.0f,
            MELEE_VITA_DISPLAY_WIDTH, MELEE_VITA_DISPLAY_HEIGHT,
            0xFFFFFFFFu, MELEE_VGXM_BLEND_OPAQUE);
    }
}

static void queue_overlay(MeleeVitaTexture* texture, u32 width, u32 height,
                          bool fill_width)
{
    RqOverlay* overlay;
    if (!s_initialized || width == 0u || height == 0u)
        return;
    melee_vita_gxm_require_full_resolution(MELEE_VITA_NATIVE_REASON_THP);
    overlay = melee_vita_rq_push(exec_overlay, sizeof(*overlay));
    if (overlay == NULL) return;
    overlay->texture = texture;
    overlay->width = width;
    overlay->height = height;
    overlay->fill_width = fill_width;
}

void melee_vita_gxm_queue_overlay(MeleeVitaTexture* texture,
                                  u32 width, u32 height)
{
    extern int melee_vita_widescreen_active(void);
    queue_overlay(texture, width, height,
                  melee_vita_widescreen_active() != 0);
}

void melee_vita_gxm_queue_overlay_full_width(MeleeVitaTexture* texture,
                                             u32 width, u32 height)
{
    queue_overlay(texture, width, height, true);
}

/* ---- present ---- */

typedef struct RqPresent {
    f32 bar;
    f32 fps;
    f32 frame_ms;
    u8 fps_mode;
    MeleeVitaOptionsUiSnapshot ui;
} RqPresent;

static void exec_present_impl(const void* payload);
static void exec_present(const void* payload)
{
    const u64 profile_start = sceKernelGetProcessTimeWide();
    exec_present_impl(payload);
    melee_vita_profiler_record_duration(
        26u, sceKernelGetProcessTimeWide() - profile_start);
}

static void exec_present_impl(const void* payload)
{
    const RqPresent* p = payload;
    const u32 black = melee_vgxm_rgba8(0, 0, 0, 255);
    if (s_rendering_internal && s_active_internal_target != NULL) {
        MeleeVitaTexture* presented_target = s_active_internal_target;
        {
            const u64 end_start = sceKernelGetProcessTimeWide();
            melee_vgxm_end_target_scene();
            melee_vita_profiler_record_duration(
                31u, sceKernelGetProcessTimeWide() - end_start);
        }
        s_rendering_internal = false;
        s_active_internal_target = NULL;
        s_active_resolution_option = MELEE_VITA_RESOLUTION_NATIVE;
        s_render_width = MELEE_VITA_DISPLAY_WIDTH;
        s_render_height = MELEE_VITA_DISPLAY_HEIGHT;
        melee_vgxm_begin_display_scene();
        ++g_melee_vita_gxm_state_epoch;
        sceGxmSetCullMode(melee_vgxm_get_context(), SCE_GXM_CULL_NONE);
        rt_set_viewport(
            MELEE_VITA_DISPLAY_WIDTH, MELEE_VITA_DISPLAY_HEIGHT, false);
        rt_default_depth();
        /* Opaque fullscreen upscale directly over the backbuffer (no wasted
         * fullscreen black clear quad underneath). */
        melee_vgxm_draw_textured_rect(
            &presented_target->gxm_tex,
            0.0f, 0.0f,
            (f32) MELEE_VITA_DISPLAY_WIDTH, (f32) MELEE_VITA_DISPLAY_HEIGHT,
            0.0f, 0.0f, 1.0f, 1.0f,
            MELEE_VITA_DISPLAY_WIDTH, MELEE_VITA_DISPLAY_HEIGHT,
            0xFFFFFFFFu, MELEE_VGXM_BLEND_OPAQUE);
        if (p->bar > 0.0f) {
            melee_vgxm_draw_rect(
                0.0f, 0.0f, p->bar + 1.0f, 544.0f,
                MELEE_VITA_DISPLAY_WIDTH, MELEE_VITA_DISPLAY_HEIGHT,
                black, MELEE_VGXM_BLEND_OPAQUE);
            melee_vgxm_draw_rect(
                960.0f - p->bar - 1.0f, 0.0f, p->bar + 1.0f, 544.0f,
                MELEE_VITA_DISPLAY_WIDTH, MELEE_VITA_DISPLAY_HEIGHT,
                black, MELEE_VGXM_BLEND_OPAQUE);
        }
        if (p->ui.active) {
            melee_vita_ui_render_options(&p->ui);
        }
        if (p->fps_mode != 0u) {
            melee_vita_ui_render_fps(p->fps, p->frame_ms, p->fps_mode);
        }
        melee_vgxm_end_display_scene();
    } else {
        if (p->bar > 0.0f || p->ui.active || p->fps_mode != 0u) {
            ++g_melee_vita_gxm_state_epoch;
            sceGxmSetCullMode(melee_vgxm_get_context(), SCE_GXM_CULL_NONE);
            rt_set_viewport(
                MELEE_VITA_DISPLAY_WIDTH, MELEE_VITA_DISPLAY_HEIGHT, false);
            rt_default_depth();
        }
        if (p->bar > 0.0f) {
            melee_vgxm_draw_rect(
                0.0f, 0.0f, p->bar + 1.0f, 544.0f,
                MELEE_VITA_DISPLAY_WIDTH, MELEE_VITA_DISPLAY_HEIGHT,
                black, MELEE_VGXM_BLEND_OPAQUE);
            melee_vgxm_draw_rect(
                960.0f - p->bar - 1.0f, 0.0f, p->bar + 1.0f, 544.0f,
                MELEE_VITA_DISPLAY_WIDTH, MELEE_VITA_DISPLAY_HEIGHT,
                black, MELEE_VGXM_BLEND_OPAQUE);
        }
        if (p->ui.active) {
            melee_vita_ui_render_options(&p->ui);
        }
        if (p->fps_mode != 0u) {
            melee_vita_ui_render_fps(p->fps, p->frame_ms, p->fps_mode);
        }
        {
            const u64 end_start = sceKernelGetProcessTimeWide();
            melee_vgxm_end_display_scene();
            melee_vita_profiler_record_duration(
                31u, sceKernelGetProcessTimeWide() - end_start);
        }
    }
#ifdef MELEE_VITA_UPDATER
    {
        extern void melee_vita_updater_render_dialog(void);
        melee_vita_updater_render_dialog();
    }
#endif
#if defined(MELEE_VITA_PROFILER) && defined(MELEE_VITA_PROFILE_GPU_FINISH)
    {
        /* Diagnostic only: serializes CPU and GPU to measure how long the
         * GPU still needs for the frame after it has been submitted. */
        const u64 finish_start = sceKernelGetProcessTimeWide();
        sceGxmFinish(melee_vgxm_get_context());
        melee_vita_profiler_record_duration(
            32u, sceKernelGetProcessTimeWide() - finish_start);
    }
#endif
    {
        const u64 swap_start = sceKernelGetProcessTimeWide();
        melee_vgxm_end_frame();
        s_rt_frame_open = 0;
        melee_vita_profiler_record_duration(
            33u, sceKernelGetProcessTimeWide() - swap_start);
    }
}

void melee_vita_gxm_present(u32 clear_color)
{
    extern int melee_vita_widescreen_active(void);
    static u32 native_copy_frames, native_readback_frames;
    static u32 native_shadow_frames, native_thp_frames;
    static u32 native_unsupported_copy_frames;
    static u32 native_debug_ui_frames;
    static u32 scaled_copy_frames, scaled_shadow_frames;
    RqFrame* recorded;
    RqPresent* p;
    u32 native_reasons;
    if (!s_initialized) return;
    /* Every queued draw must be in this frame before it is handed over. */
    gxs_drain();
    recorded = &s_frames[s_record];
    p = melee_vita_rq_push_direct(exec_present, sizeof(RqPresent));
    if (p != NULL) {
        static u64 s_fps_last_us;
        static f32 s_fps_smooth = 60.0f;
        static f32 s_ms_smooth = 16.67f;
        const u64 now_us = sceKernelGetProcessTimeWide();
        if (s_fps_last_us != 0u && now_us > s_fps_last_us) {
            const f32 dt_ms = (f32) (now_us - s_fps_last_us) * 0.001f;
            if (dt_ms > 0.5f && dt_ms < 500.0f) {
                s_ms_smooth = s_ms_smooth * 0.90f + dt_ms * 0.10f;
                s_fps_smooth = s_ms_smooth > 0.01f ? (1000.0f / s_ms_smooth) : 60.0f;
            }
        }
        s_fps_last_us = now_us;

        memset(p, 0, sizeof(*p));
        p->bar = melee_vita_widescreen_active()
            ? 0.0f
            : (960.0f - 544.0f * (73.0f / 60.0f)) * 0.5f;
        p->fps = s_fps_smooth;
        p->frame_ms = s_ms_smooth;
        p->fps_mode = (u8) melee_vita_options_fps_overlay();
        melee_vita_ui_copy_options_snapshot(&p->ui);
    }
    native_reasons = effective_native_reasons(recorded->native_reasons);
    if (native_reasons & MELEE_VITA_NATIVE_REASON_COPY)
        ++native_copy_frames;
    else if (recorded->native_reasons & MELEE_VITA_NATIVE_REASON_COPY)
        ++scaled_copy_frames;
    if (native_reasons & MELEE_VITA_NATIVE_REASON_READBACK)
        ++native_readback_frames;
    if (native_reasons & MELEE_VITA_NATIVE_REASON_SHADOW)
        ++native_shadow_frames;
    else if (recorded->native_reasons & MELEE_VITA_NATIVE_REASON_SHADOW)
        ++scaled_shadow_frames;
    if (native_reasons & MELEE_VITA_NATIVE_REASON_THP)
        ++native_thp_frames;
    if (native_reasons & MELEE_VITA_NATIVE_REASON_UNSUPPORTED_COPY)
        ++native_unsupported_copy_frames;
    if (native_reasons & MELEE_VITA_NATIVE_REASON_DEBUG_UI)
        ++native_debug_ui_frames;
    {
        /* Hand the recorded frame to the render thread once it has finished
         * the previous one; this wait is the only game/render sync point. */
        const u64 t0 = sceKernelGetProcessTimeWide();
        sceKernelWaitSema(s_rq_done, 1, NULL);
        melee_vita_prof_add(VPZ_SWAP, sceKernelGetProcessTimeWide() - t0);
    }
    s_exec_frame = &s_frames[s_record];
    sceKernelSignalSema(s_rq_work, 1);
    s_record ^= 1u;
    s_frames[s_record].size = 0;
    s_frames[s_record].gpu_used = 0;
    s_frames[s_record].clear_color = s_next_clear_color;
    s_frames[s_record].native_reasons = 0u;
    s_next_clear_color = clear_color;

    ++s_frame_counter;
    {
        extern u32 g_melee_vita_texture_memo_epoch;
        ++g_melee_vita_texture_memo_epoch;
    }
    collect_graveyard();
    if ((s_frame_counter % 60u) == 0u) {
        /* Evict textures that have not been sampled for a few seconds. */
        VitaTextureCacheEntry** link = &s_textures;
        u32 count = 0;
        while (*link != NULL) {
            VitaTextureCacheEntry* entry = *link;
            if (s_frame_counter - entry->last_used_frame > 180u) {
                *link = entry->next;
                texture_hash_remove(entry);
                retire_texture(entry->texture);
                free(entry);
                continue;
            }
            ++count;
            link = &entry->next;
        }
        if ((s_frame_counter % 300u) == 0u) {
            melee_vita_log_info("[GXR] textures live=%u uploads=%u failures=%u",
                                count, s_texture_uploads, s_texture_failures);
            if (resolution_scaling_enabled())
                melee_vita_log_info(
                    "[GXM] menu-option=%d gameplay-option=%d "
                    "native-fallback frames "
                    "copy=%u readback=%u shadow=%u thp=%u unsupported-copy=%u "
                    "debug-ui=%u "
                    "scaled-copy=%u scaled-shadow=%u",
                    s_menu_resolution_option,
                    s_gameplay_resolution_option,
                    native_copy_frames, native_readback_frames,
                    native_shadow_frames, native_thp_frames,
                    native_unsupported_copy_frames, native_debug_ui_frames,
                    scaled_copy_frames,
                    scaled_shadow_frames);
            s_texture_uploads = 0;
            s_texture_failures = 0;
            native_copy_frames = native_readback_frames = 0u;
            native_shadow_frames = native_thp_frames = 0u;
            native_unsupported_copy_frames = 0u;
            native_debug_ui_frames = 0u;
            scaled_copy_frames = scaled_shadow_frames = 0u;
        }
    }
    s_texture_invalidation_pending = 0;
}
