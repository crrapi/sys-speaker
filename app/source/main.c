// SPDX-License-Identifier: MIT
//
// settings app for sys-speaker. ui.c is the actual screen, this is the switch side
#include <stdio.h>
#include <string.h>
#include <switch.h>

#include "gpu.h"
#include "status.h"
#include "ui.h"

#ifndef APP_VERSION_STR
#define APP_VERSION_STR "dev"
#endif

#define POLL_S 0.5f

static uint32_t map_buttons(u64 k) {
    uint32_t b = 0;
    if (k & HidNpadButton_A) b |= BTN_A;
    if (k & HidNpadButton_B) b |= BTN_B;
    if (k & HidNpadButton_X) b |= BTN_X;
    if (k & HidNpadButton_Y) b |= BTN_Y;
    if (k & (HidNpadButton_L | HidNpadButton_ZL)) b |= BTN_L;
    if (k & (HidNpadButton_R | HidNpadButton_ZR)) b |= BTN_R;
    if (k & HidNpadButton_Plus) b |= BTN_PLUS;
    if (k & HidNpadButton_Minus) b |= BTN_MINUS;
    if (k & HidNpadButton_AnyLeft) b |= BTN_LEFT;
    if (k & HidNpadButton_AnyRight) b |= BTN_RIGHT;
    if (k & HidNpadButton_AnyUp) b |= BTN_UP;
    if (k & HidNpadButton_AnyDown) b |= BTN_DOWN;
    return b;
}

// system font + NintendoExt for button glyphs
static Font *load_system_font(void) {
    PlFontData std_font, ext_font;
    if (R_FAILED(plInitialize(PlServiceType_User))) return NULL;
    if (R_FAILED(plGetSharedFontByType(&std_font, PlSharedFontType_Standard))) return NULL;
    Font *font = font_load(std_font.address);
    if (font && R_SUCCEEDED(plGetSharedFontByType(&ext_font, PlSharedFontType_NintendoExt))) {
        Font *ext = font_load(ext_font.address);
        if (ext) font_set_fallback(font, ext);
    }
    return font;
}

static void run_actions(Ui *u, uint32_t act) {
    Status *s = &u->st;
    bool docked = s->docked == 1;

    if (act & ACT_SAVE && !config_save(&u->cfg)) ui_toast(u, "Could not write the config file", 0);

    if (act & ACT_APPLY_ROUTE) {
        if (!docked) ui_toast(u, u->cfg.enabled ? "On. Takes effect when you dock." : "Off.", 1);
        else if (status_route(u->cfg.enabled)) ui_toast(u, u->cfg.enabled ? "On: audio moved to the speakers" : "Off: audio moved to the TV", 1);
        else ui_toast(u, "Could not move the audio", 0);
    }

    // only when docked on speakers, otherwise we'd mess with the handheld volume
    if (act & ACT_APPLY_VOL && docked && u->cfg.enabled && s->out_default == OUT_SPEAKER && u->cfg.volume >= 0)
        status_set_speaker_volume(u->cfg.volume);

    if (act & ACT_AUTOSTART) {
        if (status_set_autostart(u->autostart))
            ui_toast(u, u->autostart ? "sys-speaker will start with the console" : "sys-speaker will not start at boot", 1);
        else ui_toast(u, "Could not change the boot flag", 0);
    }

    if (act & ACT_STOP) {
        if (status_stop_module()) {
            if (docked && s->out_default == OUT_SPEAKER) status_route(false);
            ui_toast(u, "Module stopped", 1);
        } else {
            ui_toast(u, "Could not stop the module", 0);
        }
    }
    if (act & ACT_START) {
        bool ok = status_start_module();
        ui_toast(u, ok ? "Module started" : "Could not start the module", ok);
    }
    if (act & ACT_RESTART) {
        status_stop_module();
        svcSleepThread(200000000ULL); // give pm a sec
        bool ok = status_start_module();
        ui_toast(u, ok ? "Module restarted" : "Could not start the module", ok);
    }
}

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;

    Font *font = load_system_font();
    if (!font) {
        consoleInit(NULL);
        printf("sys-speaker: the system font is not available.\nPress + to exit.\n");
        PadState pad;
        padConfigureInput(1, HidNpadStyleSet_NpadStandard);
        padInitializeDefault(&pad);
        while (appletMainLoop()) {
            padUpdate(&pad);
            if (padGetButtonsDown(&pad) & HidNpadButton_Plus) break;
            consoleUpdate(NULL);
        }
        consoleExit(NULL);
        plExit();
        return 0;
    }

    bool gpu = gpu_init() == 0;
    if (gpu) font_set_raster_scale(gpu_scale());

    static Ui ui;
    ui_init(&ui, font, font, APP_VERSION_STR);
    config_load(&ui.cfg);
    status_init(&ui.st);
    status_read(&ui.st);
    ui.autostart = ui.st.autostart;

    padConfigureInput(8, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeAny(&pad);
    hidInitializeTouchScreen();

    Framebuffer fb;
    Image *canvas = NULL;
    if (!gpu) {
        framebufferCreate(&fb, nwindowGetDefault(), SCREEN_W, SCREEN_H, PIXEL_FORMAT_RGBA_8888, 2);
        framebufferMakeLinear(&fb);
        canvas = image_new(SCREEN_W, SCREEN_H);
    }

    u64 last = armGetSystemTick();
    float since_poll = 0;
    int tx = 0, ty = 0;
    while (appletMainLoop()) {
        padUpdate(&pad);
        Input in = {.down = map_buttons(padGetButtonsDown(&pad)), .held = map_buttons(padGetButtons(&pad))};
        HidTouchScreenState ts = {0};
        if (hidGetTouchScreenStates(&ts, 1) && ts.count > 0) {
            in.touching = 1;
            tx = (int)ts.touches[0].x;
            ty = (int)ts.touches[0].y;
        }
        in.tx = tx;
        in.ty = ty;

        u64 now = armGetSystemTick();
        float dt = armTicksToNs(now - last) / 1e9f;
        if (dt > 0.1f) dt = 0.1f;
        last = now;
        if (gpu && gpu_update_mode()) font_set_raster_scale(gpu_scale());

        since_poll += dt;
        if (since_poll >= POLL_S) {
            since_poll = 0;
            status_read(&ui.st);
        }

        uint32_t act = ui_update(&ui, &in, dt);
        if (act & ACT_EXIT) break;
        if (act) {
            run_actions(&ui, act);
            status_read(&ui.st);
            since_poll = 0;
        }

        if (gpu) {
            gpu_begin_frame();
            ui_render(&ui, gpu_screen());
            gpu_end_frame();
        } else {
            ui_render(&ui, canvas);
            u32 stride;
            u8 *dst = framebufferBegin(&fb, &stride);
            for (int y = 0; y < SCREEN_H; y++) memcpy(dst + (size_t)y * stride, canvas->px + (size_t)y * SCREEN_W, SCREEN_W * 4);
            framebufferEnd(&fb);
        }
    }

    status_exit();
    if (gpu) {
        gpu_exit();
    } else {
        framebufferClose(&fb);
        image_free(canvas);
    }
    plExit();
    return 0;
}
