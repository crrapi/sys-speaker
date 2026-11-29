// SPDX-License-Identifier: MIT
// deko3d backend for the screen (Switch only, built with GFX_GPU). The app still draws in
// 1280x720 logical pixels through gfx.c and font.c; when the target is gpu_screen() those
// calls become quads here, rendered at 1920x1080 docked and 1280x720 handheld. Shapes are
// signed-distance quads, text comes from a glyph atlas, sprites are uploaded on first use.
#pragma once
#include <stdint.h>

#include "gfx.h"

Image *gpu_screen(void);
int gpu_init(void);
void gpu_exit(void);
// Output pixels per logical pixel (1.5 docked, 1 handheld).
float gpu_scale(void);
// Follows dock/undock. Returns 1 when the output scale changed.
int gpu_update_mode(void);
void gpu_begin_frame(void);
void gpu_end_frame(void);

void gpu_set_translate(float dx, float dy);
// Rounded rect with corner radius r; t > 0 strokes it with that thickness instead of filling.
void gpu_rrect(float x, float y, float w, float h, float r, float t, uint32_t c);
void gpu_circle(float cx, float cy, float r, float t, uint32_t c);
void gpu_line(float x0, float y0, float x1, float y1, float w, uint32_t c);
void gpu_sprite(Image *img, float x, float y, float w, float h, int alpha);
// Sprite masked to a rounded rect with corner radius r (logical pixels).
void gpu_sprite_rounded(Image *img, float x, float y, float w, float h, float r, int alpha);
// The logical-pixel region (sx, sy, sw, sh) of img drawn 1:1 at (x, y), its alpha fading
// linearly from a_left at the left edge to a_right at the right edge.
void gpu_sprite_part(Image *img, float sx, float sy, float sw, float sh, float x, float y, int a_left, int a_right);
void gpu_vgradient(float x, float y, float w, float h, uint32_t top, uint32_t bot);
// Scissor in logical pixels; everything drawn after it is clipped to the rect.
void gpu_set_clip(float x, float y, float w, float h);
// One glyph bitmap (8-bit coverage, w x h at rs pixels per logical pixel) with its top-left
// at logical (x, y). ax/ay/gen cache its atlas position across frames.
void gpu_glyph(const uint8_t *bmp, int w, int h, float x, float y, float rs, int *ax, int *ay, int *gen, uint32_t c);
// Frees an Image's texture after the GPU is done with it. Safe from any thread.
void gpu_release(Image *img);
