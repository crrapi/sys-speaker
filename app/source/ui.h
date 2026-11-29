// SPDX-License-Identifier: MIT
//
// no libnx in here so tools/preview.c can run it on a pc
#pragma once

#include <stdint.h>

#include "config.h"
#include "font.h"
#include "gfx.h"

// matches libnx AudioTarget
enum { OUT_NONE, OUT_SPEAKER, OUT_HEADPHONE, OUT_TV, OUT_USB, OUT_BLUETOOTH };

typedef struct {
    int samples;

    int out_default;      // OUT_*
    int vol_speaker;      // -1 = unknown
    int vol_headphone;
    int vol_max;
    int speaker_muted;

    int installed;
    int autostart;        // boot2.flag
    int running;
    uint64_t pid;

    int docked;           // -1 = unknown
    float soc_c;
    float batt_pct;
    int charging;
    char firmware[24];
    char ams[24];
    double uptime_s;      // module logs use uptime too

    // oldest first
    int nlog;
    char log[5][120];

} Status;

enum {
    BTN_A = 1 << 0, BTN_B = 1 << 1, BTN_X = 1 << 2, BTN_Y = 1 << 3,
    BTN_L = 1 << 4, BTN_R = 1 << 5, BTN_PLUS = 1 << 6, BTN_MINUS = 1 << 7,
    BTN_LEFT = 1 << 8, BTN_RIGHT = 1 << 9, BTN_UP = 1 << 10, BTN_DOWN = 1 << 11,
};

typedef struct {
    uint32_t down, held;
    int touching, tx, ty;
} Input;

// things ui_update wants main.c to do
enum {
    ACT_SAVE        = 1 << 0,
    ACT_APPLY_ROUTE = 1 << 1,
    ACT_APPLY_VOL   = 1 << 2,
    ACT_AUTOSTART   = 1 << 3,
    ACT_START       = 1 << 4,
    ACT_STOP        = 1 << 5,
    ACT_RESTART     = 1 << 6,
    ACT_EXIT        = 1 << 7,
};

enum { ROW_ENABLED, ROW_VOLUME, ROW_DELAY, ROW_AUTOSTART, ROW_LOG, ROW_MODULE, ROW_COUNT };

typedef struct {
    int x, y, w, h;
    int row;    // -1 = not a row
    uint32_t btn;
} HitRect;

typedef struct {
    Font *font;
    Font *read;
    Status st;
    Config cfg;
    int autostart;
    const char *version;

    float t;
    int sel;
    float sel_y;
    float knob[ROW_COUNT]; // toggle anim 0..1
    float s_vol;

    uint32_t repeat_btn;
    float repeat_t;
    int touch_prev;

    char toast[96];
    float toast_t;
    int toast_ok;

    HitRect hits[24];
    int nhits;
} Ui;

void ui_init(Ui *u, Font *font, Font *read, const char *version);
uint32_t ui_update(Ui *u, const Input *in, float dt);
void ui_render(Ui *u, Image *canvas);
void ui_toast(Ui *u, const char *msg, int ok);
