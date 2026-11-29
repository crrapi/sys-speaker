// SPDX-License-Identifier: MIT
//
// sys-speaker: moves audio back to the console speakers whenever it gets docked

#include <switch.h>

#include "audio.h"
#include "config.h"
#include "log.h"

#ifndef SYS_SPEAKER_VERSION
#define SYS_SPEAKER_VERSION "dev"
#endif

#define INNER_HEAP_SIZE   0x10000
#define POLL_NS           1000000000ULL
#define CONFIG_EVERY      2 // polls between config reads
#define IDLE_NS           60000000000ULL


u32 __nx_applet_type     = AppletType_None;
u32 __nx_fs_num_sessions = 1;

static char g_heap[INNER_HEAP_SIZE];

void __libnx_initheap(void) {
    extern void *fake_heap_start;
    extern void *fake_heap_end;
    fake_heap_start = g_heap;
    fake_heap_end   = g_heap + sizeof(g_heap);
}

// don't abort in here, we start at boot. missing service = just idle
static bool   g_fs_init;
static bool   g_fs_ready;
static bool   g_audctl_ready;
static bool   g_apm_ready;
static Result g_audctl_rc;
static Result g_apm_rc;

void __appInit(void) {
    if (R_FAILED(smInitialize())) return;

    // sysmodules have to set hosversion themselves
    if (R_SUCCEEDED(setsysInitialize())) {
        SetSysFirmwareVersion fw;
        if (R_SUCCEEDED(setsysGetFirmwareVersion(&fw)))
            hosversionSet(MAKEHOSVERSION(fw.major, fw.minor, fw.micro));
        setsysExit();
    }

    g_fs_init  = R_SUCCEEDED(fsInitialize());
    g_fs_ready = g_fs_init && R_SUCCEEDED(fsdevMountSdmc());

    g_audctl_rc    = audctlInitialize();
    g_audctl_ready = R_SUCCEEDED(g_audctl_rc);
    g_apm_rc       = apmInitialize();
    g_apm_ready    = R_SUCCEEDED(g_apm_rc);

    smExit();
}

void __appExit(void) {
    if (g_apm_ready)    apmExit();
    if (g_audctl_ready) audctlExit();
    if (g_fs_ready)     fsdevUnmountAll();
    if (g_fs_init)      fsExit();
}

// boost mode == docked (lite never reports boost)
static bool is_docked(bool *docked) {
    ApmPerformanceMode mode = ApmPerformanceMode_Invalid;
    if (R_FAILED(apmGetPerformanceMode(&mode))) return false;
    *docked = (mode == ApmPerformanceMode_Boost);
    return true;
}

static void sleep_ms(u32 ms) {
    svcSleepThread((u64)ms * 1000000ULL);
}

// the app shows these lines as-is so keep them readable
static void take_output(const Config *cfg, bool set_volume, const char *event) {
    Result rc = audio_route(AudioTarget_Speaker);
    if (R_FAILED(rc)) {
        log_write("%s, but routing to the speakers failed (0x%x)", event, rc);
        return;
    }

    if (set_volume && cfg->volume != CONFIG_VOLUME_KEEP) {
        s32 set = audio_set_speaker_volume(cfg->volume);
        log_write("%s, speakers at volume %d", event, set);
    } else {
        log_write(set_volume ? "%s, speakers on" : "%s", event);
    }
}

static void release_output(void) {
    Result rc = audio_route(AudioTarget_Tv);
    if (R_FAILED(rc)) log_write("Turned off, but routing to the TV failed (0x%x)", rc);
    else log_write("Turned off, audio back on the TV");
}

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;

    Config cfg;
    config_defaults(&cfg);
    if (g_fs_ready) config_load(&cfg);
    log_set_enabled(cfg.log);

    u32 hos = hosversionGet();
    log_write("Started version %s on firmware %u.%u.%u (audctl 0x%x, apm 0x%x)", SYS_SPEAKER_VERSION,
              HOSVER_MAJOR(hos), HOSVER_MINOR(hos), HOSVER_MICRO(hos), g_audctl_rc, g_apm_rc);

    if (!g_audctl_ready || !g_apm_ready) {
        log_write("A required service is missing, so the module is idle");
        while (true) svcSleepThread(IDLE_NS);
    }

    bool was_docked = false; // so booting docked counts as a dock
    bool owned      = false; // we moved the output
    u32  tick       = 0;

    while (true) {
        bool enabled_before = cfg.enabled;
        if (g_fs_ready && ++tick % CONFIG_EVERY == 0 && config_load(&cfg)) {
            log_set_enabled(cfg.log);
            log_write("Settings changed (enabled %d, volume %d, delay %u ms)",
                      cfg.enabled, (int)cfg.volume, (unsigned)cfg.settle_ms);
        }

        bool docked;
        if (!is_docked(&docked)) {
            svcSleepThread(POLL_NS);
            continue;
        }

        if (!docked) {
            if (owned) log_write("Undocked");
            owned = false;
        } else if (!cfg.enabled) {
            // turned off while docked, give it back
            if (owned) release_output();
            owned = false;
        } else if (!was_docked || !enabled_before) {
            // just docked (or just turned on). wait for the os to finish
            // its own hdmi switch or it'll overwrite ours
            sleep_ms(cfg.settle_ms);
            take_output(&cfg, true, was_docked ? "Turned on" : "Docked");
            owned = true;
        } else if (owned && audio_default_target() == AudioTarget_Tv) {
            // os switched back to the tv by itself (usually after sleep).
            // only care about tv, leave headphones/usb/bt alone.
            // re-read config first in case the app just turned us off
            if (g_fs_ready && config_load(&cfg)) log_set_enabled(cfg.log);
            if (!cfg.enabled) {
                owned = false;
            } else {
                sleep_ms(cfg.settle_ms);
                if (audio_default_target() == AudioTarget_Tv) take_output(&cfg, false, "Took audio back from the TV");
            }
        }

        was_docked = docked;
        svcSleepThread(POLL_NS);
    }

    return 0;
}
