// SPDX-License-Identifier: MIT
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define CONFIG_DIR  "sdmc:/config/sys-speaker"
#define CONFIG_PATH CONFIG_DIR "/config.ini"

// volume=keep, don't touch the volume
#define CONFIG_VOLUME_KEEP (-1)

typedef struct {
    bool     enabled;
    int32_t  volume;    // or CONFIG_VOLUME_KEEP
    uint32_t settle_ms; // delay after docking
    bool     log;
} Config;

void config_defaults(Config *cfg);

// bad/missing keys keep their old value. returns true if anything changed
bool config_load(Config *cfg);

bool config_save(const Config *cfg);
