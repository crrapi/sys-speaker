// SPDX-License-Identifier: MIT
//
// renders the ui on a pc with fake data, plus the hbmenu icon. run from app/:
//   preview <font.ttf> <outdir>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ui.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "vendor/stb_image_write.h"

static uint8_t *slurp(const char *path) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    fseek(fp, 0, SEEK_END);
    long n = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    uint8_t *buf = malloc(n + 1);
    if (fread(buf, 1, n, fp) != (size_t)n) n = 0;
    fclose(fp);
    return n ? buf : NULL;
}

static Font *load(const char *path) {
    uint8_t *data = slurp(path);
    return data ? font_load(data) : NULL;
}

static void step(Ui *u, Input in, int frames) {
    for (int i = 0; i < frames; i++) {
        ui_update(u, &in, 1.0f / 60);
        in.down = 0;
    }
}

static void shot(Ui *u, Image *canvas, const char *dir, const char *name) {
    char path[512];
    ui_render(u, canvas);
    snprintf(path, sizeof path, "%s/%s.png", dir, name);
    stbi_write_png(path, canvas->w, canvas->h, 4, canvas->px, canvas->w * 4);
    printf("wrote %s\n", path);
}

static void mock(Ui *u) {
    Status *s = &u->st;
    memset(s, 0, sizeof *s);
    s->samples = 120;
    s->vol_max = 15;
    s->vol_speaker = 12;
    s->vol_headphone = 7;
    s->installed = 1;
    s->autostart = 1;
    s->running = 1;
    s->pid = 131;
    s->soc_c = 47.2f;
    s->batt_pct = 87;
    s->charging = 1;
    s->uptime_s = 2412;
    snprintf(s->firmware, sizeof s->firmware, "20.4.0");
    snprintf(s->ams, sizeof s->ams, "1.12.0");
    static const char *const log[] = {
        "[   8.412] Started version 1.0.0 on firmware 20.4.0 (audctl 0x0, apm 0x0)",
        "[  10.430] Docked, speakers at volume 12",
        "[ 912.007] Undocked",
        "[1534.220] Docked, speakers at volume 12",
        "[2210.861] Took audio back from the TV",
    };
    s->nlog = 5;
    for (int i = 0; i < 5; i++) snprintf(s->log[i], sizeof s->log[i], "%s", log[i]);
    s->docked = 1;
    s->out_default = OUT_SPEAKER;

    u->cfg.enabled = 1;
    u->cfg.volume = 12;
    u->cfg.settle_ms = 2000;
    u->cfg.log = 1;
    u->autostart = 1;
}

// 256x256 hbmenu icon
static void write_icon(const char *path) {
    Image *img = image_new(256, 256);
    gfx_set_target(img);
    gfx_vgradient(0, 0, 256, 256, RGB(34, 35, 39), RGB(20, 20, 23));
    float cx = 116, cy = 128, s = 168;
    uint32_t white = RGB(236, 236, 239), accent = RGB(82, 156, 255);
    float x0 = cx - s * 0.42f;
    gfx_fill_rrect((int)x0, (int)(cy - s * 0.14f), (int)(s * 0.2f), (int)(s * 0.28f), (int)(s * 0.04f), white);
    for (int i = 0; i <= 40; i++) {
        float t = i / 40.0f, xa = x0 + s * 0.16f, xb = cx - s * 0.02f;
        float x = xa + (xb - xa) * t, h = s * (0.14f + 0.24f * t);
        gfx_line(x, cy - h, x, cy + h, s * 0.03f, white);
    }
    for (int k = 0; k < 2; k++) {
        float r = s * (0.2f + 0.15f * k);
        for (int i = 0; i < 32; i++) {
            float a0 = -0.8f + 1.6f * i / 32, a1 = -0.8f + 1.6f * (i + 1) / 32;
            gfx_line(cx + s * 0.04f + cosf(a0) * r, cy + sinf(a0) * r, cx + s * 0.04f + cosf(a1) * r, cy + sinf(a1) * r, s * 0.05f, accent);
        }
    }
    stbi_write_jpg(path, 256, 256, 4, img->px, 95);
    printf("wrote %s\n", path);
    image_free(img);
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: preview font.ttf outdir\n");
        return 1;
    }
    // the switch uses its system font, use something close
    Font *sys = load(argv[1]);
    if (!sys) {
        fprintf(stderr, "could not load %s\n", argv[1]);
        return 1;
    }

    static Ui ui;
    ui_init(&ui, sys, sys, "1.0.0");
    mock(&ui);

    Image *canvas = image_new(SCREEN_W, SCREEN_H);
    Input none = {0};
    step(&ui, none, 90);
    shot(&ui, canvas, argv[2], "1-docked");

    step(&ui, (Input){.down = BTN_DOWN}, 1);
    step(&ui, none, 30);
    shot(&ui, canvas, argv[2], "2-volume");

    step(&ui, (Input){.down = BTN_UP}, 1);
    step(&ui, (Input){.down = BTN_A}, 1);
    ui.st.out_default = OUT_TV;
    ui_toast(&ui, "Off: audio moved to the TV", 1);
    step(&ui, none, 40);
    shot(&ui, canvas, argv[2], "3-disabled");

    mock(&ui);
    ui.st.docked = 0;
    ui.st.running = 0;
    ui.st.nlog = 0;
    ui.st.out_default = OUT_HEADPHONE;
    ui.cfg.log = 0;
    ui.sel = ROW_MODULE;
    step(&ui, none, 60);
    shot(&ui, canvas, argv[2], "4-handheld");

    write_icon("icon.jpg");
    return 0;
}
