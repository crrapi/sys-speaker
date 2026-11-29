// SPDX-License-Identifier: MIT
// TrueType text on the gfx canvas via stb_truetype. On the Switch the font bytes come from
// the system's shared font service (pl), so the app draws with the console's own UI font.
#pragma once
#include <stdint.h>

#include "gfx.h"

typedef struct Font Font;

// data must stay valid for the font's lifetime (the pl shared memory does).
Font *font_load(const uint8_t *data);
// Codepoints missing from f are looked up in fallback (NintendoExt button glyphs).
void font_set_fallback(Font *f, Font *fallback);
// Text drawn with bold=1 uses this face instead of faux bold.
void font_set_bold_face(Font *f, Font *bold);
int font_has_glyph(Font *f, uint32_t cp);

// px is the em size in pixels. y is the TOP of the line box; returns the pen x after drawing.
int font_draw(Font *f, float px, int bold, int x, int y, const char *s, uint32_t color);
int font_width(Font *f, float px, int bold, const char *s);
int font_line_height(Font *f, float px);
// Draws s clipped to maxw with a trailing ellipsis.
void font_draw_fit(Font *f, float px, int bold, int x, int y, int maxw, const char *s, uint32_t color);
// Word-wraps into at most max_lines (0 = unlimited); the last line gets an ellipsis if cut.
// Returns the number of lines used. draw=0 only measures.
int font_draw_wrapped(Font *f, float px, int bold, int x, int y, int maxw, int line_h, int max_lines,
                      const char *s, uint32_t color, int draw);

// One laid-out line: n bytes from p; ellipsis set when the text was cut after it.
typedef struct {
    const char *p;
    int n, ellipsis;
} FontLine;
// Word-wraps s into at most max_lines lines (max 16). Returns the line count.
int font_wrap(Font *f, float px, int bold, int maxw, int max_lines, const char *s, FontLine *out);
// Draws one wrapped line (with its ellipsis) at x.
void font_draw_line(Font *f, float px, int bold, int x, int y, int maxw, const FontLine *ln, uint32_t color);
// Draws one wrapped line (with its ellipsis) centered on cx.
void font_draw_line_centered(Font *f, float px, int bold, int cx, int y, int maxw, const FontLine *ln, uint32_t color);
int font_line_width(Font *f, float px, int bold, const FontLine *ln);
// Renders text into a new transparent sprite (alpha = coverage), for scaled pop-in effects.
Image *font_render_sprite(Font *f, float px, int bold, const char *s, uint32_t color);

uint32_t utf8_next(const char **s);
// Glyph bitmaps (and text sprites) are rasterized at s pixels per logical pixel. Set it to the
// output scale before drawing; changing it flushes every thread's glyph cache on next use.
void font_set_raster_scale(float s);
float font_raster_scale(void);
