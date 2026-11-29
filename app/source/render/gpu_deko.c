// SPDX-License-Identifier: MIT
// deko3d backend: the frame is a list of quads in one vertex buffer, drawn with one shader.
// Shapes are signed-distance fields evaluated per pixel, so they stay smooth at any output
// size. One frame is in flight at a time: the CPU waits for the GPU at the end of each frame,
// which keeps uploads, texture frees and buffer reuse simple. The CPU side of a frame is a
// few milliseconds, so the lost overlap does not matter.
#ifdef GFX_GPU
#include "gpu.h"

#include <deko3d.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>

#include "quad_fsh_dksh.h"
#include "quad_vsh_dksh.h"

#define FB_NUM 2
#define MAX_TEX 256          // descriptor slots; slot 0 is the glyph atlas
#define VTX_CAP (4 * 32768)  // vertices per submit
#define CMD_MEM (1 << 20)
#define UP_MEM (1 << 20)
#define STATIC_MEM (64 << 10)
#define STAGE_MEM (12 << 20)
#define TEX_MEM (64 << 20)
#define CODE_MEM (64 << 10)
#define ATLAS 2048
#define MAX_COPIES 4096      // copy commands per upload list
#define MAX_RANGES 512

typedef struct {
    float pos[2], local[2], shape[4];
    uint8_t color[4];
    float mode, pad;
} Vtx;

static const DkVtxAttribState k_attribs[] = {
    {.bufferId = 0, .isFixed = 0, .offset = offsetof(Vtx, pos), .size = DkVtxAttribSize_2x32, .type = DkVtxAttribType_Float, .isBgra = 0},
    {.bufferId = 0, .isFixed = 0, .offset = offsetof(Vtx, local), .size = DkVtxAttribSize_2x32, .type = DkVtxAttribType_Float, .isBgra = 0},
    {.bufferId = 0, .isFixed = 0, .offset = offsetof(Vtx, shape), .size = DkVtxAttribSize_4x32, .type = DkVtxAttribType_Float, .isBgra = 0},
    {.bufferId = 0, .isFixed = 0, .offset = offsetof(Vtx, color), .size = DkVtxAttribSize_4x8, .type = DkVtxAttribType_Unorm, .isBgra = 0},
    {.bufferId = 0, .isFixed = 0, .offset = offsetof(Vtx, mode), .size = DkVtxAttribSize_1x32, .type = DkVtxAttribType_Float, .isBgra = 0},
};
static const DkVtxBufferState k_vtxbuf[] = {{.stride = sizeof(Vtx), .divisor = 0}};

// Layout of the data block: command memory for the three command buffers, then descriptors.
#define CMD_OFF 0
#define UP_OFF (CMD_OFF + CMD_MEM)
#define STATIC_OFF (UP_OFF + UP_MEM)
#define DESC_OFF (STATIC_OFF + STATIC_MEM)
#define DATA_MEM (DESC_OFF + MAX_TEX * sizeof(DkImageDescriptor) + sizeof(DkSamplerDescriptor))

static DkDevice g_dev;
static DkQueue g_queue;
static DkMemBlock g_code_mem, g_data_mem, g_vtx_mem, g_stage_mem, g_tex_mem, g_fb_mem;
static uint32_t g_code_off;
static DkShader g_vsh, g_fsh;
static DkCmdBuf g_cmd, g_up, g_static;
static DkSwapchain g_swap;
static DkImage g_fb[FB_NUM];
static DkCmdList g_bind_fb[FB_NUM];
static int g_fb_w, g_fb_h, g_mode = -1;
static float g_scale = 1;

static Vtx *g_vtx;
static int g_nvtx, g_batch_start, g_batch_tex, g_slot = -1;
static uint32_t g_stage_off;
static int g_copies;
static float g_tx, g_ty;
static float g_clip[4] = {0, 0, SCREEN_W, SCREEN_H}; // logical scissor rect

typedef struct {
    DkImage img;
    uint32_t off, size;
    int used;
} Tex;
static Tex g_tex[MAX_TEX];
static DkImageDescriptor *g_desc;
static DkGpuAddr g_desc_gpu;

static Mutex g_release_lock;
static int g_release[MAX_TEX], g_nrelease;

static int g_atlas_x, g_atlas_y, g_atlas_row, g_atlas_gen = 1;

#ifndef GPU_LOG
#define GPU_LOG "sdmc:/switch/sys-speaker/gpu.log"
#endif

static Image g_screen = {.w = SCREEN_W, .h = SCREEN_H, .px = NULL, .scale = 1, .gpu = 0};

// deko3d reports errors here. Without a callback it would throw a fatal error, which on this
// console means a physical reboot, so errors are logged to the SD card instead.
static int g_nlog;
static void gpu_log(const char *fmt, const char *a, int b) {
    if (g_nlog++ > 200) return;
    FILE *f = fopen(GPU_LOG, "a");
    if (!f) return;
    fprintf(f, fmt, a, b);
    fputc('\n', f);
    fclose(f);
}

static void on_debug(void *user, const char *context, DkResult result, const char *message) {
    (void)user;
    char line[256];
    snprintf(line, sizeof line, "%s: %s", context ? context : "?", message ? message : "");
    gpu_log("deko3d %s (result %d)", line, (int)result);
}

Image *gpu_screen(void) { return &g_screen; }
float gpu_scale(void) { return g_scale; }
void gpu_set_translate(float dx, float dy) {
    g_tx = dx;
    g_ty = dy;
}

// ---------------------------------------------------------------- texture memory

// Free ranges of the texture block, sorted by offset.
typedef struct {
    uint32_t off, size;
} Range;
static Range g_free[MAX_RANGES];
static int g_nfree;

static int pool_alloc(uint32_t size, uint32_t align, uint32_t *out) {
    for (int i = 0; i < g_nfree; i++) {
        Range *r = &g_free[i];
        uint32_t at = (r->off + align - 1) & ~(align - 1), end = r->off + r->size;
        if (at + size > end) continue;
        *out = at;
        if (at > r->off) {
            // Keep the alignment gap as its own range; the tail (if any) becomes another.
            uint32_t tail = at + size;
            r->size = at - r->off;
            if (tail < end && g_nfree < MAX_RANGES) {
                memmove(&g_free[i + 2], &g_free[i + 1], (g_nfree - i - 1) * sizeof(Range));
                g_free[i + 1] = (Range){tail, end - tail};
                g_nfree++;
            }
        } else if (at + size < end) {
            r->off = at + size;
            r->size = end - r->off;
        } else {
            memmove(&g_free[i], &g_free[i + 1], (g_nfree - i - 1) * sizeof(Range));
            g_nfree--;
        }
        return 1;
    }
    return 0;
}

static void pool_free(uint32_t off, uint32_t size) {
    int i = 0;
    while (i < g_nfree && g_free[i].off < off) i++;
    if (g_nfree >= MAX_RANGES) return; // leak rather than corrupt
    memmove(&g_free[i + 1], &g_free[i], (g_nfree - i) * sizeof(Range));
    g_free[i] = (Range){off, size};
    g_nfree++;
    // Merge with the next range, then with the previous one.
    if (i + 1 < g_nfree && g_free[i].off + g_free[i].size == g_free[i + 1].off) {
        g_free[i].size += g_free[i + 1].size;
        memmove(&g_free[i + 1], &g_free[i + 2], (g_nfree - i - 2) * sizeof(Range));
        g_nfree--;
    }
    if (i > 0 && g_free[i - 1].off + g_free[i - 1].size == g_free[i].off) {
        g_free[i - 1].size += g_free[i].size;
        memmove(&g_free[i], &g_free[i + 1], (g_nfree - i - 1) * sizeof(Range));
        g_nfree--;
    }
}

// ---------------------------------------------------------------- setup

static DkMemBlock memblock(uint32_t size, uint32_t flags) {
    DkMemBlockMaker m;
    dkMemBlockMakerDefaults(&m, g_dev, (size + DK_MEMBLOCK_ALIGNMENT - 1) & ~(DK_MEMBLOCK_ALIGNMENT - 1));
    m.flags = flags;
    return dkMemBlockCreate(&m);
}

static void load_shader(DkShader *sh, const void *data, size_t len) {
    memcpy((uint8_t *)dkMemBlockGetCpuAddr(g_code_mem) + g_code_off, data, len);
    DkShaderMaker m;
    dkShaderMakerDefaults(&m, g_code_mem, g_code_off);
    dkShaderInitialize(sh, &m);
    g_code_off += (len + DK_SHADER_CODE_ALIGNMENT - 1) & ~(DK_SHADER_CODE_ALIGNMENT - 1);
}

static void reset_cmdbuf(DkCmdBuf cb, uint32_t off, uint32_t size) {
    dkCmdBufClear(cb);
    dkCmdBufAddMemory(cb, g_data_mem, off, size);
}

static int tex_new(int slot, int w, int h, DkImageFormat fmt) {
    DkImageLayoutMaker m;
    dkImageLayoutMakerDefaults(&m, g_dev);
    m.format = fmt;
    m.dimensions[0] = w;
    m.dimensions[1] = h;
    DkImageLayout lay;
    dkImageLayoutInitialize(&lay, &m);
    uint32_t size = dkImageLayoutGetSize(&lay), align = dkImageLayoutGetAlignment(&lay), off;
    if (!pool_alloc(size, align, &off)) return -1;
    dkImageInitialize(&g_tex[slot].img, &lay, g_tex_mem, off);
    g_tex[slot].off = off;
    g_tex[slot].size = size;
    g_tex[slot].used = 1;
    DkImageView v;
    dkImageViewDefaults(&v, &g_tex[slot].img);
    dkImageDescriptorInitialize(&g_desc[slot], &v, false, false);
    return slot;
}

static void fb_create(int w, int h) {
    DkImageLayoutMaker m;
    dkImageLayoutMakerDefaults(&m, g_dev);
    m.flags = DkImageFlags_UsageRender | DkImageFlags_UsagePresent | DkImageFlags_HwCompression;
    m.format = DkImageFormat_RGBA8_Unorm;
    m.dimensions[0] = w;
    m.dimensions[1] = h;
    DkImageLayout lay;
    dkImageLayoutInitialize(&lay, &m);
    uint32_t size = dkImageLayoutGetSize(&lay), align = dkImageLayoutGetAlignment(&lay);
    size = (size + align - 1) & ~(align - 1);
    g_fb_mem = memblock(FB_NUM * size, DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image);
    DkImage const *imgs[FB_NUM];
    for (int i = 0; i < FB_NUM; i++) {
        dkImageInitialize(&g_fb[i], &lay, g_fb_mem, i * size);
        imgs[i] = &g_fb[i];
    }
    DkSwapchainMaker sm;
    dkSwapchainMakerDefaults(&sm, g_dev, nwindowGetDefault(), imgs, FB_NUM);
    g_swap = dkSwapchainCreate(&sm);
    // One tiny command list per framebuffer that binds it as the render target.
    reset_cmdbuf(g_static, STATIC_OFF, STATIC_MEM);
    for (int i = 0; i < FB_NUM; i++) {
        DkImageView v;
        dkImageViewDefaults(&v, &g_fb[i]);
        dkCmdBufBindRenderTarget(g_static, &v, NULL);
        g_bind_fb[i] = dkCmdBufFinishList(g_static);
    }
    g_fb_w = w;
    g_fb_h = h;
}

static void fb_destroy(void) {
    dkQueueWaitIdle(g_queue);
    dkSwapchainDestroy(g_swap);
    dkMemBlockDestroy(g_fb_mem);
}

int gpu_init(void) {
    remove(GPU_LOG);
    DkDeviceMaker dm;
    dkDeviceMakerDefaults(&dm);
    dm.cbDebug = on_debug;
    g_dev = dkDeviceCreate(&dm);
    if (!g_dev) return -1;
    DkQueueMaker qm;
    dkQueueMakerDefaults(&qm, g_dev);
    qm.flags = DkQueueFlags_Graphics;
    g_queue = dkQueueCreate(&qm);

    g_code_mem = memblock(CODE_MEM, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code);
    g_data_mem = memblock(DATA_MEM, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
    g_vtx_mem = memblock(VTX_CAP * sizeof(Vtx), DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuCached);
    g_stage_mem = memblock(STAGE_MEM, DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuCached);
    g_tex_mem = memblock(TEX_MEM, DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image);
    if (!g_code_mem || !g_data_mem || !g_vtx_mem || !g_stage_mem || !g_tex_mem) return -1;
    g_vtx = dkMemBlockGetCpuAddr(g_vtx_mem);

    load_shader(&g_vsh, quad_vsh_dksh, quad_vsh_dksh_size);
    load_shader(&g_fsh, quad_fsh_dksh, quad_fsh_dksh_size);

    DkCmdBufMaker cm;
    dkCmdBufMakerDefaults(&cm, g_dev);
    g_cmd = dkCmdBufCreate(&cm);
    g_up = dkCmdBufCreate(&cm);
    g_static = dkCmdBufCreate(&cm);
    reset_cmdbuf(g_cmd, CMD_OFF, CMD_MEM);
    reset_cmdbuf(g_up, UP_OFF, UP_MEM);

    g_desc = (DkImageDescriptor *)((uint8_t *)dkMemBlockGetCpuAddr(g_data_mem) + DESC_OFF);
    g_desc_gpu = dkMemBlockGetGpuAddr(g_data_mem) + DESC_OFF;
    DkSampler smp;
    dkSamplerDefaults(&smp);
    smp.wrapMode[0] = smp.wrapMode[1] = smp.wrapMode[2] = DkWrapMode_ClampToEdge;
    smp.minFilter = smp.magFilter = DkFilter_Linear;
    dkSamplerDescriptorInitialize((DkSamplerDescriptor *)(g_desc + MAX_TEX), &smp);

    g_free[0] = (Range){0, TEX_MEM};
    g_nfree = 1;
    if (tex_new(0, ATLAS, ATLAS, DkImageFormat_R8_Unorm) < 0) return -1;
    mutexInit(&g_release_lock);
    gpu_update_mode();
    gpu_log("gpu up: %s output, mode %d", g_scale > 1 ? "1080p" : "720p", g_mode);
    return 0;
}

void gpu_exit(void) {
    if (!g_dev) return;
    dkQueueWaitIdle(g_queue);
    dkSwapchainDestroy(g_swap);
    dkCmdBufDestroy(g_static);
    dkCmdBufDestroy(g_up);
    dkCmdBufDestroy(g_cmd);
    dkQueueDestroy(g_queue);
    dkMemBlockDestroy(g_fb_mem);
    dkMemBlockDestroy(g_tex_mem);
    dkMemBlockDestroy(g_stage_mem);
    dkMemBlockDestroy(g_vtx_mem);
    dkMemBlockDestroy(g_data_mem);
    dkMemBlockDestroy(g_code_mem);
    dkDeviceDestroy(g_dev);
    g_dev = NULL;
}

int gpu_update_mode(void) {
    int mode = appletGetOperationMode();
    if (mode == g_mode) return 0;
    float old = g_scale;
    if (g_mode >= 0) fb_destroy();
    g_mode = mode;
    if (mode == AppletOperationMode_Console) {
        fb_create(1920, 1080);
        g_scale = 1.5f;
    } else {
        fb_create(1280, 720);
        g_scale = 1;
    }
    if (g_scale == old) return 0;
    // Glyphs get rasterized again at the new scale; start the atlas over for them.
    g_atlas_gen++;
    g_atlas_x = g_atlas_y = g_atlas_row = 0;
    return 1;
}

// ---------------------------------------------------------------- frames

static void set_scissor(void) {
    int x0 = (int)floorf(g_clip[0] * g_scale), y0 = (int)floorf(g_clip[1] * g_scale);
    int x1 = (int)ceilf((g_clip[0] + g_clip[2]) * g_scale), y1 = (int)ceilf((g_clip[1] + g_clip[3]) * g_scale);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > g_fb_w) x1 = g_fb_w;
    if (y1 > g_fb_h) y1 = g_fb_h;
    if (x1 < x0) x1 = x0;
    if (y1 < y0) y1 = y0;
    DkScissor sc = {(uint32_t)x0, (uint32_t)y0, (uint32_t)(x1 - x0), (uint32_t)(y1 - y0)};
    dkCmdBufSetScissors(g_cmd, 0, &sc, 1);
}

static void record_state(int clear) {
    DkViewport vp = {0, 0, (float)g_fb_w, (float)g_fb_h, 0, 1};
    DkShader const *sh[] = {&g_vsh, &g_fsh};
    DkRasterizerState rs;
    dkRasterizerStateDefaults(&rs);
    rs.cullMode = DkFace_None;
    DkColorState cs;
    dkColorStateDefaults(&cs);
    dkColorStateSetBlendEnable(&cs, 0, true);
    DkColorWriteState cw;
    dkColorWriteStateDefaults(&cw);
    DkBlendState bs;
    dkBlendStateDefaults(&bs);
    dkBlendStateSetFactors(&bs, DkBlendFactor_SrcAlpha, DkBlendFactor_InvSrcAlpha, DkBlendFactor_One, DkBlendFactor_InvSrcAlpha);

    // Texture copies and descriptor writes happened before this list; make them visible.
    dkCmdBufBarrier(g_cmd, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_Descriptors | DkInvalidateFlags_L2Cache);
    dkCmdBufSetViewports(g_cmd, 0, &vp, 1);
    set_scissor();
    if (clear) dkCmdBufClearColorFloat(g_cmd, 0, DkColorMask_RGBA, 0.08f, 0.06f, 0.2f, 1.0f);
    dkCmdBufBindShaders(g_cmd, DkStageFlag_GraphicsMask, sh, 2);
    dkCmdBufBindRasterizerState(g_cmd, &rs);
    dkCmdBufBindColorState(g_cmd, &cs);
    dkCmdBufBindColorWriteState(g_cmd, &cw);
    dkCmdBufBindBlendState(g_cmd, 0, &bs);
    dkCmdBufBindVtxAttribState(g_cmd, k_attribs, sizeof k_attribs / sizeof k_attribs[0]);
    dkCmdBufBindVtxBufferState(g_cmd, k_vtxbuf, 1);
    dkCmdBufBindVtxBuffer(g_cmd, 0, dkMemBlockGetGpuAddr(g_vtx_mem), VTX_CAP * sizeof(Vtx));
    dkCmdBufBindImageDescriptorSet(g_cmd, g_desc_gpu, MAX_TEX);
    dkCmdBufBindSamplerDescriptorSet(g_cmd, g_desc_gpu + MAX_TEX * sizeof(DkImageDescriptor), 1);
    dkCmdBufBindTexture(g_cmd, DkStage_Fragment, 0, dkMakeTextureHandle(0, 0));
    g_batch_tex = 0;
    g_batch_start = g_nvtx;
}

static void close_batch(void) {
    if (g_nvtx > g_batch_start) dkCmdBufDraw(g_cmd, DkPrimitive_Quads, g_nvtx - g_batch_start, 1, g_batch_start, 0);
    g_batch_start = g_nvtx;
}

static void process_releases(void) {
    mutexLock(&g_release_lock);
    for (int i = 0; i < g_nrelease; i++) {
        Tex *t = &g_tex[g_release[i]];
        if (!t->used) continue;
        pool_free(t->off, t->size);
        t->used = 0;
    }
    g_nrelease = 0;
    mutexUnlock(&g_release_lock);
}

// Runs everything recorded so far (uploads first), then waits for the GPU.
static void submit(int present) {
    close_batch();
    if (g_slot < 0) g_slot = dkQueueAcquireImage(g_queue, g_swap);
    if (g_copies) {
        dkMemBlockFlushCpuCache(g_stage_mem, 0, g_stage_off);
        dkQueueSubmitCommands(g_queue, dkCmdBufFinishList(g_up));
    }
    if (g_nvtx) dkMemBlockFlushCpuCache(g_vtx_mem, 0, g_nvtx * sizeof(Vtx));
    dkQueueSubmitCommands(g_queue, g_bind_fb[g_slot]);
    dkQueueSubmitCommands(g_queue, dkCmdBufFinishList(g_cmd));
    if (present) {
        dkQueuePresentImage(g_queue, g_swap, g_slot);
        g_slot = -1;
    }
    dkQueueFlush(g_queue);
    dkQueueWaitIdle(g_queue);
    reset_cmdbuf(g_cmd, CMD_OFF, CMD_MEM);
    reset_cmdbuf(g_up, UP_OFF, UP_MEM);
    g_nvtx = g_batch_start = 0;
    g_stage_off = 0;
    g_copies = 0;
    process_releases();
}

void gpu_begin_frame(void) {
    g_tx = g_ty = 0;
    g_clip[0] = g_clip[1] = 0;
    g_clip[2] = SCREEN_W;
    g_clip[3] = SCREEN_H;
    record_state(1);
}

void gpu_end_frame(void) { submit(1); }

// ---------------------------------------------------------------- uploads

// Runs pending copies now so the staging memory can be reused. Draws are not affected:
// they are submitted later, after these copies.
static void upload_flush(void) {
    if (g_copies) {
        dkMemBlockFlushCpuCache(g_stage_mem, 0, g_stage_off);
        dkQueueSubmitCommands(g_queue, dkCmdBufFinishList(g_up));
        dkQueueFlush(g_queue);
        dkQueueWaitIdle(g_queue);
        reset_cmdbuf(g_up, UP_OFF, UP_MEM);
    }
    g_stage_off = 0;
    g_copies = 0;
}

static void *stage(uint32_t size, DkGpuAddr *gpu) {
    size = (size + 255) & ~255u;
    if (size > STAGE_MEM) return NULL;
    if (g_stage_off + size > STAGE_MEM || g_copies >= MAX_COPIES) upload_flush();
    *gpu = dkMemBlockGetGpuAddr(g_stage_mem) + g_stage_off;
    void *p = (uint8_t *)dkMemBlockGetCpuAddr(g_stage_mem) + g_stage_off;
    g_stage_off += size;
    return p;
}

static void copy_to(int slot, int x, int y, int w, int h, DkGpuAddr src) {
    DkImageView v;
    dkImageViewDefaults(&v, &g_tex[slot].img);
    DkCopyBuf cb = {src, 0, 0};
    DkImageRect r = {(uint32_t)x, (uint32_t)y, 0, (uint32_t)w, (uint32_t)h, 1};
    dkCmdBufCopyBufferToImage(g_up, &cb, &v, &r, 0);
    g_copies++;
}

static int tex_for(Image *img) {
    if (img->gpu) return img->gpu - 1;
    if (!img->px || img->w <= 0 || img->h <= 0) return -1;
    int slot = -1;
    for (int i = 1; i < MAX_TEX; i++) if (!g_tex[i].used) { slot = i; break; }
    if (slot < 0 || tex_new(slot, img->w, img->h, DkImageFormat_RGBA8_Unorm) < 0) return -1;
    DkGpuAddr src;
    void *p = stage((uint32_t)img->w * img->h * 4, &src);
    if (!p) {
        pool_free(g_tex[slot].off, g_tex[slot].size);
        g_tex[slot].used = 0;
        return -1;
    }
    memcpy(p, img->px, (size_t)img->w * img->h * 4);
    copy_to(slot, 0, 0, img->w, img->h, src);
    img->gpu = slot + 1;
    return slot;
}

void gpu_release(Image *img) {
    if (!img || !img->gpu) return;
    mutexLock(&g_release_lock);
    if (g_nrelease < MAX_TEX) g_release[g_nrelease++] = img->gpu - 1;
    mutexUnlock(&g_release_lock);
    img->gpu = 0;
}

// ---------------------------------------------------------------- primitives

void gpu_set_clip(float x, float y, float w, float h) {
    if (g_clip[0] == x && g_clip[1] == y && g_clip[2] == w && g_clip[3] == h) return;
    close_batch();
    g_clip[0] = x;
    g_clip[1] = y;
    g_clip[2] = w;
    g_clip[3] = h;
    set_scissor();
}

// Reserves one quad, switching texture first if this quad needs a different one (-1: any).
static Vtx *quad(int tex) {
    if (g_nvtx + 4 > VTX_CAP) {
        submit(0);
        record_state(0);
    }
    if (tex >= 0 && tex != g_batch_tex) {
        close_batch();
        dkCmdBufBindTexture(g_cmd, DkStage_Fragment, 0, dkMakeTextureHandle(tex, 0));
        g_batch_tex = tex;
    }
    Vtx *v = &g_vtx[g_nvtx];
    g_nvtx += 4;
    return v;
}

static void put(Vtx *v, float x, float y, float lx, float ly, const float shape[4], uint32_t c, float mode) {
    Vtx t;
    t.pos[0] = x + g_tx;
    t.pos[1] = y + g_ty;
    t.local[0] = lx;
    t.local[1] = ly;
    memcpy(t.shape, shape, sizeof t.shape);
    memcpy(t.color, &c, 4);
    t.mode = mode;
    t.pad = 0;
    *v = t;
}

// Box of half size (hw, hh) centered on (cx, cy), its x axis along unit vector (ux, uy).
static void shape(float cx, float cy, float hw, float hh, float ux, float uy, float r, float t, uint32_t c) {
    if (COL_A(c) == 0 || hw <= 0 || hh <= 0) return;
    static const float k[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
    const float m = 1.5f; // room for the antialiased edge
    float ex = hw + m, ey = hh + m, sh[4] = {hw, hh, r, t};
    Vtx *v = quad(-1);
    for (int i = 0; i < 4; i++) {
        float lx = k[i][0] * ex, ly = k[i][1] * ey;
        put(&v[i], cx + lx * ux - ly * uy, cy + lx * uy + ly * ux, lx, ly, sh, c, 0);
    }
}

void gpu_rrect(float x, float y, float w, float h, float r, float t, uint32_t c) {
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    if (r < 0) r = 0;
    shape(x + w / 2, y + h / 2, w / 2, h / 2, 1, 0, r, t, c);
}

void gpu_circle(float cx, float cy, float r, float t, uint32_t c) {
    if (r > 0) shape(cx, cy, r, r, 1, 0, r, t, c);
}

void gpu_line(float x0, float y0, float x1, float y1, float w, uint32_t c) {
    float dx = x1 - x0, dy = y1 - y0, len = sqrtf(dx * dx + dy * dy), hw = w / 2;
    if (len < 0.001f) {
        gpu_circle(x0, y0, hw, 0, c);
        return;
    }
    // A line with round caps is a capsule: a box whose corner radius is half its height.
    shape((x0 + x1) / 2, (y0 + y1) / 2, len / 2 + hw, hw, dx / len, dy / len, hw, 0, c);
}

void gpu_sprite(Image *img, float x, float y, float w, float h, int alpha) {
    if (!img || alpha <= 0) return;
    int slot = tex_for(img);
    if (slot < 0) return;
    static const float sh[4] = {0, 0, 0, 0};
    uint32_t c = RGBA(255, 255, 255, alpha > 255 ? 255 : alpha);
    Vtx *v = quad(slot);
    put(&v[0], x, y, 0, 0, sh, c, 2);
    put(&v[1], x + w, y, 1, 0, sh, c, 2);
    put(&v[2], x + w, y + h, 1, 1, sh, c, 2);
    put(&v[3], x, y + h, 0, 1, sh, c, 2);
}

void gpu_vgradient(float x, float y, float w, float h, uint32_t top, uint32_t bot) {
    if (w <= 0 || h <= 0 || (COL_A(top) == 0 && COL_A(bot) == 0)) return;
    // A plain box whose top and bottom vertices carry different colors; the rasterizer
    // interpolates between them.
    float hw = w / 2, hh = h / 2, sh[4] = {hw, hh, 0, 0};
    Vtx *v = quad(-1);
    put(&v[0], x, y, -hw, -hh, sh, top, 0);
    put(&v[1], x + w, y, hw, -hh, sh, top, 0);
    put(&v[2], x + w, y + h, hw, hh, sh, bot, 0);
    put(&v[3], x, y + h, -hw, hh, sh, bot, 0);
}

void gpu_sprite_rounded(Image *img, float x, float y, float w, float h, float r, int alpha) {
    if (r <= 0) {
        gpu_sprite(img, x, y, w, h, alpha);
        return;
    }
    if (!img || alpha <= 0) return;
    int slot = tex_for(img);
    if (slot < 0) return;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    // Mode 3 samples the texture and masks it with a rounded box of this half size.
    float sh[4] = {w / 2, h / 2, r, 0};
    uint32_t c = RGBA(255, 255, 255, alpha > 255 ? 255 : alpha);
    Vtx *v = quad(slot);
    put(&v[0], x, y, 0, 0, sh, c, 3);
    put(&v[1], x + w, y, 1, 0, sh, c, 3);
    put(&v[2], x + w, y + h, 1, 1, sh, c, 3);
    put(&v[3], x, y + h, 0, 1, sh, c, 3);
}

void gpu_sprite_part(Image *img, float sx, float sy, float sw, float sh_, float x, float y, int a_left, int a_right) {
    if (!img || (a_left <= 0 && a_right <= 0)) return;
    int slot = tex_for(img);
    if (slot < 0) return;
    static const float sh[4] = {0, 0, 0, 0};
    float s = img->scale > 0 ? img->scale : 1;
    float u0 = sx * s / img->w, v0 = sy * s / img->h, u1 = (sx + sw) * s / img->w, v1 = (sy + sh_) * s / img->h;
    uint32_t cl = RGBA(255, 255, 255, a_left > 255 ? 255 : a_left), cr = RGBA(255, 255, 255, a_right > 255 ? 255 : a_right);
    Vtx *v = quad(slot);
    put(&v[0], x, y, u0, v0, sh, cl, 2);
    put(&v[1], x + sw, y, u1, v0, sh, cr, 2);
    put(&v[2], x + sw, y + sh_, u1, v1, sh, cr, 2);
    put(&v[3], x, y + sh_, u0, v1, sh, cl, 2);
}

void gpu_glyph(const uint8_t *bmp, int w, int h, float x, float y, float rs, int *ax, int *ay, int *gen, uint32_t c) {
    if (*gen != g_atlas_gen) {
        // Shelf packing with a zeroed 1 px border so filtering never picks up a neighbor.
        int pw = w + 2, ph = h + 2;
        if (pw > ATLAS || ph > ATLAS) return;
        if (g_atlas_x + pw > ATLAS) {
            g_atlas_x = 0;
            g_atlas_y += g_atlas_row;
            g_atlas_row = 0;
        }
        if (g_atlas_y + ph > ATLAS) {
            // Full: draw everything queued so far, then start the atlas over.
            submit(0);
            record_state(0);
            g_atlas_gen++;
            g_atlas_x = g_atlas_y = g_atlas_row = 0;
        }
        DkGpuAddr src;
        uint8_t *p = stage((uint32_t)(pw * ph), &src);
        if (!p) return;
        memset(p, 0, (size_t)pw * ph);
        for (int j = 0; j < h; j++) memcpy(p + (j + 1) * pw + 1, bmp + j * w, w);
        copy_to(0, g_atlas_x, g_atlas_y, pw, ph, src);
        *ax = g_atlas_x + 1;
        *ay = g_atlas_y + 1;
        *gen = g_atlas_gen;
        g_atlas_x += pw;
        if (ph > g_atlas_row) g_atlas_row = ph;
    }
    static const float sh[4] = {0, 0, 0, 0};
    float lw = w / rs, lh = h / rs;
    float u0 = *ax / (float)ATLAS, v0 = *ay / (float)ATLAS, u1 = (*ax + w) / (float)ATLAS, v1 = (*ay + h) / (float)ATLAS;
    Vtx *v = quad(0);
    put(&v[0], x, y, u0, v0, sh, c, 1);
    put(&v[1], x + lw, y, u1, v0, sh, c, 1);
    put(&v[2], x + lw, y + lh, u1, v1, sh, c, 1);
    put(&v[3], x, y + lh, u0, v1, sh, c, 1);
}
#endif
