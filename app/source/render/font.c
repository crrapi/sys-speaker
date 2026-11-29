// SPDX-License-Identifier: MIT
#include "font.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gfx.h"
#include "vendor/stb_truetype.h"
#ifdef GFX_GPU
#include "gpu.h"
#endif

struct Font {
    stbtt_fontinfo info;
    Font *fallback;
    Font *bold_face; // real bold weight; without one, bold is faked by smearing
    int ascent, descent, gap; // font units
};

typedef struct {
    Font *f;
    uint32_t cp;
    int size_q; // px * 4
    int bold;
    int used;
    Font *src; // font the glyph was found in (f or its fallback)
    int glyph;
    int w, h, xoff, yoff; // bitmap box, in raster pixels (logical * rs)
    float adv;            // logical pixels
    float rs;             // raster scale the bitmap was made at
    uint8_t *bmp;
    int ax, ay, atlas_gen; // GPU atlas position (GPU builds)
} Glyph;

#define CACHE_SIZE 4096
// One glyph cache per thread, so render threads never share mutable state.
typedef struct {
    Glyph slot[CACHE_SIZE];
    int count;
    float rs; // raster scale the cached bitmaps were made at
} GlyphCache;
static __thread GlyphCache *t_cache;
// Bitmaps are rasterized at this many pixels per logical pixel, so text stays sharp when the
// output is bigger than the 1280x720 layout (1080p on the GPU backend).
static float g_raster = 1;

void font_set_raster_scale(float s) { g_raster = s; }
float font_raster_scale(void) { return g_raster; }
#define g_cache (t_cache->slot)
#define g_cache_count (t_cache->count)

Font *font_load(const uint8_t *data) {
    Font *f = calloc(1, sizeof(Font));
    if (!f) return NULL;
    if (!stbtt_InitFont(&f->info, data, stbtt_GetFontOffsetForIndex(data, 0))) {
        free(f);
        return NULL;
    }
    stbtt_GetFontVMetrics(&f->info, &f->ascent, &f->descent, &f->gap);
    return f;
}

void font_set_fallback(Font *f, Font *fallback) { f->fallback = fallback; }
void font_set_bold_face(Font *f, Font *bold) { f->bold_face = bold; }

// Walks the fallback chain; returns the font holding cp (or NULL) and its glyph index.
static Font *find_glyph(Font *f, uint32_t cp, int *gi) {
    for (int depth = 0; f && depth < 4; f = f->fallback, depth++) {
        int g = stbtt_FindGlyphIndex(&f->info, (int)cp);
        if (g) { *gi = g; return f; }
    }
    *gi = 0;
    return NULL;
}

int font_has_glyph(Font *f, uint32_t cp) {
    int gi;
    return find_glyph(f, cp, &gi) != NULL;
}

uint32_t utf8_next(const char **s) {
    const unsigned char *p = (const unsigned char *)*s;
    uint32_t c = *p;
    int n = 0;
    if (c < 0x80) n = 1;
    else if ((c >> 5) == 6 && (p[1] & 0xC0) == 0x80) { c = ((c & 31) << 6) | (p[1] & 63); n = 2; }
    else if ((c >> 4) == 14 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
        c = ((c & 15) << 12) | ((p[1] & 63) << 6) | (p[2] & 63); n = 3;
    } else if ((c >> 3) == 30 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80 && (p[3] & 0xC0) == 0x80) {
        c = ((c & 7) << 18) | ((p[1] & 63) << 12) | ((p[2] & 63) << 6) | (p[3] & 63); n = 4;
    } else { c = 0xFFFD; n = 1; }
    *s += n;
    return c;
}

static void cache_clear(void) {
    if (!t_cache) return;
    for (int i = 0; i < CACHE_SIZE; i++) {
        free(g_cache[i].bmp);
        g_cache[i].bmp = NULL;
        g_cache[i].used = 0;
    }
    g_cache_count = 0;
}

static Glyph *glyph_get(Font *f, float px, int bold, uint32_t cp) {
    if (!t_cache) {
        t_cache = calloc(1, sizeof(GlyphCache));
        t_cache->rs = g_raster;
    }
    if (t_cache->rs != g_raster) {
        cache_clear();
        t_cache->rs = g_raster;
    }
    int size_q = (int)(px * 4);
    uint32_t hsh = (cp * 2654435761u) ^ ((uint32_t)size_q * 40503u) ^ (uint32_t)bold ^ (uint32_t)(uintptr_t)f;
    int idx = (int)(hsh & (CACHE_SIZE - 1));
    for (int probe = 0; probe < CACHE_SIZE; probe++) {
        Glyph *g = &g_cache[(idx + probe) & (CACHE_SIZE - 1)];
        if (!g->used) break;
        if (g->f == f && g->cp == cp && g->size_q == size_q && g->bold == bold) return g;
    }
    if (g_cache_count > CACHE_SIZE * 3 / 4) cache_clear();
    Glyph *g = NULL;
    for (int probe = 0; probe < CACHE_SIZE; probe++) {
        g = &g_cache[(idx + probe) & (CACHE_SIZE - 1)];
        if (!g->used) break;
    }
    memset(g, 0, sizeof(*g));
    g->used = 1;
    g->f = f;
    g->cp = cp;
    g->size_q = size_q;
    g->bold = bold;
    g_cache_count++;

    int gi;
    Font *src = find_glyph(f, cp, &gi);
    if (!src) src = f;
    g->src = src;
    g->glyph = gi;
    // Layout metrics stay in logical pixels; the bitmap is made at rs times that size.
    float rs = t_cache->rs;
    float scale = stbtt_ScaleForMappingEmToPixels(&src->info, px), rscale = scale * rs;
    int adv, lsb, x0, y0, x1, y1;
    stbtt_GetGlyphHMetrics(&src->info, gi, &adv, &lsb);
    stbtt_GetGlyphBitmapBox(&src->info, gi, rscale, rscale, &x0, &y0, &x1, &y1);
    int extra_l = bold ? (px >= 33 ? (int)(px / 22 + 0.5f) : 1) : 0;
    int extra = rs == 1 ? extra_l : (int)(extra_l * rs + 0.5f);
    g->adv = adv * scale + extra_l;
    g->rs = rs;
    g->xoff = x0;
    g->yoff = y0;
    int w = x1 - x0, h = y1 - y0;
    if (w > 0 && h > 0) {
        uint8_t *bmp = calloc((size_t)w * h, 1);
        stbtt_MakeGlyphBitmap(&src->info, bmp, w, h, w, rscale, rscale, gi);
        if (extra) {
            // Faux bold: smear coverage right by `extra` pixels. The shared font has one weight.
            int nw = w + extra;
            uint8_t *b2 = calloc((size_t)nw * h, 1);
            for (int y = 0; y < h; y++) {
                for (int x = 0; x < nw; x++) {
                    int m = 0;
                    for (int k = 0; k <= extra; k++) {
                        int sx = x - k;
                        if (sx >= 0 && sx < w && bmp[y * w + sx] > m) m = bmp[y * w + sx];
                    }
                    b2[y * nw + x] = (uint8_t)m;
                }
            }
            free(bmp);
            bmp = b2;
            w = nw;
        }
        g->bmp = bmp;
        g->w = w;
        g->h = h;
    }
    return g;
}

int font_line_height(Font *f, float px) {
    float scale = stbtt_ScaleForMappingEmToPixels(&f->info, px);
    return (int)ceilf((f->ascent - f->descent + f->gap) * scale);
}

// Lays out n bytes of s; draws when draw is set. Returns the advance width.
static int run(Font *f, float px, int bold, int x, int y, const char *s, int n, uint32_t color, int draw) {
    if (bold && f->bold_face) { f = f->bold_face; bold = 0; }
    float scale = stbtt_ScaleForMappingEmToPixels(&f->info, px);
    int baseline = y + (int)roundf(f->ascent * scale);
    float pen = (float)x;
    const char *end = s + n;
    Glyph *prev = NULL;
    while (s < end && *s) {
        uint32_t cp = utf8_next(&s);
        if (cp == '\n') continue;
        Glyph *g = glyph_get(f, px, bold, cp);
        if (prev && prev->src == g->src && g->src == f)
            pen += stbtt_GetGlyphKernAdvance(&f->info, prev->glyph, g->glyph) * scale;
        if (draw && g->bmp) {
            // Raster-pixel position; the target is drawn at the same density (rs).
            float rs = g->rs;
            int gx = (int)roundf(pen * rs) + g->xoff, gy = (int)roundf(baseline * rs) + g->yoff;
#ifdef GFX_GPU
            if (gfx_target_is_gpu()) gpu_glyph(g->bmp, g->w, g->h, gx / rs, gy / rs, rs, &g->ax, &g->ay, &g->atlas_gen, color);
            else
#endif
            if (gfx_rows_visible(gy, gy + g->h)) {
                for (int j = 0; j < g->h; j++) {
                    const uint8_t *row = g->bmp + j * g->w;
                    for (int i = 0; i < g->w; i++)
                        if (row[i]) gfx_blend_px(gx + i, gy + j, color, row[i]);
                }
            }
        }
        pen += g->adv;
        prev = g;
    }
    return (int)roundf(pen) - x;
}

int font_draw(Font *f, float px, int bold, int x, int y, const char *s, uint32_t color) {
    return x + run(f, px, bold, x, y, s, (int)strlen(s), color, 1);
}

int font_width(Font *f, float px, int bold, const char *s) {
    return run(f, px, bold, 0, 0, s, (int)strlen(s), 0, 0);
}

static const char *ellipsis(Font *f) { return font_has_glyph(f, 0x2026) ? "\xE2\x80\xA6" : "..."; }

// Draws s[0..n) + an ellipsis so that the total fits maxw.
static void draw_cut(Font *f, float px, int bold, int x, int y, int maxw, const char *s, int n, uint32_t color, int force_ellipsis) {
    const char *el = ellipsis(f);
    if (!force_ellipsis && run(f, px, bold, 0, 0, s, n, 0, 0) <= maxw) {
        run(f, px, bold, x, y, s, n, color, 1);
        return;
    }
    int ew = font_width(f, px, bold, el);
    int cut = n;
    while (cut > 0 && run(f, px, bold, 0, 0, s, cut, 0, 0) + ew > maxw) {
        cut--;
        while (cut > 0 && ((unsigned char)s[cut] & 0xC0) == 0x80) cut--; // stay on a UTF-8 boundary
    }
    while (cut > 0 && s[cut - 1] == ' ') cut--;
    int w = run(f, px, bold, x, y, s, cut, color, 1);
    font_draw(f, px, bold, x + w, y, el, color);
}

void font_draw_fit(Font *f, float px, int bold, int x, int y, int maxw, const char *s, uint32_t color) {
    draw_cut(f, px, bold, x, y, maxw, s, (int)strlen(s), color, 0);
}

int font_draw_wrapped(Font *f, float px, int bold, int x, int y, int maxw, int line_h, int max_lines,
                      const char *s, uint32_t color, int draw) {
    FontLine lines[16];
    int n = font_wrap(f, px, bold, maxw, max_lines ? max_lines : 16, s, lines);
    for (int i = 0; draw && i < n; i++)
        draw_cut(f, px, bold, x, y + i * line_h, maxw, lines[i].p, lines[i].n, color, lines[i].ellipsis);
    return n;
}

int font_line_width(Font *f, float px, int bold, const FontLine *ln) {
    int w = run(f, px, bold, 0, 0, ln->p, ln->n, 0, 0);
    return ln->ellipsis ? w + font_width(f, px, bold, ellipsis(f)) : w;
}

void font_draw_line(Font *f, float px, int bold, int x, int y, int maxw, const FontLine *ln, uint32_t color) {
    draw_cut(f, px, bold, x, y, maxw, ln->p, ln->n, color, ln->ellipsis);
}

void font_draw_line_centered(Font *f, float px, int bold, int cx, int y, int maxw, const FontLine *ln, uint32_t color) {
    int w = font_line_width(f, px, bold, ln);
    if (w > maxw) w = maxw;
    draw_cut(f, px, bold, cx - w / 2, y, maxw, ln->p, ln->n, color, ln->ellipsis);
}

Image *font_render_sprite(Font *f, float px, int bold, const char *s, uint32_t color) {
    // Made at the raster scale so it stays sharp on a bigger output; scale records that.
    float rs = g_raster;
    int w = (int)ceilf((font_width(f, px, bold, s) + 8) * rs), h = (int)ceilf((font_line_height(f, px) + 8) * rs);
    Image *img = image_new(w, h);
    if (!img) return NULL;
    img->scale = rs;
    Image *prev = gfx_get_target();
    gfx_set_target(img);
    gfx_clear_transparent(color);
    gfx_set_mask_mode(1);
    font_draw(f, px, bold, 4, 4, s, color);
    gfx_set_mask_mode(0);
    if (prev) gfx_set_target(prev);
    return img;
}

int font_wrap(Font *f, float px, int bold, int maxw, int max_lines, const char *s, FontLine *out) {
    int lines = 0;
    const char *p = s;
    if (max_lines > 16) max_lines = 16;
    while (*p) {
        while (*p == ' ') p++;
        if (!*p) break;
        const char *fit_end = NULL, *q = p;
        for (;;) {
            const char *w = q;
            while (*w && *w != ' ' && *w != '\n') w++;
            if (run(f, px, bold, 0, 0, p, (int)(w - p), 0, 0) > maxw) break;
            fit_end = w;
            if (*w != ' ') break;
            q = w + 1;
        }
        if (!fit_end) {
            // One word wider than the line: break it by characters.
            const char *c = p;
            fit_end = p;
            while (*c && *c != ' ' && *c != '\n') {
                const char *nx = c;
                utf8_next(&nx);
                if (run(f, px, bold, 0, 0, p, (int)(nx - p), 0, 0) > maxw) break;
                fit_end = c = nx;
            }
            if (fit_end == p) utf8_next(&fit_end);
        }
        const char *rest = fit_end;
        while (*rest == ' ') rest++;
        int last = lines == max_lines - 1 && *rest && *rest != '\n';
        out[lines].p = p;
        out[lines].n = (int)(fit_end - p);
        out[lines].ellipsis = last;
        lines++;
        p = fit_end;
        if (*p == '\n') p++;
        if (last || lines >= max_lines) break;
    }
    return lines;
}
