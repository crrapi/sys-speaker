// SPDX-License-Identifier: MIT
// Software 2D renderer on a 32-bit RGBA canvas (byte order R,G,B,A, the Switch
// framebuffer's PIXEL_FORMAT_RGBA_8888). Portable: no libnx in here.
#pragma once
#include <stdint.h>

#define SCREEN_W 1280
#define SCREEN_H 720

typedef struct {
    int w, h;
    uint32_t *px;
    float scale; // pixels per logical pixel (text sprites are rasterized at the output scale)
    int gpu;     // GPU texture slot + 1 once uploaded (GPU builds only), 0 before
} Image;

#define RGBA(r, g, b, a) ((uint32_t)(r) | ((uint32_t)(g) << 8) | ((uint32_t)(b) << 16) | ((uint32_t)(a) << 24))
#define RGB(r, g, b) RGBA(r, g, b, 255)
#define COL_A(c) ((c) >> 24)
#define WITH_ALPHA(c, a) (((c) & 0x00FFFFFFu) | ((uint32_t)(a) << 24))

Image *image_new(int w, int h);
void image_free(Image *img);
// Decode JPEG/PNG bytes into an Image (alpha forced to 255 for JPEG).
Image *image_decode(const uint8_t *data, int len);
// Bilinear resize that crops to fill the target aspect ratio (like CSS object-fit: cover).
Image *image_cover(const Image *src, int w, int h);
// Same, but keeps the source alpha channel (icons with transparency).
Image *image_cover_alpha(const Image *src, int w, int h);

void gfx_set_target(Image *target);
Image *gfx_get_target(void);
// True when the target is the GPU screen (Switch build with the deko3d backend), where
// pixels are not addressable and drawing turns into GPU quads.
int gfx_target_is_gpu(void);
// Offset added to everything drawn on the GPU screen.
void gfx_set_translate(float dx, float dy);
// Anti-aliased line with round caps, width w.
void gfx_line(float x0, float y0, float x1, float y1, float w, uint32_t c);
void gfx_set_clip(int x, int y, int w, int h);
void gfx_reset_clip(void);
// Limits this thread's drawing to rows [y0, y1); every clip is intersected with it. Lets
// several threads render bands of one frame in parallel. Per thread, like the target.
void gfx_set_band(int y0, int y1);
int gfx_rows_visible(int y0, int y1);

void gfx_clear(uint32_t c);
void gfx_blit_opaque(const Image *src, int x, int y);
void gfx_fill_rect(int x, int y, int w, int h, uint32_t c);
void gfx_fill_rrect(int x, int y, int w, int h, int r, uint32_t c);
void gfx_stroke_rrect(int x, int y, int w, int h, int r, int t, uint32_t c);
void gfx_fill_circle(float cx, float cy, float r, uint32_t c);
// Anti-aliased ring of thickness t whose outer radius is r; skips the hole.
void gfx_stroke_circle(float cx, float cy, float r, float t, uint32_t c);
// Image drawn at its own size with rounded corners and global alpha (0..255).
void gfx_draw_image(const Image *img, int x, int y, int r, int alpha);
// Region (sx, sy, sw, sh) of img drawn 1:1 at (x, y), alpha fading from a_left to a_right
// across it (images at scale 1 only on the CPU path).
void gfx_draw_image_part(const Image *img, int sx, int sy, int sw, int sh, int x, int y, int a_left, int a_right);
void gfx_vgradient(int x, int y, int w, int h, uint32_t top, uint32_t bottom);
// Coverage-weighted blend of one pixel, used by the font rasterizer.
void gfx_blend_px(int x, int y, uint32_t c, int cov);
// Image with a real alpha channel, blended at its own size with a global alpha (0..255).
void gfx_draw_sprite(const Image *img, int x, int y, int alpha);
// Sprite scaled by `scale` around its center (cx, cy), bilinear, with a global alpha.
void gfx_draw_sprite_scaled(const Image *img, float cx, float cy, float scale, int alpha);
// Mask mode: drawing into a transparent target writes color + max(alpha) instead of blending
// onto an opaque surface. Used to render text into sprites.
void gfx_set_mask_mode(int on);
// Fill with rgb at alpha 0, so bilinear scaling of a text sprite has no dark fringe.
void gfx_clear_transparent(uint32_t rgb);
