// SPDX-License-Identifier: MIT
#pragma once

#include <stdbool.h>

#include "config.h"
#include "ui.h"

void status_init(Status *st);
void status_exit(void);

void status_read(Status *st);

// speakers if on, tv if not. false when handheld
bool status_route(bool on);
bool status_set_speaker_volume(int volume);

bool status_set_autostart(bool on);
bool status_start_module(void);
bool status_stop_module(void);
