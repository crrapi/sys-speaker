// SPDX-License-Identifier: MIT
#include "log.h"

#include <stdarg.h>
#include <stdio.h>
#include <switch.h>

static bool g_enabled = false;

void log_set_enabled(bool enabled) {
    g_enabled = enabled;
}

void log_write(const char *fmt, ...) {
    if (!g_enabled) return;

    FILE *f = fopen(LOG_PATH, "a");
    if (f == NULL) return;

    if (ftell(f) > LOG_MAX_BYTES) {
        fclose(f);
        f = fopen(LOG_PATH, "w");
        if (f == NULL) return;
    }

    // uptime instead of wall clock, time service might not be up yet at boot
    u64 ms = armTicksToNs(armGetSystemTick()) / 1000000ULL;
    fprintf(f, "[%6llu.%03llu] ", ms / 1000ULL, ms % 1000ULL);

    va_list args;
    va_start(args, fmt);
    vfprintf(f, fmt, args);
    va_end(args);

    fputc('\n', f);
    fclose(f);
}
