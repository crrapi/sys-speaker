// SPDX-License-Identifier: MIT
#include "gfx.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "vendor/stb_image.h"
#ifdef GFX_GPU
#include "gpu.h"
#define ON_GPU (g_dst == gpu_screen())
#else
#define ON_GPU 0
#endif

// Render state is per thread so several threads can draw horizontal bands of one frame.
static __thread Image *g_dst;
static __thread int g_mask;
static __thread int g_cx0, g_cy0, g_cx1, g_cy1; // clip rect, x1/y1 exclusive
static __thread int g_band0 = 0, g_band1 = 1 << 30; // rows this thread may touch

static inline void clamp_rows(int *y0, int *y1);

Image *image_new(int w, int h) {
    Image *img = calloc(1, sizeof(Image));
    if (!img) return NULL;
    img->w = w;
    img->h = h;
    img->scale = 1;
    img->px = malloc((size_t)w * h * 4);
    if (!img->px) { free(img); return NULL; }
    return img;
}

void image_free(Image *img) {
    if (!img) return;
#ifdef GFX_GPU
    gpu_release(img);
#endif
    free(img->px);
    free(img);
}

Image *image_decode(const uint8_t *data, int len) {
    int w, h, n;
    uint8_t *px = stbi_load_from_memory(data, len, &w, &h, &n, 4);
    if (!px) return NULL;
    Image *img = calloc(1, sizeof(Image));
    if (!img) { stbi_image_free(px); return NULL; }
    img->w = w;
    img->h = h;
    img->scale = 1;
    img->px = (uint32_t *)px; // stb allocates with malloc, so image_free can release it
    return img;
}

// Halve an image with a 2x2 box filter. Used before bilinear when shrinking a lot.
static Image *image_half(const Image *s) {
    int w = s->w / 2, h = s->h / 2;
    if (w < 1 || h < 1) return NULL;
    Image *d = image_new(w, h);
    if (!d) return NULL;
    for (int y = 0; y < h; y++) {
        const uint32_t *r0 = s->px + (size_t)(y * 2) * s->w;
        const uint32_t *r1 = r0 + s->w;
        uint32_t *o = d->px + (size_t)y * w;
        for (int x = 0; x < w; x++) {
            uint32_t a = r0[x * 2], b = r0[x * 2 + 1], c = r1[x * 2], e = r1[x * 2 + 1];
            uint32_t out = 0;
            for (int sh = 0; sh < 32; sh += 8) {
                uint32_t v = ((a >> sh) & 255) + ((b >> sh) & 255) + ((c >> sh) & 255) + ((e >> sh) & 255);
                out |= ((v + 2) >> 2) << sh;
            }
            o[x] = out;
        }
    }
    return d;
}

static Image *cover(const Image *src, int w, int h, int keep_alpha);

Image *image_cover(const Image *src, int w, int h) { return cover(src, w, h, 0); }
Image *image_cover_alpha(const Image *src, int w, int h) { return cover(src, w, h, 1); }

static Image *cover(const Image *src, int w, int h, int keep_alpha) {
    float scale = fmaxf((float)w / src->w, (float)h / src->h);
    const Image *s = src;
    Image *tmp = NULL;
    while (scale < 0.5f) {
        Image *half = image_half(s);
        if (!half) break;
        if (tmp) image_free(tmp);
        tmp = half;
        s = half;
        scale *= 2.0f;
    }
    Image *d = image_new(w, h);
    if (!d) { image_free(tmp); return NULL; }
    float sw = w / scale, sh = h / scale;
    float ox = (s->w - sw) * 0.5f, oy = (s->h - sh) * 0.5f;
    for (int y = 0; y < h; y++) {
        float fy = oy + (y + 0.5f) / scale - 0.5f;
        if (fy < 0) fy = 0;
        if (fy > s->h - 1) fy = (float)(s->h - 1);
        int y0 = (int)fy, y1 = y0 + 1 < s->h ? y0 + 1 : y0;
        int wy = (int)((fy - y0) * 256);
        const uint32_t *r0 = s->px + (size_t)y0 * s->w, *r1 = s->px + (size_t)y1 * s->w;
        uint32_t *o = d->px + (size_t)y * w;
        for (int x = 0; x < w; x++) {
            float fx = ox + (x + 0.5f) / scale - 0.5f;
            if (fx < 0) fx = 0;
            if (fx > s->w - 1) fx = (float)(s->w - 1);
            int x0 = (int)fx, x1 = x0 + 1 < s->w ? x0 + 1 : x0;
            int wx = (int)((fx - x0) * 256);
            uint32_t out = 0;
            for (int sh8 = 0; sh8 < 32; sh8 += 8) {
                int a = (r0[x0] >> sh8) & 255, b = (r0[x1] >> sh8) & 255;
                int c = (r1[x0] >> sh8) & 255, e = (r1[x1] >> sh8) & 255;
                int top = a * 256 + (b - a) * wx, bot = c * 256 + (e - c) * wx;
                int v = (top * 256 + (bot - top) * wy + (1 << 15)) >> 16;
                out |= (uint32_t)(v & 255) << sh8;
            }
            o[x] = keep_alpha ? out : out | 0xFF000000u;
        }
    }
    image_free(tmp);
    return d;
}

void gfx_set_target(Image *target) {
    g_dst = target;
    gfx_reset_clip();
}

Image *gfx_get_target(void) { return g_dst; }

int gfx_target_is_gpu(void) { return ON_GPU; }

void gfx_set_translate(float dx, float dy) {
#ifdef GFX_GPU
    gpu_set_translate(dx, dy);
#else
    (void)dx;
    (void)dy;
#endif
}

void gfx_line(float x0, float y0, float x1, float y1, float w, uint32_t c) {
#ifdef GFX_GPU
    if (ON_GPU) { gpu_line(x0, y0, x1, y1, w, c); return; }
#endif
    float r = w / 2, dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy;
    int bx0 = (int)floorf(fminf(x0, x1) - r - 1), bx1 = (int)ceilf(fmaxf(x0, x1) + r + 1);
    int by0 = (int)floorf(fminf(y0, y1) - r - 1), by1 = (int)ceilf(fmaxf(y0, y1) + r + 1);
    clamp_rows(&by0, &by1);
    for (int y = by0; y < by1; y++) {
        for (int x = bx0; x < bx1; x++) {
            float px = x + 0.5f - x0, py = y + 0.5f - y0;
            float t = len2 > 0 ? (px * dx + py * dy) / len2 : 0;
            if (t < 0) t = 0;
            if (t > 1) t = 1;
            float ex = px - t * dx, ey = py - t * dy;
            float cov = r - sqrtf(ex * ex + ey * ey) + 0.5f;
            if (cov > 0) gfx_blend_px(x, y, c, cov >= 1 ? 255 : (int)(cov * 255));
        }
    }
}

void gfx_set_clip(int x, int y, int w, int h) {
    g_cx0 = x < 0 ? 0 : x;
    g_cy0 = y < g_band0 ? g_band0 : y;
    g_cx1 = x + w > g_dst->w ? g_dst->w : x + w;
    g_cy1 = y + h > g_dst->h ? g_dst->h : y + h;
    if (g_cy1 > g_band1) g_cy1 = g_band1;
#ifdef GFX_GPU
    if (ON_GPU) gpu_set_clip(x, y, w, h);
#endif
}

void gfx_reset_clip(void) {
    g_cx0 = 0;
    g_cy0 = g_band0;
    g_cx1 = g_dst->w;
    g_cy1 = g_dst->h < g_band1 ? g_dst->h : g_band1;
#ifdef GFX_GPU
    if (ON_GPU) gpu_set_clip(0, 0, g_dst->w, g_dst->h);
#endif
}

void gfx_set_band(int y0, int y1) {
    g_band0 = y0;
    g_band1 = y1;
    if (g_dst) gfx_reset_clip();
}

int gfx_rows_visible(int y0, int y1) { return y1 > g_cy0 && y0 < g_cy1; }

static inline void clamp_rows(int *y0, int *y1) {
    if (*y0 < g_cy0) *y0 = g_cy0;
    if (*y1 > g_cy1) *y1 = g_cy1;
}

static inline uint32_t blend(uint32_t d, uint32_t s, int a) {
    if (a >= 255) return s | 0xFF000000u;
    if (a <= 0) return d;
    uint32_t rb = (((s & 0xFF00FF) * a) + ((d & 0xFF00FF) * (255 - a)) + 0x800080) >> 8;
    uint32_t g = (((s & 0x00FF00) * a) + ((d & 0x00FF00) * (255 - a)) + 0x008000) >> 8;
    return (rb & 0xFF00FF) | (g & 0x00FF00) | 0xFF000000u;
}

void gfx_blend_px(int x, int y, uint32_t c, int cov) {
    if (ON_GPU) return;
    if (x < g_cx0 || x >= g_cx1 || y < g_cy0 || y >= g_cy1) return;
    int a = (int)COL_A(c) * cov / 255;
    uint32_t *p = g_dst->px + (size_t)y * g_dst->w + x;
    if (g_mask) {
        uint32_t old = COL_A(*p);
        *p = (c & 0x00FFFFFFu) | ((uint32_t)(a > (int)old ? a : (int)old) << 24);
        return;
    }
    *p = blend(*p, c, a);
}

void gfx_set_mask_mode(int on) { g_mask = on; }

void gfx_clear_transparent(uint32_t rgb) {
    size_t n = (size_t)g_dst->w * g_dst->h;
    for (size_t i = 0; i < n; i++) g_dst->px[i] = rgb & 0x00FFFFFFu;
}

void gfx_draw_sprite(const Image *img, int x, int y, int alpha) {
    if (!img || alpha <= 0) return;
#ifdef GFX_GPU
    if (ON_GPU) { gpu_sprite((Image *)img, x, y, img->w / img->scale, img->h / img->scale, alpha); return; }
#endif
    if (img->scale != 1) {
        gfx_draw_sprite_scaled(img, x + img->w / img->scale / 2, y + img->h / img->scale / 2, 1, alpha);
        return;
    }
    for (int j = 0; j < img->h; j++) {
        int dy = y + j;
        if (dy < g_cy0 || dy >= g_cy1) continue;
        const uint32_t *srow = img->px + (size_t)j * img->w;
        uint32_t *drow = g_dst->px + (size_t)dy * g_dst->w;
        int x0 = x < g_cx0 ? g_cx0 : x, x1 = x + img->w > g_cx1 ? g_cx1 : x + img->w;
        for (int dx = x0; dx < x1; dx++) {
            uint32_t sp = srow[dx - x];
            int a = (int)COL_A(sp) * alpha / 255;
            if (a) drow[dx] = blend(drow[dx], sp, a);
        }
    }
}

void gfx_draw_sprite_scaled(const Image *img, float cx, float cy, float scale, int alpha) {
    if (!img || alpha <= 0 || scale <= 0.01f) return;
    scale /= img->scale; // to source pixels
#ifdef GFX_GPU
    if (ON_GPU) {
        float w = img->w * scale, h = img->h * scale;
        gpu_sprite((Image *)img, cx - w / 2, cy - h / 2, w, h, alpha);
        return;
    }
#endif
    if (scale > 0.999f && scale < 1.001f) {
        gfx_draw_sprite(img, (int)lroundf(cx - img->w / 2.0f), (int)lroundf(cy - img->h / 2.0f), alpha);
        return;
    }
    float w = img->w * scale, h = img->h * scale;
    int x0 = (int)floorf(cx - w / 2), y0 = (int)floorf(cy - h / 2);
    int x1 = (int)ceilf(cx + w / 2), y1 = (int)ceilf(cy + h / 2);
    if (x0 < g_cx0) x0 = g_cx0;
    if (y0 < g_cy0) y0 = g_cy0;
    if (x1 > g_cx1) x1 = g_cx1;
    if (y1 > g_cy1) y1 = g_cy1;
    float inv = 1.0f / scale;
    for (int y = y0; y < y1; y++) {
        float fy = (y + 0.5f - (cy - h / 2)) * inv - 0.5f;
        if (fy < 0) fy = 0;
        if (fy > img->h - 1) fy = (float)(img->h - 1);
        int sy0 = (int)fy, sy1 = sy0 + 1 < img->h ? sy0 + 1 : sy0;
        int wy = (int)((fy - sy0) * 256);
        const uint32_t *r0 = img->px + (size_t)sy0 * img->w, *r1 = img->px + (size_t)sy1 * img->w;
        uint32_t *drow = g_dst->px + (size_t)y * g_dst->w;
        for (int x = x0; x < x1; x++) {
            float fx = (x + 0.5f - (cx - w / 2)) * inv - 0.5f;
            if (fx < 0) fx = 0;
            if (fx > img->w - 1) fx = (float)(img->w - 1);
            int sx0 = (int)fx, sx1 = sx0 + 1 < img->w ? sx0 + 1 : sx0;
            int wx = (int)((fx - sx0) * 256);
            uint32_t out = 0;
            for (int sh = 0; sh < 32; sh += 8) {
                int a = (r0[sx0] >> sh) & 255, b = (r0[sx1] >> sh) & 255;
                int c = (r1[sx0] >> sh) & 255, e = (r1[sx1] >> sh) & 255;
                int top = a * 256 + (b - a) * wx, bot = c * 256 + (e - c) * wx;
                out |= (uint32_t)(((top * 256 + (bot - top) * wy + (1 << 15)) >> 16) & 255) << sh;
            }
            int al = (int)COL_A(out) * alpha / 255;
            if (al) drow[x] = blend(drow[x], out, al);
        }
    }
}

static void span(int x0, int x1, int y, uint32_t c) {
    if (y < g_cy0 || y >= g_cy1) return;
    if (x0 < g_cx0) x0 = g_cx0;
    if (x1 > g_cx1) x1 = g_cx1;
    if (x0 >= x1) return;
    uint32_t *p = g_dst->px + (size_t)y * g_dst->w;
    int a = (int)COL_A(c);
    if (a == 255) {
        for (int x = x0; x < x1; x++) p[x] = c;
    } else {
        for (int x = x0; x < x1; x++) p[x] = blend(p[x], c, a);
    }
}

void gfx_clear(uint32_t c) {
#ifdef GFX_GPU
    if (ON_GPU) { gpu_rrect(0, 0, g_dst->w, g_dst->h, 0, 0, c); return; }
#endif
    for (int y = g_cy0; y < g_cy1; y++)
        for (int x = 0; x < g_dst->w; x++) g_dst->px[(size_t)y * g_dst->w + x] = c;
}

void gfx_blit_opaque(const Image *src, int x, int y) {
#ifdef GFX_GPU
    if (ON_GPU) { gpu_sprite((Image *)src, x, y, src->w / src->scale, src->h / src->scale, 255); return; }
#endif
    for (int j = 0; j < src->h; j++) {
        int dy = y + j;
        if (dy < g_cy0 || dy >= g_cy1) continue;
        int x0 = x < g_cx0 ? g_cx0 : x;
        int x1 = x + src->w > g_cx1 ? g_cx1 : x + src->w;
        if (x0 >= x1) continue;
        memcpy(g_dst->px + (size_t)dy * g_dst->w + x0, src->px + (size_t)j * src->w + (x0 - x), (size_t)(x1 - x0) * 4);
    }
}

void gfx_fill_rect(int x, int y, int w, int h, uint32_t c) {
#ifdef GFX_GPU
    if (ON_GPU) { if (w > 0 && h > 0) gpu_rrect(x, y, w, h, 0, 0, c); return; }
#endif
    for (int j = y; j < y + h; j++) span(x, x + w, j, c);
}

// Coverage (0..255) of pixel (i,j) inside the rounded rect; exact for corners, 1 elsewhere inside.
static inline int rr_cov(int i, int j, int x, int y, int w, int h, int r) {
    if (i < x || i >= x + w || j < y || j >= y + h) return 0;
    if (r <= 0) return 255;
    float fx = i + 0.5f, fy = j + 0.5f, dx = 0, dy = 0;
    if (fx < x + r) dx = x + r - fx;
    else if (fx > x + w - r) dx = fx - (x + w - r);
    if (fy < y + r) dy = y + r - fy;
    else if (fy > y + h - r) dy = fy - (y + h - r);
    if (dx <= 0 || dy <= 0) return 255;
    float c = r - sqrtf(dx * dx + dy * dy) + 0.5f;
    if (c <= 0) return 0;
    if (c >= 1) return 255;
    return (int)(c * 255);
}

void gfx_fill_rrect(int x, int y, int w, int h, int r, uint32_t c) {
#ifdef GFX_GPU
    if (ON_GPU) { gpu_rrect(x, y, w, h, r, 0, c); return; }
#endif
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    int a = (int)COL_A(c);
    for (int j = y; j < y + h; j++) {
        if (j < g_cy0 || j >= g_cy1) continue;
        if (j >= y + r && j < y + h - r) {
            span(x, x + w, j, c);
            continue;
        }
        span(x + r, x + w - r, j, c);
        for (int i = x; i < x + r; i++) gfx_blend_px(i, j, c, rr_cov(i, j, x, y, w, h, r));
        for (int i = x + w - r; i < x + w; i++) gfx_blend_px(i, j, c, rr_cov(i, j, x, y, w, h, r));
    }
    (void)a;
}

void gfx_stroke_rrect(int x, int y, int w, int h, int r, int t, uint32_t c) {
#ifdef GFX_GPU
    if (ON_GPU) { gpu_rrect(x, y, w, h, r, t, c); return; }
#endif
    int ri = r - t > 0 ? r - t : 0;
    int band = r > t ? r : t;
    for (int j = y; j < y + h; j++) {
        if (j < g_cy0 || j >= g_cy1) continue;
        if (j >= y + band && j < y + h - band) {
            span(x, x + t, j, c);
            span(x + w - t, x + w, j, c);
            continue;
        }
        for (int i = x; i < x + w; i++) {
            // Straight top/bottom run between the corners is fully covered when inside the band.
            int cov = rr_cov(i, j, x, y, w, h, r) - rr_cov(i, j, x + t, y + t, w - 2 * t, h - 2 * t, ri);
            if (cov > 0) gfx_blend_px(i, j, c, cov);
        }
    }
}

void gfx_fill_circle(float cx, float cy, float r, uint32_t c) {
#ifdef GFX_GPU
    if (ON_GPU) { gpu_circle(cx, cy, r, 0, c); return; }
#endif
    int x0 = (int)floorf(cx - r - 1), x1 = (int)ceilf(cx + r + 1);
    int y0 = (int)floorf(cy - r - 1), y1 = (int)ceilf(cy + r + 1);
    clamp_rows(&y0, &y1);
    for (int j = y0; j < y1; j++) {
        for (int i = x0; i < x1; i++) {
            float dx = i + 0.5f - cx, dy = j + 0.5f - cy;
            float cov = r - sqrtf(dx * dx + dy * dy) + 0.5f;
            if (cov <= 0) continue;
            gfx_blend_px(i, j, c, cov >= 1 ? 255 : (int)(cov * 255));
        }
    }
}

void gfx_draw_image(const Image *img, int x, int y, int r, int alpha) {
    if (!img) return;
#ifdef GFX_GPU
    if (ON_GPU) { gpu_sprite_rounded((Image *)img, x, y, img->w / img->scale, img->h / img->scale, r, alpha); return; }
#endif
    for (int j = 0; j < img->h; j++) {
        int dy = y + j;
        if (dy < g_cy0 || dy >= g_cy1) continue;
        const uint32_t *srow = img->px + (size_t)j * img->w;
        uint32_t *drow = g_dst->px + (size_t)dy * g_dst->w;
        int corner_row = j < r || j >= img->h - r;
        int x0 = x < g_cx0 ? g_cx0 : x;
        int x1 = x + img->w > g_cx1 ? g_cx1 : x + img->w;
        for (int dx = x0; dx < x1; dx++) {
            int i = dx - x;
            int cov = 255;
            if (corner_row && (i < r || i >= img->w - r)) cov = rr_cov(i, j, 0, 0, img->w, img->h, r);
            int a = cov * alpha / 255;
            if (a >= 255) drow[dx] = srow[i] | 0xFF000000u;
            else if (a > 0) drow[dx] = blend(drow[dx], srow[i], a);
        }
    }
}

void gfx_vgradient(int x, int y, int w, int h, uint32_t top, uint32_t bot) {
#ifdef GFX_GPU
    if (ON_GPU) { gpu_vgradient(x, y, w, h, top, bot); return; }
#endif
    for (int j = 0; j < h; j++) {
        int t = h > 1 ? j * 256 / (h - 1) : 0;
        uint32_t c = 0;
        for (int sh = 0; sh < 32; sh += 8) {
            int a = (top >> sh) & 255, b = (bot >> sh) & 255;
            c |= (uint32_t)((a * (256 - t) + b * t) >> 8) << sh;
        }
        span(x, x + w, y + j, c);
    }
}

void gfx_stroke_circle(float cx, float cy, float r, float t, uint32_t c) {
#ifdef GFX_GPU
    if (ON_GPU) { gpu_circle(cx, cy, r, t, c); return; }
#endif
    float ro = r, ri = r - t;
    if (ri < 0) ri = 0;
    int y0 = (int)floorf(cy - ro - 1), y1 = (int)ceilf(cy + ro + 1);
    clamp_rows(&y0, &y1);
    for (int j = y0; j < y1; j++) {
        float dy = j + 0.5f - cy;
        float ho = ro + 1 > fabsf(dy) ? sqrtf((ro + 1) * (ro + 1) - dy * dy) : -1;
        if (ho < 0) continue;
        // Inner hole: pixels further than 1 px inside the inner edge are skipped.
        float hi = ri - 1 > fabsf(dy) ? sqrtf((ri - 1) * (ri - 1) - dy * dy) : -1;
        int xa = (int)floorf(cx - ho), xb = (int)ceilf(cx + ho);
        int ha = hi > 0 ? (int)ceilf(cx - hi) : xb, hb = hi > 0 ? (int)floorf(cx + hi) : xb;
        for (int i = xa; i < xb; i++) {
            if (i == ha) { i = hb; if (i >= xb) break; }
            float dx = i + 0.5f - cx, d = sqrtf(dx * dx + dy * dy);
            float cov = fminf(ro - d + 0.5f, d - ri + 0.5f);
            if (cov <= 0) continue;
            gfx_blend_px(i, j, c, cov >= 1 ? 255 : (int)(cov * 255));
        }
    }
}

void gfx_draw_image_part(const Image *img, int sx, int sy, int sw, int sh, int x, int y, int a_left, int a_right) {
    if (!img) return;
#ifdef GFX_GPU
    if (ON_GPU) { gpu_sprite_part((Image *)img, sx, sy, sw, sh, x, y, a_left, a_right); return; }
#endif
    int y0 = y, y1 = y + sh;
    if (y0 < g_cy0) y0 = g_cy0;
    if (y1 > g_cy1) y1 = g_cy1;
    for (int i = 0; i < sw; i++) {
        int dx = x + i;
        if (dx < g_cx0 || dx >= g_cx1 || sx + i < 0 || sx + i >= img->w) continue;
        int a = sw > 1 ? a_left + (a_right - a_left) * i / (sw - 1) : a_left;
        if (a <= 0) continue;
        for (int dy = y0; dy < y1; dy++) {
            int j = sy + dy - y;
            if (j < 0 || j >= img->h) continue;
            uint32_t *d = g_dst->px + (size_t)dy * g_dst->w + dx;
            uint32_t c = img->px[(size_t)j * img->w + sx + i];
            *d = a >= 255 ? c | 0xFF000000u : blend(*d, c, a);
        }
    }
}
