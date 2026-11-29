// SPDX-License-Identifier: MIT
#include "status.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <switch.h>

#include "paths.h"

static bool g_audctl, g_psm, g_ts, g_pmdmnt, g_pmshell;
static TsSession g_soc;
static int g_calls;

static bool file_exists(const char *path) {
    struct stat st;
    return stat(path, &st) == 0;
}

static void read_versions(Status *st) {
    if (R_SUCCEEDED(setsysInitialize())) {
        SetSysFirmwareVersion fw;
        if (R_SUCCEEDED(setsysGetFirmwareVersion(&fw))) snprintf(st->firmware, sizeof st->firmware, "%s", fw.display_version);
        setsysExit();
    }
    // exosphere puts the ams version in config item 65000
    if (R_SUCCEEDED(splInitialize())) {
        u64 v;
        if (R_SUCCEEDED(splGetConfig((SplConfigItem)65000, &v)))
            snprintf(st->ams, sizeof st->ams, "%lu.%lu.%lu", (v >> 56) & 255, (v >> 48) & 255, (v >> 40) & 255);
        splExit();
    }
}

void status_init(Status *st) {
    memset(st, 0, sizeof *st);
    st->out_default = OUT_NONE;
    st->vol_speaker = st->vol_headphone = -1;
    st->docked = -1;
    st->soc_c = NAN;
    st->batt_pct = NAN;

    g_audctl = R_SUCCEEDED(audctlInitialize());
    g_psm = R_SUCCEEDED(psmInitialize());
    g_ts = R_SUCCEEDED(tsInitialize()) && hosversionAtLeast(10, 0, 0) &&
           R_SUCCEEDED(tsOpenSession(&g_soc, TsDeviceCode_LocationExternal));
    g_pmdmnt = R_SUCCEEDED(pmdmntInitialize());
    g_pmshell = R_SUCCEEDED(pmshellInitialize());
    read_versions(st);
}

void status_exit(void) {
    if (g_pmshell) pmshellExit();
    if (g_pmdmnt) pmdmntExit();
    if (g_ts) tsSessionClose(&g_soc);
    tsExit();
    if (g_psm) psmExit();
    if (g_audctl) audctlExit();
}

// last few lines of the module log
static void read_log(Status *st) {
    st->nlog = 0;
    FILE *f = fopen(LOG_PATH, "r");
    if (f == NULL) return;

    char buf[2048];
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    long from = size > (long)sizeof buf - 1 ? size - (long)sizeof buf + 1 : 0;
    fseek(f, from, SEEK_SET);
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = '\0';

    char *p = buf;
    if (from > 0) { // drop the partial first line
        char *nl = strchr(p, '\n');
        if (nl == NULL) return;
        p = nl + 1;
    }
    const int cap = (int)(sizeof st->log / sizeof st->log[0]);
    for (char *line = strtok(p, "\n"); line != NULL; line = strtok(NULL, "\n")) {
        if (*line == '\0') continue;
        if (st->nlog == cap) {
            memmove(st->log[0], st->log[1], sizeof st->log[0] * (cap - 1));
            st->nlog--;
        }
        snprintf(st->log[st->nlog++], sizeof st->log[0], "%s", line);
    }
}

void status_read(Status *st) {
    if (g_audctl) {
        AudioTarget t;
        st->out_default = R_SUCCEEDED(audctlGetDefaultTarget(&t)) ? (int)t : OUT_NONE;
        s32 v, max;
        st->vol_max = R_SUCCEEDED(audctlGetTargetVolumeMax(&max)) ? max : 15;
        st->vol_speaker = R_SUCCEEDED(audctlGetTargetVolume(&v, AudioTarget_Speaker)) ? v : -1;
        st->vol_headphone = R_SUCCEEDED(audctlGetTargetVolume(&v, AudioTarget_Headphone)) ? v : -1;
        bool mute = false;
        st->speaker_muted = R_SUCCEEDED(audctlIsTargetMute(&mute, AudioTarget_Speaker)) && mute;
    }

    st->docked = appletGetOperationMode() == AppletOperationMode_Console;

    u64 pid = 0;
    st->running = g_pmdmnt && R_SUCCEEDED(pmdmntGetProcessId(&pid, SYS_SPEAKER_TID));
    st->pid = st->running ? pid : 0;
    st->installed = file_exists(MODULE_NSP_PATH);
    st->autostart = file_exists(BOOT_FLAG_PATH);

    if (g_ts) {
        float c;
        if (R_SUCCEEDED(tsSessionGetTemperature(&g_soc, &c))) st->soc_c = c;
    }
    if (g_psm) {
        u32 pct;
        if (R_SUCCEEDED(psmGetBatteryChargePercentage(&pct))) st->batt_pct = (float)pct;
        PsmChargerType ct;
        st->charging = R_SUCCEEDED(psmGetChargerType(&ct)) && ct != PsmChargerType_Unconnected;
    }

    st->uptime_s = armTicksToNs(armGetSystemTick()) / 1e9;
    if (g_calls++ % 4 == 0) read_log(st);
    st->samples++;
}

bool status_route(bool on) {
    if (!g_audctl || appletGetOperationMode() != AppletOperationMode_Console) return false;
    return R_SUCCEEDED(audctlSetDefaultTarget(on ? AudioTarget_Speaker : AudioTarget_Tv, 0, 0));
}

bool status_set_speaker_volume(int volume) {
    return g_audctl && R_SUCCEEDED(audctlSetTargetVolume(AudioTarget_Speaker, volume));
}

bool status_set_autostart(bool on) {
    if (!on) return remove(BOOT_FLAG_PATH) == 0 || !file_exists(BOOT_FLAG_PATH);
    mkdir(CONTENTS_DIR, 0777);
    mkdir(BOOT_FLAG_DIR, 0777);
    FILE *f = fopen(BOOT_FLAG_PATH, "w");
    if (f == NULL) return false;
    fclose(f);
    return true;
}

bool status_start_module(void) {
    if (!g_pmshell) return false;
    NcmProgramLocation loc = {.program_id = SYS_SPEAKER_TID, .storageID = NcmStorageId_None};
    u64 pid;
    return R_SUCCEEDED(pmshellLaunchProgram(0, &loc, &pid));
}

bool status_stop_module(void) {
    return g_pmshell && R_SUCCEEDED(pmshellTerminateProgram(SYS_SPEAKER_TID));
}
