/* SPDX-License-Identifier: GPL-3.0-or-later */
/* VitaGXM bridge compiled with -fshort-enums to match libVitaGXM.a & VitaSDK. */
#include "vgxm_bridge.h"
#include "texture_compact.h"
#include "../vita_log.h"

#include <vitagxm/vitagxm.h>
#include <vitagxm/vitagxm_2d.h>

#include <psp2/kernel/threadmgr.h>

#include <stdlib.h>
#include <string.h>

#define VGXM_BRIDGE_MAX_SEQ_INDICES 16384u

static SceKernelLwMutexWork s_pool_mutex;
static bool s_pool_mutex_init;
static bool s_bridge_ready;

static SceGxmShaderPatcherId s_2d_vs_id;
static SceGxmShaderPatcherId s_2d_fs_id;
static SceGxmVertexProgram* s_2d_vprog;
static SceGxmFragmentProgram* s_2d_fprog_opaque;
static SceGxmFragmentProgram* s_2d_fprog_alpha;
static SceGxmFragmentProgram* s_2d_fprog_add;
static const SceGxmProgramParameter* s_2d_u_inv_size;
static uint32_t s_2d_u_inv_size_off;
static bool s_2d_u_inv_size_fast;

static VgxmBuffer* s_white_buf;
static SceGxmTexture s_white_tex;
static VgxmBuffer* s_quad_ibo;
static VgxmBuffer* s_seq_ibo;

static inline uint32_t align_up_u32(uint32_t v, uint32_t a)
{
    return (v + (a - 1u)) & ~(a - 1u);
}

static inline void pool_lock(void)
{
    if (s_pool_mutex_init)
        sceKernelLockLwMutex(&s_pool_mutex, 1, NULL);
}

static inline void pool_unlock(void)
{
    if (s_pool_mutex_init)
        sceKernelUnlockLwMutex(&s_pool_mutex, 1);
}

static VgxmBuffer* alloc_gpu_buf(size_t size, size_t align, bool prefer_cdram)
{
    VgxmBufferDesc bd;
    VgxmBuffer* buf = NULL;

    memset(&bd, 0, sizeof(bd));
    bd.size = size;
    bd.align = align;
    bd.domain = prefer_cdram ? VGXM_MEM_CDRAM : VGXM_MEM_LPDDR;

    pool_lock();
    buf = vgxm_buffer_create(&bd);
    if (buf == NULL) {
        bd.domain = prefer_cdram ? VGXM_MEM_LPDDR : VGXM_MEM_CDRAM;
        buf = vgxm_buffer_create(&bd);
    }
    pool_unlock();
    return buf;
}

static void free_gpu_buf(VgxmBuffer* buf)
{
    if (buf == NULL)
        return;
    pool_lock();
    vgxm_buffer_destroy(buf);
    pool_unlock();
}

static void vgxm_error_log(VgxmResult code, const char* where,
                           const char* message)
{
    static uint32_t logged;
    if (logged++ < 32u) {
        melee_vita_log_info("[VitaGXM] err=%d at %s: %s",
                            (int) code,
                            where != NULL ? where : "?",
                            message != NULL ? message : "");
    }
}

static int init_builtin_2d_pipelines(void)
{
    const void* vs_gxp = NULL;
    const void* fs_gxp = NULL;
    size_t vs_sz = 0u;
    size_t fs_sz = 0u;
    SceGxmShaderPatcher* patcher = vgxm_raw_patcher();
    const SceGxmProgram* vs_prog;
    const SceGxmProgram* fs_prog;
    SceGxmVertexAttribute attrs[3];
    SceGxmVertexStream stream;
    SceGxmBlendInfo blend_alpha;
    SceGxmBlendInfo blend_add;
    const SceGxmProgramParameter* p_pos;
    const SceGxmProgramParameter* p_uv;
    const SceGxmProgramParameter* p_col;

    if (patcher == NULL)
        return -1;

    vgxm_builtin_2d_shaders(&vs_gxp, &vs_sz, &fs_gxp, &fs_sz);
    vs_prog = (const SceGxmProgram*) vs_gxp;
    fs_prog = (const SceGxmProgram*) fs_gxp;
    if (vs_prog == NULL || fs_prog == NULL)
        return -1;

    if (sceGxmShaderPatcherRegisterProgram(patcher, vs_prog, &s_2d_vs_id) < 0 ||
        sceGxmShaderPatcherRegisterProgram(patcher, fs_prog, &s_2d_fs_id) < 0)
        return -1;

    p_pos = sceGxmProgramFindParameterByName(vs_prog, "a_pos");
    p_uv  = sceGxmProgramFindParameterByName(vs_prog, "a_uv");
    p_col = sceGxmProgramFindParameterByName(vs_prog, "a_col");
    if (p_pos == NULL || p_uv == NULL || p_col == NULL)
        return -1;

    attrs[0].streamIndex = 0;
    attrs[0].offset = 0;
    attrs[0].format = SCE_GXM_ATTRIBUTE_FORMAT_F32;
    attrs[0].componentCount = 2;
    attrs[0].regIndex = (uint16_t) sceGxmProgramParameterGetResourceIndex(p_pos);

    attrs[1].streamIndex = 0;
    attrs[1].offset = 8;
    attrs[1].format = SCE_GXM_ATTRIBUTE_FORMAT_F32;
    attrs[1].componentCount = 2;
    attrs[1].regIndex = (uint16_t) sceGxmProgramParameterGetResourceIndex(p_uv);

    attrs[2].streamIndex = 0;
    attrs[2].offset = 16;
    attrs[2].format = SCE_GXM_ATTRIBUTE_FORMAT_U8N;
    attrs[2].componentCount = 4;
    attrs[2].regIndex = (uint16_t) sceGxmProgramParameterGetResourceIndex(p_col);

    stream.stride = sizeof(MeleeVgxm2DVertex);
    stream.indexSource = SCE_GXM_INDEX_SOURCE_INDEX_16BIT;

    if (sceGxmShaderPatcherCreateVertexProgram(
            patcher, s_2d_vs_id, attrs, 3, &stream, 1, &s_2d_vprog) < 0)
        return -1;

    if (sceGxmShaderPatcherCreateFragmentProgram(
            patcher, s_2d_fs_id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
            SCE_GXM_MULTISAMPLE_NONE, NULL, vs_prog, &s_2d_fprog_opaque) < 0)
        return -1;

    memset(&blend_alpha, 0, sizeof(blend_alpha));
    blend_alpha.colorMask = SCE_GXM_COLOR_MASK_ALL;
    blend_alpha.colorFunc = SCE_GXM_BLEND_FUNC_ADD;
    blend_alpha.alphaFunc = SCE_GXM_BLEND_FUNC_ADD;
    blend_alpha.colorSrc = SCE_GXM_BLEND_FACTOR_SRC_ALPHA;
    blend_alpha.colorDst = SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend_alpha.alphaSrc = SCE_GXM_BLEND_FACTOR_ONE;
    blend_alpha.alphaDst = SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;

    if (sceGxmShaderPatcherCreateFragmentProgram(
            patcher, s_2d_fs_id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
            SCE_GXM_MULTISAMPLE_NONE, &blend_alpha, vs_prog,
            &s_2d_fprog_alpha) < 0)
        return -1;

    memset(&blend_add, 0, sizeof(blend_add));
    blend_add.colorMask = SCE_GXM_COLOR_MASK_ALL;
    blend_add.colorFunc = SCE_GXM_BLEND_FUNC_ADD;
    blend_add.alphaFunc = SCE_GXM_BLEND_FUNC_ADD;
    blend_add.colorSrc = SCE_GXM_BLEND_FACTOR_SRC_ALPHA;
    blend_add.colorDst = SCE_GXM_BLEND_FACTOR_ONE;
    blend_add.alphaSrc = SCE_GXM_BLEND_FACTOR_ZERO;
    blend_add.alphaDst = SCE_GXM_BLEND_FACTOR_ONE;

    if (sceGxmShaderPatcherCreateFragmentProgram(
            patcher, s_2d_fs_id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
            SCE_GXM_MULTISAMPLE_NONE, &blend_add, vs_prog,
            &s_2d_fprog_add) < 0)
        return -1;

    s_2d_u_inv_size = sceGxmProgramFindParameterByName(vs_prog, "u_inv_size");
    s_2d_u_inv_size_fast = false;
    if (s_2d_u_inv_size != NULL &&
        sceGxmProgramParameterGetCategory(s_2d_u_inv_size) ==
            SCE_GXM_PARAMETER_CATEGORY_UNIFORM &&
        sceGxmProgramParameterGetType(s_2d_u_inv_size) ==
            SCE_GXM_PARAMETER_TYPE_F32) {
        s_2d_u_inv_size_off =
            sceGxmProgramParameterGetResourceIndex(s_2d_u_inv_size) * 4u;
        s_2d_u_inv_size_fast = true;
    }

    /* 8x8 solid white texture in CDRAM */
    s_white_buf = alloc_gpu_buf(8u * 8u * 4u, 64u, true);
    if (s_white_buf == NULL)
        return -1;
    memset(vgxm_buffer_ptr(s_white_buf), 0xFF, 8u * 8u * 4u);
    sceGxmTextureInitLinear(&s_white_tex, vgxm_buffer_ptr(s_white_buf),
                            SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR,
                            8u, 8u, 0u);
    sceGxmTextureSetMinFilter(&s_white_tex, SCE_GXM_TEXTURE_FILTER_POINT);
    sceGxmTextureSetMagFilter(&s_white_tex, SCE_GXM_TEXTURE_FILTER_POINT);

    /* Static quad IBO (2 triangles) + sequential IBO for legacy draws */
    {
        static const uint16_t quad_idx[6] = { 0, 1, 2, 0, 2, 3 };
        s_quad_ibo = alloc_gpu_buf(sizeof(quad_idx), 16u, true);
        if (s_quad_ibo == NULL)
            return -1;
        memcpy(vgxm_buffer_ptr(s_quad_ibo), quad_idx, sizeof(quad_idx));
    }
    s_seq_ibo = alloc_gpu_buf(
        VGXM_BRIDGE_MAX_SEQ_INDICES * sizeof(uint16_t), 16u, false);
    if (s_seq_ibo == NULL)
        return -1;
    {
        uint16_t* dst = (uint16_t*) vgxm_buffer_ptr(s_seq_ibo);
        for (uint32_t i = 0; i < VGXM_BRIDGE_MAX_SEQ_INDICES; ++i)
            dst[i] = (uint16_t) i;
    }

    return 0;
}

int melee_vgxm_init(void)
{
    VgxmDesc desc;
    VgxmResult res;

    if (s_bridge_ready)
        return 0;

    if (!s_pool_mutex_init) {
        if (sceKernelCreateLwMutex(&s_pool_mutex, "melee_vgxm_pool",
                                   SCE_KERNEL_MUTEX_ATTR_RECURSIVE,
                                   0, NULL) < 0)
            return -1;
        s_pool_mutex_init = true;
    }

    vgxm_set_error_callback(vgxm_error_log);
    vgxm_desc_defaults(&desc);
    /* Tuned for Melee's memory budget (GameCube heaps + 2x16 MiB RQ arenas):
     *   - 8 scenes/frame natively on the swapchain (no --wrap hack needed)
     *   - vsync=false (vi.c owns single-point vblank pacing)
     *   - 32 MiB CDRAM + 16 MiB LPDDR O(1) pools for textures & FBOs
     *   - 512 KiB x 3 transient ring (2D clears/overlays/legacy only)
     *   - lean patcher (gxr creates its own dedicated large patcher) */
    desc.param_buffer_bytes = 16u * 1024u * 1024u;
    desc.vdm_ring_bytes = 128u * 1024u;
    desc.vertex_ring_bytes = 2u * 1024u * 1024u;
    desc.fragment_ring_bytes = 1u * 1024u * 1024u;
    desc.fragment_usse_bytes = 256u * 1024u;
    desc.transient_bytes_per_slot = 512u * 1024u;
    desc.cdram_pool_bytes = 32u * 1024u * 1024u;
    desc.lpddr_pool_bytes = 16u * 1024u * 1024u;
    desc.patcher_buffer_bytes = 256u * 1024u;
    desc.patcher_vusse_bytes = 64u * 1024u;
    desc.patcher_fusse_bytes = 64u * 1024u;
    desc.scenes_per_frame = 8u;
    desc.vsync = false;
    desc.enable_runtime_cg = false;

    res = vgxm_init(&desc);
    if (res != VGXM_OK) {
        melee_vita_log_info("[VitaGXM] vgxm_init failed (%d)", (int) res);
        return -1;
    }

    if (init_builtin_2d_pipelines() != 0) {
        melee_vita_log_info("[VitaGXM] builtin 2D pipeline setup failed");
        vgxm_shutdown();
        return -1;
    }

    s_bridge_ready = true;
    melee_vita_log_info(
        "[VitaGXM] initialized (pure MIT, 32 MiB CDRAM + 16 MiB LPDDR pools)");
    return 0;
}

void melee_vgxm_shutdown(void)
{
    SceGxmShaderPatcher* patcher;
    if (!s_bridge_ready)
        return;

    vgxm_wait_idle();
    patcher = vgxm_raw_patcher();
    if (patcher != NULL) {
        if (s_2d_fprog_add != NULL) {
            sceGxmShaderPatcherReleaseFragmentProgram(patcher, s_2d_fprog_add);
            s_2d_fprog_add = NULL;
        }
        if (s_2d_fprog_alpha != NULL) {
            sceGxmShaderPatcherReleaseFragmentProgram(patcher, s_2d_fprog_alpha);
            s_2d_fprog_alpha = NULL;
        }
        if (s_2d_fprog_opaque != NULL) {
            sceGxmShaderPatcherReleaseFragmentProgram(patcher, s_2d_fprog_opaque);
            s_2d_fprog_opaque = NULL;
        }
        if (s_2d_vprog != NULL) {
            sceGxmShaderPatcherReleaseVertexProgram(patcher, s_2d_vprog);
            s_2d_vprog = NULL;
        }
        if (s_2d_fs_id != NULL) {
            sceGxmShaderPatcherUnregisterProgram(patcher, s_2d_fs_id);
            s_2d_fs_id = NULL;
        }
        if (s_2d_vs_id != NULL) {
            sceGxmShaderPatcherUnregisterProgram(patcher, s_2d_vs_id);
            s_2d_vs_id = NULL;
        }
    }

    free_gpu_buf(s_seq_ibo);
    s_seq_ibo = NULL;
    free_gpu_buf(s_quad_ibo);
    s_quad_ibo = NULL;
    free_gpu_buf(s_white_buf);
    s_white_buf = NULL;

    vgxm_shutdown();
    s_bridge_ready = false;

    if (s_pool_mutex_init) {
        sceKernelDeleteLwMutex(&s_pool_mutex);
        s_pool_mutex_init = false;
    }
}

void melee_vgxm_wait_idle(void)
{
    if (!s_bridge_ready)
        return;
    vgxm_wait_idle();
}

SceGxmContext* melee_vgxm_get_context(void)
{
    return s_bridge_ready ? vgxm_raw_context() : NULL;
}

SceGxmShaderPatcher* melee_vgxm_get_patcher(void)
{
    return s_bridge_ready ? vgxm_raw_patcher() : NULL;
}

void melee_vgxm_begin_frame(void)
{
    if (!s_bridge_ready)
        return;
    pool_lock();
    vgxm_begin_frame();
    pool_unlock();
}

void melee_vgxm_end_frame(void)
{
    if (!s_bridge_ready)
        return;
    pool_lock();
    vgxm_end_frame();
    pool_unlock();
}

int melee_vgxm_begin_display_scene(void)
{
    if (!s_bridge_ready)
        return -1;
    return vgxm_begin_native_pass(false) == VGXM_OK ? 0 : -1;
}

void melee_vgxm_end_display_scene(void)
{
    if (!s_bridge_ready)
        return;
    vgxm_end_pass();
}

int melee_vgxm_begin_target_scene(MeleeVitaTexture* target,
                                  int preserve_depth,
                                  int resume_scene,
                                  void** out_color_data,
                                  uint32_t* out_color_stride_px,
                                  void** out_depth_data)
{
    SceGxmContext* ctx = vgxm_raw_context();
    SceGxmDepthStencilSurface depth_copy;
    const SceGxmDepthStencilSurface* depth_ptr = NULL;
    int rc;

    if (!s_bridge_ready || ctx == NULL || target == NULL ||
        target->gxm_rtgt == NULL)
        return -1;

    if (target->has_depth) {
        depth_copy = target->gxm_depth_sfc;
        if (preserve_depth) {
            sceGxmDepthStencilSurfaceSetForceStoreMode(
                &depth_copy, SCE_GXM_DEPTH_STENCIL_FORCE_STORE_ENABLED);
            sceGxmDepthStencilSurfaceSetForceLoadMode(
                &depth_copy,
                resume_scene ? SCE_GXM_DEPTH_STENCIL_FORCE_LOAD_ENABLED
                             : SCE_GXM_DEPTH_STENCIL_FORCE_LOAD_DISABLED);
        } else {
            sceGxmDepthStencilSurfaceSetForceStoreMode(
                &depth_copy, SCE_GXM_DEPTH_STENCIL_FORCE_STORE_DISABLED);
            sceGxmDepthStencilSurfaceSetForceLoadMode(
                &depth_copy, SCE_GXM_DEPTH_STENCIL_FORCE_LOAD_DISABLED);
        }
        depth_ptr = &depth_copy;
    }

    rc = sceGxmBeginScene(ctx, 0, target->gxm_rtgt, NULL, NULL,
                          target->sync, &target->gxm_sfc, depth_ptr);
    if (rc >= 0) {
        if (out_color_data != NULL)
            *out_color_data = target->data;
        if (out_color_stride_px != NULL)
            *out_color_stride_px = target->stride / 4u;
        if (out_depth_data != NULL)
            *out_depth_data = target->depth_data;
    }
    return rc;
}

void melee_vgxm_end_target_scene(void)
{
    SceGxmContext* ctx = vgxm_raw_context();
    if (!s_bridge_ready || ctx == NULL)
        return;
    sceGxmEndScene(ctx, NULL, NULL);
}

MeleeVitaTexture* melee_vgxm_texture_create_ex(uint32_t width, uint32_t height,
                                               uint32_t layout, int swizzled,
                                               uint32_t mip_count)
{
    MeleeVitaTexture* tex;
    SceGxmTextureFormat gxm_fmt;
    uint32_t stride_bytes = 0u;
    size_t bytes;
    VgxmBuffer* buf;
    void* ptr;
    int rc;

    if (!s_bridge_ready || width == 0u || height == 0u)
        return NULL;

    switch ((MeleeVitaTexLayout) layout) {
    case MELEE_VITA_TEX_U8_RRRR: gxm_fmt = SCE_GXM_TEXTURE_FORMAT_U8_RRRR; break;
    case MELEE_VITA_TEX_A8L8:    gxm_fmt = SCE_GXM_TEXTURE_FORMAT_A8L8; break;
    case MELEE_VITA_TEX_RGB565:  gxm_fmt = SCE_GXM_TEXTURE_FORMAT_U5U6U5_RGB; break;
    case MELEE_VITA_TEX_UBC1:    gxm_fmt = SCE_GXM_TEXTURE_FORMAT_UBC1_ABGR; break;
    case MELEE_VITA_TEX_RGBA8:
    default:
        layout = (uint32_t) MELEE_VITA_TEX_RGBA8;
        gxm_fmt = SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR;
        break;
    }

    if (swizzled && !melee_vita_swizzle_supported(width, height))
        swizzled = 0;
    if (!swizzled || mip_count < 1u)
        mip_count = 1u;

    bytes = melee_vita_tex_total_bytes((MeleeVitaTexLayout) layout,
                                       width, height, swizzled != 0,
                                       mip_count, &stride_bytes);
    if (bytes == 0u)
        return NULL;

    buf = alloc_gpu_buf(bytes, 64u, true);
    if (buf == NULL)
        return NULL;

    tex = (MeleeVitaTexture*) calloc(1, sizeof(*tex));
    if (tex == NULL) {
        free_gpu_buf(buf);
        return NULL;
    }

    ptr = vgxm_buffer_ptr(buf);
    tex->color_buf = buf;
    tex->data = ptr;
    tex->width = width;
    tex->height = height;
    tex->stride = stride_bytes;

    if (swizzled) {
        const uint32_t gxm_mips = (mip_count > 1u) ? mip_count : 0u;
        rc = sceGxmTextureInitSwizzled(&tex->gxm_tex, ptr, gxm_fmt,
                                       width, height, gxm_mips);
    } else {
        rc = sceGxmTextureInitLinear(&tex->gxm_tex, ptr, gxm_fmt,
                                     width, height, 0u);
    }
    if (rc < 0) {
        free_gpu_buf(buf);
        free(tex);
        return NULL;
    }
    sceGxmTextureSetMinFilter(&tex->gxm_tex, SCE_GXM_TEXTURE_FILTER_LINEAR);
    sceGxmTextureSetMagFilter(&tex->gxm_tex, SCE_GXM_TEXTURE_FILTER_LINEAR);
    if (swizzled && mip_count > 1u) {
        sceGxmTextureSetMipFilter(&tex->gxm_tex, SCE_GXM_TEXTURE_MIP_FILTER_ENABLED);
    }
    sceGxmTextureSetUAddrMode(&tex->gxm_tex, SCE_GXM_TEXTURE_ADDR_CLAMP);
    sceGxmTextureSetVAddrMode(&tex->gxm_tex, SCE_GXM_TEXTURE_ADDR_CLAMP);
    return tex;
}

MeleeVitaTexture* melee_vgxm_texture_create(uint32_t width, uint32_t height)
{
    return melee_vgxm_texture_create_ex(width, height,
                                        (uint32_t) MELEE_VITA_TEX_RGBA8, 0, 1u);
}

MeleeVitaTexture* melee_vgxm_target_create(uint32_t width, uint32_t height,
                                           uint32_t scenes_per_frame,
                                           int with_depth)
{
    MeleeVitaTexture* tex;
    uint32_t stride_px;
    size_t color_bytes;
    VgxmBuffer* color_buf;
    SceGxmRenderTargetParams rt_params;

    if (!s_bridge_ready || width == 0u || height == 0u)
        return NULL;

    /* 64-pixel stride satisfies SGX PBE linear color surface & strided tex. */
    stride_px = align_up_u32(width, 64u);
    color_bytes = (size_t) stride_px * height * 4u;
    color_buf = alloc_gpu_buf(color_bytes, 64u, true);
    if (color_buf == NULL)
        return NULL;

    tex = (MeleeVitaTexture*) calloc(1, sizeof(*tex));
    if (tex == NULL) {
        free_gpu_buf(color_buf);
        return NULL;
    }

    tex->color_buf = color_buf;
    tex->data = vgxm_buffer_ptr(color_buf);
    tex->width = width;
    tex->height = height;
    tex->stride = stride_px * 4u;
    memset(tex->data, 0, color_bytes);

    if (sceGxmTextureInitLinearStrided(&tex->gxm_tex, tex->data,
                                       SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR,
                                       width, height, tex->stride) < 0) {
        free_gpu_buf(color_buf);
        free(tex);
        return NULL;
    }
    sceGxmTextureSetMinFilter(&tex->gxm_tex, SCE_GXM_TEXTURE_FILTER_LINEAR);
    sceGxmTextureSetMagFilter(&tex->gxm_tex, SCE_GXM_TEXTURE_FILTER_LINEAR);
    sceGxmTextureSetUAddrMode(&tex->gxm_tex, SCE_GXM_TEXTURE_ADDR_CLAMP);
    sceGxmTextureSetVAddrMode(&tex->gxm_tex, SCE_GXM_TEXTURE_ADDR_CLAMP);

    memset(&rt_params, 0, sizeof(rt_params));
    rt_params.flags = 0;
    rt_params.width = width;
    rt_params.height = height;
    rt_params.scenesPerFrame = scenes_per_frame > 0u ? scenes_per_frame : 1u;
    rt_params.multisampleMode = SCE_GXM_MULTISAMPLE_NONE;
    rt_params.multisampleLocations = 0;
    rt_params.driverMemBlock = -1;

    if (sceGxmCreateRenderTarget(&rt_params, &tex->gxm_rtgt) < 0 ||
        sceGxmColorSurfaceInit(&tex->gxm_sfc,
                               SCE_GXM_COLOR_FORMAT_A8B8G8R8,
                               SCE_GXM_COLOR_SURFACE_LINEAR,
                               SCE_GXM_COLOR_SURFACE_SCALE_NONE,
                               SCE_GXM_OUTPUT_REGISTER_SIZE_32BIT,
                               width, height, stride_px,
                               tex->data) < 0) {
        if (tex->gxm_rtgt != NULL)
            sceGxmDestroyRenderTarget(tex->gxm_rtgt);
        free_gpu_buf(color_buf);
        free(tex);
        return NULL;
    }

    if (with_depth) {
        const uint32_t dw = align_up_u32(width, SCE_GXM_TILE_SIZEX);
        const uint32_t dh = align_up_u32(height, SCE_GXM_TILE_SIZEY);
        const size_t depth_bytes = (size_t) dw * dh * 4u;
        VgxmBuffer* depth_buf = alloc_gpu_buf(depth_bytes, 64u, true);
        if (depth_buf == NULL ||
            sceGxmDepthStencilSurfaceInit(
                &tex->gxm_depth_sfc,
                SCE_GXM_DEPTH_STENCIL_FORMAT_S8D24,
                SCE_GXM_DEPTH_STENCIL_SURFACE_TILED,
                dw, vgxm_buffer_ptr(depth_buf), NULL) < 0 ||
            sceGxmSyncObjectCreate(&tex->sync) < 0) {
            if (tex->sync != NULL)
                sceGxmSyncObjectDestroy(tex->sync);
            free_gpu_buf(depth_buf);
            sceGxmDestroyRenderTarget(tex->gxm_rtgt);
            free_gpu_buf(color_buf);
            free(tex);
            return NULL;
        }
        tex->depth_buf = depth_buf;
        tex->depth_data = vgxm_buffer_ptr(depth_buf);
        tex->has_depth = 1u;
    }

    return tex;
}

void melee_vgxm_texture_destroy(MeleeVitaTexture* tex)
{
    if (tex == NULL)
        return;
    if (tex->sync != NULL) {
        sceGxmSyncObjectDestroy(tex->sync);
        tex->sync = NULL;
    }
    if (tex->gxm_rtgt != NULL) {
        sceGxmDestroyRenderTarget(tex->gxm_rtgt);
        tex->gxm_rtgt = NULL;
    }
    free_gpu_buf((VgxmBuffer*) tex->depth_buf);
    free_gpu_buf((VgxmBuffer*) tex->color_buf);
    free(tex);
}

void melee_vgxm_texture_set_filters(MeleeVitaTexture* tex,
                                    int linear_min, int linear_mag)
{
    if (tex == NULL)
        return;
    sceGxmTextureSetMinFilter(&tex->gxm_tex,
                              linear_min ? SCE_GXM_TEXTURE_FILTER_LINEAR
                                         : SCE_GXM_TEXTURE_FILTER_POINT);
    sceGxmTextureSetMagFilter(&tex->gxm_tex,
                              linear_mag ? SCE_GXM_TEXTURE_FILTER_LINEAR
                                         : SCE_GXM_TEXTURE_FILTER_POINT);
}

int melee_vgxm_texture_set_wrap(MeleeVitaTexture* tex,
                                uint32_t wrap_u, uint32_t wrap_v)
{
    SceGxmTextureAddrMode mu;
    SceGxmTextureAddrMode mv;
    int ru, rv;
    if (tex == NULL)
        return -1;
    mu = (wrap_u == 1u) ? SCE_GXM_TEXTURE_ADDR_REPEAT : SCE_GXM_TEXTURE_ADDR_CLAMP;
    mv = (wrap_v == 1u) ? SCE_GXM_TEXTURE_ADDR_REPEAT : SCE_GXM_TEXTURE_ADDR_CLAMP;
    ru = sceGxmTextureSetUAddrMode(&tex->gxm_tex, mu);
    rv = sceGxmTextureSetVAddrMode(&tex->gxm_tex, mv);
    return (ru < 0) ? ru : rv;
}

static SceGxmFragmentProgram* select_2d_fprog(int blend_mode)
{
    if (blend_mode == MELEE_VGXM_BLEND_ADDITIVE)
        return s_2d_fprog_add;
    if (blend_mode == MELEE_VGXM_BLEND_ALPHA)
        return s_2d_fprog_alpha;
    return s_2d_fprog_opaque;
}

static void bind_2d_inv_size(SceGxmContext* ctx, uint32_t pass_w, uint32_t pass_h)
{
    float inv[2];
    void* vbuf = NULL;
    inv[0] = pass_w > 0u ? 1.0f / (float) pass_w : (1.0f / 960.0f);
    inv[1] = pass_h > 0u ? 1.0f / (float) pass_h : (1.0f / 544.0f);
    if (sceGxmReserveVertexDefaultUniformBuffer(ctx, &vbuf) < 0 || vbuf == NULL)
        return;
    if (s_2d_u_inv_size_fast) {
        memcpy((uint8_t*) vbuf + s_2d_u_inv_size_off, inv, sizeof(inv));
    } else if (s_2d_u_inv_size != NULL) {
        sceGxmSetUniformDataF(vbuf, s_2d_u_inv_size, 0, 2, inv);
    }
}

void melee_vgxm_draw_textured_rect(const SceGxmTexture* tex,
                                   float x, float y, float w, float h,
                                   float u0, float v0, float u1, float v1,
                                   uint32_t pass_w, uint32_t pass_h,
                                   uint32_t abgr, int blend_mode)
{
    SceGxmContext* ctx = vgxm_raw_context();
    MeleeVgxm2DVertex* vb;

    if (!s_bridge_ready || ctx == NULL || s_2d_vprog == NULL ||
        s_quad_ibo == NULL)
        return;

    vb = (MeleeVgxm2DVertex*) vgxm_alloc_transient(
        4u * sizeof(MeleeVgxm2DVertex), 16u);
    if (vb == NULL)
        return;

    vb[0].x = x;     vb[0].y = y;     vb[0].u = u0; vb[0].v = v0; vb[0].abgr = abgr;
    vb[1].x = x + w; vb[1].y = y;     vb[1].u = u1; vb[1].v = v0; vb[1].abgr = abgr;
    vb[2].x = x + w; vb[2].y = y + h; vb[2].u = u1; vb[2].v = v1; vb[2].abgr = abgr;
    vb[3].x = x;     vb[3].y = y + h; vb[3].u = u0; vb[3].v = v1; vb[3].abgr = abgr;

    sceGxmSetVertexProgram(ctx, s_2d_vprog);
    sceGxmSetFragmentProgram(ctx, select_2d_fprog(blend_mode));
    sceGxmSetCullMode(ctx, SCE_GXM_CULL_NONE);
    sceGxmSetFrontPolygonMode(ctx, SCE_GXM_POLYGON_MODE_TRIANGLE_FILL);
    sceGxmSetBackPolygonMode(ctx, SCE_GXM_POLYGON_MODE_TRIANGLE_FILL);
    bind_2d_inv_size(ctx, pass_w, pass_h);
    sceGxmSetFragmentTexture(ctx, 0, tex != NULL ? tex : &s_white_tex);
    sceGxmSetVertexStream(ctx, 0, vb);
    sceGxmDraw(ctx, SCE_GXM_PRIMITIVE_TRIANGLES,
               SCE_GXM_INDEX_FORMAT_U16, vgxm_buffer_ptr(s_quad_ibo), 6u);
}

void melee_vgxm_draw_rect(float x, float y, float w, float h,
                          uint32_t pass_w, uint32_t pass_h,
                          uint32_t abgr, int blend_mode)
{
    melee_vgxm_draw_textured_rect(&s_white_tex, x, y, w, h,
                                  0.0f, 0.0f, 1.0f, 1.0f,
                                  pass_w, pass_h, abgr, blend_mode);
}

MeleeVgxmUniform melee_vgxm_resolve_uniform(const SceGxmProgram* program,
                                            const char* name)
{
    MeleeVgxmUniform u;
    const SceGxmProgramParameter* p;
    uint32_t comps;
    uint32_t arr;

    memset(&u, 0, sizeof(u));
    if (program == NULL || name == NULL)
        return u;
    p = sceGxmProgramFindParameterByName(program, name);
    if (p == NULL)
        return u;

    u.param = p;
    if (sceGxmProgramParameterGetCategory(p) == SCE_GXM_PARAMETER_CATEGORY_UNIFORM &&
        sceGxmProgramParameterGetType(p) == SCE_GXM_PARAMETER_TYPE_F32) {
        comps = sceGxmProgramParameterGetComponentCount(p);
        arr = sceGxmProgramParameterGetArraySize(p);
        if (arr == 0u)
            arr = 1u;
        u.offset_bytes = sceGxmProgramParameterGetResourceIndex(p) * 4u;
        u.max_floats = comps * arr;
        u.fast_f32 = (u.max_floats > 0u) ? 1u : 0u;
    }
    return u;
}

void melee_vgxm_draw_legacy_array(const SceGxmTexture* tex,
                                  uint32_t gxm_prim,
                                  const MeleeVgxm2DVertex* verts,
                                  uint32_t count,
                                  uint32_t pass_w, uint32_t pass_h,
                                  int blend_mode)
{
    SceGxmContext* ctx = vgxm_raw_context();
    SceGxmPrimitiveType prim;
    SceGxmPolygonMode poly_mode;
    const uint16_t* seq;

    if (!s_bridge_ready || ctx == NULL || verts == NULL || count == 0u ||
        s_2d_vprog == NULL || s_seq_ibo == NULL)
        return;

    prim = (SceGxmPrimitiveType) gxm_prim;
    poly_mode = (prim == SCE_GXM_PRIMITIVE_LINES)
                    ? SCE_GXM_POLYGON_MODE_LINE
                : (prim == SCE_GXM_PRIMITIVE_POINTS)
                    ? SCE_GXM_POLYGON_MODE_POINT
                    : SCE_GXM_POLYGON_MODE_TRIANGLE_FILL;

    sceGxmSetVertexProgram(ctx, s_2d_vprog);
    sceGxmSetFragmentProgram(ctx, select_2d_fprog(blend_mode));
    sceGxmSetFrontPolygonMode(ctx, poly_mode);
    sceGxmSetBackPolygonMode(ctx, poly_mode);
    bind_2d_inv_size(ctx, pass_w, pass_h);
    sceGxmSetFragmentTexture(ctx, 0, tex != NULL ? tex : &s_white_tex);

    seq = (const uint16_t*) vgxm_buffer_ptr(s_seq_ibo);
    for (uint32_t first = 0u; first < count; first += VGXM_BRIDGE_MAX_SEQ_INDICES) {
        uint32_t n = count - first;
        if (n > VGXM_BRIDGE_MAX_SEQ_INDICES)
            n = VGXM_BRIDGE_MAX_SEQ_INDICES;
        sceGxmSetVertexStream(ctx, 0, verts + first);
        sceGxmDraw(ctx, prim, SCE_GXM_INDEX_FORMAT_U16, seq, n);
    }
}

void melee_vgxm_draw_2d_triangles(const SceGxmTexture* tex,
                                  const MeleeVgxm2DVertex* verts,
                                  uint32_t count,
                                  uint32_t pass_w, uint32_t pass_h,
                                  int blend_mode)
{
    SceGxmContext* ctx = vgxm_raw_context();
    const uint16_t* seq;

    if (!s_bridge_ready || ctx == NULL || verts == NULL || count < 3u ||
        s_2d_vprog == NULL || s_seq_ibo == NULL)
        return;

    sceGxmSetVertexProgram(ctx, s_2d_vprog);
    sceGxmSetFragmentProgram(ctx, select_2d_fprog(blend_mode));
    sceGxmSetCullMode(ctx, SCE_GXM_CULL_NONE);
    sceGxmSetFrontPolygonMode(ctx, SCE_GXM_POLYGON_MODE_TRIANGLE_FILL);
    sceGxmSetBackPolygonMode(ctx, SCE_GXM_POLYGON_MODE_TRIANGLE_FILL);
    bind_2d_inv_size(ctx, pass_w, pass_h);
    sceGxmSetFragmentTexture(ctx, 0, tex != NULL ? tex : &s_white_tex);

    seq = (const uint16_t*) vgxm_buffer_ptr(s_seq_ibo);
    for (uint32_t first = 0u; first < count; first += VGXM_BRIDGE_MAX_SEQ_INDICES) {
        uint32_t n = count - first;
        MeleeVgxm2DVertex* vb;
        if (n > VGXM_BRIDGE_MAX_SEQ_INDICES)
            n = VGXM_BRIDGE_MAX_SEQ_INDICES;
        n = (n / 3u) * 3u;
        if (n == 0u)
            break;
        vb = (MeleeVgxm2DVertex*) vgxm_alloc_transient(
            (size_t) n * sizeof(MeleeVgxm2DVertex), 16u);
        if (vb == NULL)
            return;
        memcpy(vb, verts + first, (size_t) n * sizeof(MeleeVgxm2DVertex));
        sceGxmSetVertexStream(ctx, 0, vb);
        sceGxmDraw(ctx, SCE_GXM_PRIMITIVE_TRIANGLES,
                   SCE_GXM_INDEX_FORMAT_U16, seq, n);
    }
}
