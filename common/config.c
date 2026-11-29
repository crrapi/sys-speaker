// SPDX-License-Identifier: MIT
#include "config.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

void config_defaults(Config *cfg) {
    cfg->enabled   = true;
    cfg->volume    = 15;
    cfg->settle_ms = 2000;
    cfg->log       = false;
}

static char *trim(char *s) {
    while (isspace((unsigned char)*s)) s++;
    char *end = s + strlen(s);
    while (end > s && isspace((unsigned char)end[-1])) end--;
    *end = '\0';
    return s;
}

static bool parse_bool(const char *v, bool *out) {
    if (!strcasecmp(v, "1") || !strcasecmp(v, "true") || !strcasecmp(v, "on") || !strcasecmp(v, "yes")) {
        *out = true;
        return true;
    }
    if (!strcasecmp(v, "0") || !strcasecmp(v, "false") || !strcasecmp(v, "off") || !strcasecmp(v, "no")) {
        *out = false;
        return true;
    }
    return false;
}

static bool parse_int(const char *v, long min, long max, long *out) {
    char *end = NULL;
    long n = strtol(v, &end, 10);
    if (end == v || *end != '\0' || n < min || n > max) return false;
    *out = n;
    return true;
}

static void apply_key(Config *cfg, const char *key, const char *value) {
    long n;
    bool b;

    if (!strcasecmp(key, "enabled")) {
        if (parse_bool(value, &b)) cfg->enabled = b;
    } else if (!strcasecmp(key, "volume")) {
        if (!strcasecmp(value, "keep")) cfg->volume = CONFIG_VOLUME_KEEP;
        else if (parse_int(value, -1, 100, &n)) cfg->volume = (int32_t)n;
    } else if (!strcasecmp(key, "settle_ms")) {
        if (parse_int(value, 0, 10000, &n)) cfg->settle_ms = (uint32_t)n;
    } else if (!strcasecmp(key, "log")) {
        if (parse_bool(value, &b)) cfg->log = b;
    }
}

bool config_load(Config *cfg) {
    FILE *f = fopen(CONFIG_PATH, "r");
    if (f == NULL) return false;

    Config next = *cfg;
    char line[128];

    while (fgets(line, sizeof(line), f) != NULL) {
        char *comment = strpbrk(line, ";#");
        if (comment != NULL) *comment = '\0';

        char *eq = strchr(line, '=');
        if (eq == NULL) continue;
        *eq = '\0';

        char *key = trim(line);
        char *value = trim(eq + 1);
        if (*key != '\0' && *value != '\0') apply_key(&next, key, value);
    }
    fclose(f);

    bool changed = next.enabled != cfg->enabled || next.volume != cfg->volume ||
                   next.settle_ms != cfg->settle_ms || next.log != cfg->log;
    *cfg = next;
    return changed;
}

bool config_save(const Config *cfg) {
    mkdir("sdmc:/config", 0777);
    mkdir(CONFIG_DIR, 0777);

    FILE *f = fopen(CONFIG_PATH, "w");
    if (f == NULL) return false;

    fprintf(f, "; sys-speaker settings, the app edits this too. changes apply in a couple seconds\n");
    fprintf(f, "enabled=%d\n", cfg->enabled ? 1 : 0);
    if (cfg->volume == CONFIG_VOLUME_KEEP) fprintf(f, "volume=keep\n");
    else fprintf(f, "volume=%d\n", (int)cfg->volume);
    fprintf(f, "settle_ms=%u\n", (unsigned)cfg->settle_ms);
    fprintf(f, "log=%d\n", cfg->log ? 1 : 0);

    bool ok = ferror(f) == 0;
    return fclose(f) == 0 && ok;
}
