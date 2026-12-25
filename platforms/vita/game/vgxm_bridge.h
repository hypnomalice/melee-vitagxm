/* SPDX-License-Identifier: GPL-3.0-or-later */
/* VitaGXM bridge for Super Smash Bros. Melee on PS Vita.
 *
 * Isolates all VitaGXM header calls in a -fshort-enums compilation unit so
 * libVitaGXM.a (standard VitaSDK ABI) links cleanly with Melee's
 * -fno-short-enums game and platform code. Replaces libvita2d and the
 * --wrap=sceGxm* linker hacks completely. */
#ifndef MELEE_VITA_VGXM_BRIDGE_H
#define MELEE_VITA_VGXM_BRIDGE_H

#include <psp2/gxm.h>
#include <stdbool.h>
#include <stdint.h>

#define MELEE_VGXM_BLEND_OPAQUE   0
#define MELEE_VGXM_BLEND_ALPHA    1
#define MELEE_VGXM_BLEND_ADDITIVE 2

typedef struct MeleeVgxm2DVertex {
    float x;
    float y;
    float u;
    float v;
    uint32_t abgr;
} MeleeVgxm2DVertex;

typedef struct MeleeVitaTexture {
    SceGxmTexture gxm_tex;
    SceGxmRenderTarget* gxm_rtgt;
    SceGxmColorSurface gxm_sfc;
    SceGxmDepthStencilSurface gxm_depth_sfc;
    SceGxmSyncObject* sync;
    void* color_buf;  /* owned VgxmBuffer* */
    void* depth_buf;  /* owned VgxmBuffer* */
    void* data;
    void* depth_data;
    uint32_t width;
    uint32_t height;
    uint32_t stride;  /* bytes per row */
    uint32_t has_depth;
} MeleeVitaTexture;

static inline uint32_t melee_vgxm_rgba8(uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
    return (uint32_t) r | ((uint32_t) g << 8) |
           ((uint32_t) b << 16) | ((uint32_t) a << 24);
}

static inline void* melee_vgxm_texture_data(const MeleeVitaTexture* tex)
{
    return tex != NULL ? tex->data : NULL;
}

static inline uint32_t melee_vgxm_texture_width(const MeleeVitaTexture* tex)
{
    return tex != NULL ? tex->width : 0u;
}

static inline uint32_t melee_vgxm_texture_height(const MeleeVitaTexture* tex)
{
    return tex != NULL ? tex->height : 0u;
}

static inline uint32_t melee_vgxm_texture_stride(const MeleeVitaTexture* tex)
{
    return tex != NULL ? tex->stride : 0u;
}

int melee_vgxm_init(void);
void melee_vgxm_shutdown(void);
void melee_vgxm_wait_idle(void);
SceGxmContext* melee_vgxm_get_context(void);
SceGxmShaderPatcher* melee_vgxm_get_patcher(void);

/* Render-thread frame & scene management. */
void melee_vgxm_begin_frame(void);
void melee_vgxm_end_frame(void);
int melee_vgxm_begin_display_scene(void);
void melee_vgxm_end_display_scene(void);
int melee_vgxm_begin_target_scene(MeleeVitaTexture* target,
                                  int preserve_depth,
                                  int resume_scene,
                                  void** out_color_data,
                                  uint32_t* out_color_stride_px,
                                  void** out_depth_data);
void melee_vgxm_end_target_scene(void);

/* Thread-safe texture and offscreen render target management. */
MeleeVitaTexture* melee_vgxm_texture_create(uint32_t width, uint32_t height);
MeleeVitaTexture* melee_vgxm_texture_create_ex(uint32_t width, uint32_t height,
                                               uint32_t layout, int swizzled,
                                               uint32_t mip_count);
MeleeVitaTexture* melee_vgxm_target_create(uint32_t width, uint32_t height,
                                           uint32_t scenes_per_frame,
                                           int with_depth);
void melee_vgxm_texture_destroy(MeleeVitaTexture* tex);
void melee_vgxm_texture_set_filters(MeleeVitaTexture* tex,
                                    int linear_min, int linear_mag);
int melee_vgxm_texture_set_wrap(MeleeVitaTexture* tex,
                                uint32_t wrap_u, uint32_t wrap_v);

/* Built-in pure-MIT 2D drawing helpers (powered by VitaGXM's embedded shaders). */
void melee_vgxm_draw_rect(float x, float y, float w, float h,
                          uint32_t pass_w, uint32_t pass_h,
                          uint32_t abgr, int blend_mode);
void melee_vgxm_draw_textured_rect(const SceGxmTexture* tex,
                                   float x, float y, float w, float h,
                                   float u0, float v0, float u1, float v1,
                                   uint32_t pass_w, uint32_t pass_h,
                                   uint32_t abgr, int blend_mode);
void melee_vgxm_draw_legacy_array(const SceGxmTexture* tex,
                                  uint32_t gxm_prim,
                                  const MeleeVgxm2DVertex* verts,
                                  uint32_t count,
                                  uint32_t pass_w, uint32_t pass_h,
                                  int blend_mode);
/* Copies CPU-resident triangle vertices into VitaGXM's GPU-mapped transient
 * ring before issuing sceGxmDraw (safe for stack/CPU buffers). */
void melee_vgxm_draw_2d_triangles(const SceGxmTexture* tex,
                                  const MeleeVgxm2DVertex* verts,
                                  uint32_t count,
                                  uint32_t pass_w, uint32_t pass_h,
                                  int blend_mode);

typedef struct MeleeVgxmUniform {
    const SceGxmProgramParameter* param;
    uint32_t offset_bytes;
    uint32_t max_floats;
    uint8_t fast_f32;
} MeleeVgxmUniform;

MeleeVgxmUniform melee_vgxm_resolve_uniform(const SceGxmProgram* program,
                                            const char* name);

#endif /* MELEE_VITA_VGXM_BRIDGE_H */
