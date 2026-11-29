// SPDX-License-Identifier: MIT
#include "ui.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define C_BG       RGB(18, 18, 20)
#define C_SURFACE  RGB(28, 28, 31)
#define C_RAISED   RGB(40, 41, 45)
#define C_DIVIDER  RGB(44, 45, 49)
#define C_TEXT     RGB(236, 236, 239)
#define C_TEXT_2   RGB(160, 162, 170)
#define C_TEXT_3   RGB(108, 110, 118)
#define C_OFF      RGB(64, 65, 71)
#define C_ACCENT   RGB(82, 156, 255)
#define C_OK       RGB(64, 200, 130)
#define C_WARN     RGB(236, 170, 60)
#define C_ERR      RGB(236, 88, 88)

#define EDGE       64
#define TOP_H      88
#define FOOT_Y     648
#define BODY_Y     (TOP_H + 32)

#define SIDE_X     EDGE
#define SIDE_W     380
#define PANEL_X    (SIDE_X + SIDE_W + 48)
#define PANEL_W    (SCREEN_W - EDGE - PANEL_X)
#define PAD        24
#define ROW_H      80
#define ROW_Y0     (BODY_Y + 8)
#define PANEL_H    (ROW_COUNT * ROW_H + 16)

// NintendoExt button glyphs
#define GLYPH_A "\xEE\x83\xA0"
#define GLYPH_X "\xEE\x83\xA2"

#define DOT "  \xC2\xB7  "

static const char *const k_row_title[ROW_COUNT] = {
    "Speakers while docked", "Speaker volume", "Dock delay", "Start at boot", "Event log", "Module",
};
static const char *const k_row_sub[ROW_COUNT] = {
    "Keep audio on the console when it is in the dock.",
    "Set each time the console docks.",
    "Time the system needs to finish its own switch to HDMI.",
    "Load sys-speaker when the console starts.",
    "Keep a record of dock events on the SD card.",
    "",
};

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

static uint32_t mix(uint32_t a, uint32_t b, float t) {
    t = clampf(t, 0, 1);
    uint32_t out = 0;
    for (int sh = 0; sh < 32; sh += 8) {
        float x = ((a >> sh) & 255) * (1 - t) + ((b >> sh) & 255) * t;
        out |= (uint32_t)(x + 0.5f) << sh;
    }
    return out;
}

static const char *out_name(int out) {
    switch (out) {
        case OUT_SPEAKER:   return "Console speakers";
        case OUT_TV:        return "TV";
        case OUT_HEADPHONE: return "Headphones";
        case OUT_USB:       return "USB audio";
        case OUT_BLUETOOTH: return "Bluetooth audio";
        default:            return "No output";
    }
}

static void text_right(Font *f, float px, int bold, int xr, int y, const char *s, uint32_t c) {
    font_draw(f, px, bold, xr - font_width(f, px, bold, s), y, s, c);
}

static void label(Ui *u, int x, int y, const char *s) { font_draw(u->read, 15, 0, x, y, s, C_TEXT_3); }

static void status_dot(int x, int y, uint32_t c) { gfx_fill_circle(x, y, 5, c); }

static void format_age(char *b, size_t n, double sec) {
    if (sec < 0) sec = 0;
    if (sec < 10) snprintf(b, n, "now");
    else if (sec < 60) snprintf(b, n, "%d s ago", (int)sec);
    else if (sec < 3600) snprintf(b, n, "%d min ago", (int)(sec / 60));
    else snprintf(b, n, "%d h ago", (int)(sec / 3600));
}

// "[  12.345] Docked, ..." -> message + "3 min ago"
static void parse_event(const Ui *u, const char *line, char *msg, size_t mn, char *age, size_t an) {
    double at = 0;
    int skip = 0;
    age[0] = 0;
    if (sscanf(line, " [%lf] %n", &at, &skip) == 1 && skip > 0) {
        snprintf(msg, mn, "%s", line + skip);
        if (u->st.uptime_s > 0) format_age(age, an, u->st.uptime_s - at);
    } else {
        snprintf(msg, mn, "%s", line);
    }
    if (msg[0] >= 'a' && msg[0] <= 'z') msg[0] -= 32;
}

void ui_init(Ui *u, Font *font, Font *read, const char *version) {
    memset(u, 0, sizeof *u);
    u->font = font;
    u->read = read ? read : font;
    u->version = version;
    config_defaults(&u->cfg);
    u->sel_y = ROW_Y0;
}

void ui_toast(Ui *u, const char *msg, int ok) {
    snprintf(u->toast, sizeof u->toast, "%s", msg);
    u->toast_t = 2.4f;
    u->toast_ok = ok;
}

static uint32_t repeat_buttons(Ui *u, const Input *in, float dt) {
    const uint32_t dirs = BTN_UP | BTN_DOWN | BTN_LEFT | BTN_RIGHT;
    uint32_t out = in->down;
    uint32_t held = in->held & dirs;
    if (in->down & dirs) {
        u->repeat_btn = in->down & dirs;
        u->repeat_t = 0.34f;
    } else if (held && (held & u->repeat_btn)) {
        u->repeat_t -= dt;
        if (u->repeat_t <= 0) {
            out |= u->repeat_btn & held;
            u->repeat_t = 0.07f;
        }
    } else {
        u->repeat_btn = 0;
    }
    return out;
}

// -1 is "keep"
static int vol_max(const Ui *u) { return u->st.vol_max > 0 ? u->st.vol_max : 15; }

static uint32_t adjust(Ui *u, int row, int dir) {
    Config *c = &u->cfg;
    switch (row) {
        case ROW_VOLUME: {
            int v = c->volume + dir;
            if (v < CONFIG_VOLUME_KEEP || v > vol_max(u)) return 0;
            c->volume = v;
            return ACT_SAVE | ACT_APPLY_VOL;
        }
        case ROW_DELAY: {
            int v = (int)c->settle_ms + dir * 250;
            if (v < 0 || v > 5000) return 0;
            c->settle_ms = (uint32_t)v;
            return ACT_SAVE;
        }
        default:
            return 0;
    }
}

static uint32_t activate(Ui *u, int row) {
    Config *c = &u->cfg;
    switch (row) {
        case ROW_ENABLED:
            c->enabled = !c->enabled;
            return ACT_SAVE | ACT_APPLY_ROUTE;
        case ROW_AUTOSTART:
            u->autostart = !u->autostart;
            return ACT_AUTOSTART;
        case ROW_LOG:
            c->log = !c->log;
            return ACT_SAVE;
        case ROW_MODULE:
            return u->st.running ? ACT_STOP : ACT_START;
        case ROW_VOLUME:
            return adjust(u, row, c->volume >= vol_max(u) ? -(vol_max(u) + 1) : 1);
        case ROW_DELAY:
            return adjust(u, row, c->settle_ms >= 5000 ? -20 : 1);
        default:
            return 0;
    }
}

#define SLIDER_W 200
static int slider_x(void) { return PANEL_X + PANEL_W - PAD - 18 - SLIDER_W; }

uint32_t ui_update(Ui *u, const Input *in, float dt) {
    u->t += dt;
    u->toast_t = fmaxf(0, u->toast_t - dt);
    uint32_t b = repeat_buttons(u, in, dt);
    uint32_t act = 0;

    // tap = select + A. tapping the slider sets the volume directly
    if (!in->touching && u->touch_prev) {
        for (int i = 0; i < u->nhits; i++) {
            HitRect *h = &u->hits[i];
            if (in->tx < h->x || in->tx >= h->x + h->w || in->ty < h->y || in->ty >= h->y + h->h) continue;
            if (h->row < 0) {
                b |= h->btn;
            } else if (h->row == ROW_VOLUME && in->tx >= slider_x() - 20) {
                u->sel = h->row;
                float f = clampf((float)(in->tx - slider_x()) / SLIDER_W, 0, 1);
                u->cfg.volume = (int32_t)lroundf(f * vol_max(u));
                act |= ACT_SAVE | ACT_APPLY_VOL;
            } else {
                u->sel = h->row;
                b |= BTN_A;
            }
            break;
        }
    }
    u->touch_prev = in->touching;

    if (b & BTN_PLUS) act |= ACT_EXIT;
    if (b & BTN_DOWN) u->sel = (u->sel + 1) % ROW_COUNT;
    if (b & BTN_UP) u->sel = (u->sel + ROW_COUNT - 1) % ROW_COUNT;
    if (b & BTN_RIGHT) act |= adjust(u, u->sel, 1);
    if (b & BTN_LEFT) act |= adjust(u, u->sel, -1);
    if (b & BTN_A) act |= activate(u, u->sel);
    if (b & BTN_X) act |= ACT_RESTART;

    float k = 1 - expf(-dt * 16);
    u->sel_y += (ROW_Y0 + u->sel * ROW_H - u->sel_y) * k;
    int on[ROW_COUNT] = {u->cfg.enabled, 0, 0, u->autostart, u->cfg.log, u->st.running};
    for (int i = 0; i < ROW_COUNT; i++) u->knob[i] += ((float)on[i] - u->knob[i]) * k;
    float vol = u->cfg.volume < 0 ? 0 : (float)u->cfg.volume / vol_max(u);
    u->s_vol += (vol - u->s_vol) * k;
    return act;
}

static void draw_title_bar(Ui *u) {
    const Status *s = &u->st;
    int tx = font_draw(u->font, 30, 1, EDGE, 26, "sys-speaker", C_TEXT);
    font_draw(u->read, 19, 0, tx + 12, 35, u->version, C_TEXT_3);

    char line[160];
    int n = 0;
    line[0] = 0;
    if (s->docked >= 0) n += snprintf(line + n, sizeof line - n, "%s", s->docked ? "Docked" : "Handheld");
    if (!isnan(s->soc_c)) n += snprintf(line + n, sizeof line - n, "%s%.0f\xC2\xB0" "C", n ? DOT : "", s->soc_c);
    if (!isnan(s->batt_pct)) n += snprintf(line + n, sizeof line - n, "%s%.0f%%%s", n ? DOT : "", s->batt_pct, s->charging ? " charging" : "");
    text_right(u->read, 19, 0, SCREEN_W - EDGE, 32, line, C_TEXT_2);

    gfx_fill_rect(EDGE / 2, TOP_H, SCREEN_W - EDGE, 1, C_DIVIDER);
}

static int has_glyph(Ui *u, const char *glyph) {
    const char *p = glyph;
    return font_has_glyph(u->font, utf8_next(&p));
}

// use the system glyph if we have it, otherwise draw one
static int button_badge(Ui *u, int x, int y, const char *glyph, const char *letter, int draw) {
    if (glyph && has_glyph(u, glyph)) {
        if (!draw) return font_width(u->font, 26, 0, glyph);
        return font_draw(u->font, 26, 0, x, y - 4, glyph, C_TEXT) - x;
    }
    if (!draw) return 24;
    uint32_t ink = C_BG;
    if (!strcmp(letter, "DPAD")) {
        gfx_fill_rrect(x + 8, y, 8, 24, 2, C_TEXT);
        gfx_fill_rrect(x, y + 8, 24, 8, 2, C_TEXT);
        gfx_fill_circle(x + 12, y + 12, 2.5f, ink);
        return 24;
    }
    gfx_fill_circle(x + 12, y + 12, 12, C_TEXT);
    if (!strcmp(letter, "+")) {
        gfx_fill_rrect(x + 10, y + 5, 4, 14, 1, ink);
        gfx_fill_rrect(x + 5, y + 10, 14, 4, 1, ink);
    } else {
        font_draw(u->font, 15, 1, x + 12 - font_width(u->font, 15, 1, letter) / 2, y + 2, letter, ink);
    }
    return 24;
}

static void hint(Ui *u, int *x, int y, const char *glyph, const char *letter, const char *text, uint32_t btn) {
    int right = *x;
    *x -= font_width(u->read, 19, 0, text);
    font_draw(u->read, 19, 0, *x, y - 1, text, C_TEXT);
    *x -= 10 + button_badge(u, 0, 0, glyph, letter, 0);
    button_badge(u, *x, y, glyph, letter, 1);
    if (btn && u->nhits < 24) u->hits[u->nhits++] = (HitRect){*x - 12, y - 16, right - *x + 24, 56, -1, btn};
    *x -= 36;
}

static void draw_footer(Ui *u) {
    gfx_fill_rect(EDGE / 2, FOOT_Y, SCREEN_W - EDGE, 1, C_DIVIDER);
    int y = FOOT_Y + 24;

    if (u->toast_t > 0) {
        float a = clampf(u->toast_t / 0.3f, 0, 1);
        status_dot(EDGE + 5, y + 12, mix(C_BG, u->toast_ok ? C_OK : C_ERR, a));
        font_draw_fit(u->read, 19, 0, EDGE + 20, y - 1, 520, u->toast, mix(C_BG, C_TEXT, a));
    }

    int x = SCREEN_W - EDGE;
    hint(u, &x, y, NULL, "+", "Exit", BTN_PLUS);
    hint(u, &x, y, GLYPH_X, "X", "Restart module", BTN_X);
    int value_row = u->sel == ROW_VOLUME || u->sel == ROW_DELAY;
    const char *a = value_row ? "Step" : u->sel == ROW_MODULE ? (u->st.running ? "Stop" : "Start") : "Toggle";
    hint(u, &x, y, GLYPH_A, "A", a, BTN_A);
    if (value_row) hint(u, &x, y, NULL, "DPAD", "Adjust", 0);
}

static void fact(Ui *u, int y, const char *key, const char *value, uint32_t dot) {
    font_draw(u->read, 19, 0, SIDE_X, y, key, C_TEXT_2);
    int xr = SIDE_X + SIDE_W;
    text_right(u->read, 19, 0, xr, y, value, C_TEXT);
    if (dot) status_dot(xr - font_width(u->read, 19, 0, value) - 14, y + 12, dot);
}

static void draw_side(Ui *u) {
    const Status *s = &u->st;
    int y = BODY_Y + 8;

    label(u, SIDE_X, y, "PLAYING THROUGH");
    const char *out = s->samples ? out_name(s->out_default) : "Reading\xE2\x80\xA6";
    font_draw(u->font, 34, 1, SIDE_X, y + 26, out, C_TEXT);

    int held = s->running && u->cfg.enabled && s->docked == 1 && s->out_default == OUT_SPEAKER;
    const char *why = !s->samples      ? ""
                      : held           ? "sys-speaker is holding the output."
                      : s->docked == 1 ? "The system's own choice while docked."
                                       : "Handheld. Nothing to do until you dock.";
    font_draw(u->read, 18, 0, SIDE_X, y + 76, why, C_TEXT_2);

    y += 136;
    char b[48];
    int max = s->vol_max > 0 ? s->vol_max : 15;
    if (s->vol_speaker >= 0) snprintf(b, sizeof b, s->speaker_muted ? "Muted" : "%d of %d", s->vol_speaker, max);
    else snprintf(b, sizeof b, "Unknown");
    fact(u, y, "Speaker volume", b, 0);
    if (s->vol_headphone >= 0) snprintf(b, sizeof b, "%d of %d", s->vol_headphone, max);
    else snprintf(b, sizeof b, "Unknown");
    fact(u, y + 40, "Headphone volume", b, 0);
    const char *mod = !s->installed ? "Not installed" : s->running ? "Running" : "Stopped";
    fact(u, y + 80, "Module", mod, !s->installed ? C_ERR : s->running ? C_OK : C_WARN);

    // newest first
    y += 152;
    label(u, SIDE_X, y, "RECENT EVENTS");
    y += 30;
    if (s->nlog == 0) {
        font_draw_wrapped(u->read, 18, 0, SIDE_X, y, SIDE_W, 26, 2,
                          u->cfg.log ? "None yet. Dock the console to see one." : "Turn on the event log to see dock events here.",
                          C_TEXT_3, 1);
        return;
    }
    int show = s->nlog < 4 ? s->nlog : 4;
    for (int i = 0; i < show; i++) {
        char msg[120], age[24];
        parse_event(u, s->log[s->nlog - 1 - i], msg, sizeof msg, age, sizeof age);
        int ly = y + i * 34;
        int aw = age[0] ? font_width(u->read, 17, 0, age) + 16 : 0;
        font_draw_fit(u->read, 18, 0, SIDE_X, ly, SIDE_W - aw, msg, i == 0 ? C_TEXT : C_TEXT_2);
        if (age[0]) text_right(u->read, 17, 0, SIDE_X + SIDE_W, ly + 1, age, C_TEXT_3);
    }
}

static void toggle(int x, int y, float k) {
    gfx_fill_rrect(x, y, 52, 30, 15, mix(C_OFF, C_ACCENT, k));
    gfx_fill_circle(x + 15 + 22 * k, y + 15, 11, C_TEXT);
}

static void slider(Ui *u, int x, int y, float frac, int keep) {
    gfx_fill_rrect(x, y - 2, SLIDER_W, 4, 2, C_OFF);
    if (keep) return;
    int fw = (int)(SLIDER_W * frac);
    if (fw > 0) gfx_fill_rrect(x, y - 2, fw < 4 ? 4 : fw, 4, 2, C_ACCENT);
    gfx_fill_circle(x + SLIDER_W * frac, y, 10, C_TEXT);
    (void)u;
}

static void draw_panel(Ui *u) {
    const Status *s = &u->st;
    const Config *c = &u->cfg;
    gfx_fill_rrect(PANEL_X, BODY_Y, PANEL_W, PANEL_H, 16, C_SURFACE);

    // big obvious focus, you're usually across the room when docked
    int fy = (int)lroundf(u->sel_y);
    gfx_fill_rrect(PANEL_X + 8, fy, PANEL_W - 16, ROW_H - 4, 12, C_RAISED);
    float glow = 0.75f + 0.25f * sinf(u->t * 3.0f);
    gfx_stroke_rrect(PANEL_X + 8, fy, PANEL_W - 16, ROW_H - 4, 12, 3, mix(C_RAISED, C_ACCENT, glow));

    int lx = PANEL_X + PAD + 8, rx = PANEL_X + PANEL_W - PAD - 8;
    for (int r = 0; r < ROW_COUNT; r++) {
        int ry = ROW_Y0 + r * ROW_H;
        int cy = ry + (ROW_H - 4) / 2;
        if (r > 0 && r != u->sel && r - 1 != u->sel) gfx_fill_rect(lx, ry - 2, PANEL_W - 2 * PAD - 16, 1, C_DIVIDER);

        font_draw(u->read, 22, 0, lx, ry + 12, k_row_title[r], C_TEXT);

        char sub[96], val[32];
        const char *sub_s = k_row_sub[r];
        if (r == ROW_MODULE) {
            if (!s->installed) snprintf(sub, sizeof sub, "Not found in /atmosphere/contents.");
            else if (s->running) snprintf(sub, sizeof sub, "Running as process %llu.", (unsigned long long)s->pid);
            else snprintf(sub, sizeof sub, "Installed, not running.");
            sub_s = sub;
        }
        int sub_w = r == ROW_VOLUME ? slider_x() - lx - 72 : PANEL_W - 2 * PAD - 150;
        font_draw_fit(u->read, 17, 0, lx, ry + 43, sub_w, sub_s, C_TEXT_2);

        switch (r) {
            case ROW_ENABLED:
            case ROW_AUTOSTART:
            case ROW_LOG:
                toggle(rx - 52, cy - 15, u->knob[r]);
                break;
            case ROW_VOLUME: {
                int keep = c->volume == CONFIG_VOLUME_KEEP;
                if (keep) snprintf(val, sizeof val, "Keep");
                else snprintf(val, sizeof val, "%d", (int)c->volume);
                slider(u, slider_x(), cy, u->s_vol, keep);
                text_right(u->read, 22, 0, slider_x() - 22, cy - 15, val, keep ? C_TEXT_2 : C_TEXT);
                break;
            }
            case ROW_DELAY:
                snprintf(val, sizeof val, "%.2f s", c->settle_ms / 1000.0);
                text_right(u->read, 22, 0, rx, cy - 15, val, C_TEXT);
                break;
            case ROW_MODULE: {
                const char *v = !s->installed ? "Missing" : s->running ? "Stop" : "Start";
                text_right(u->read, 22, 0, rx, cy - 15, v, s->installed ? C_ACCENT : C_TEXT_3);
                break;
            }
        }
        if (u->nhits < 24) u->hits[u->nhits++] = (HitRect){PANEL_X + 8, ry, PANEL_W - 16, ROW_H - 4, r, 0};
    }
}

void ui_render(Ui *u, Image *canvas) {
    gfx_set_target(canvas);
    gfx_clear(C_BG);
    u->nhits = 0;
    draw_title_bar(u);
    draw_side(u);
    draw_panel(u);
    draw_footer(u);
}
