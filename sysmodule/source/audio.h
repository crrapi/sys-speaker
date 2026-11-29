// SPDX-License-Identifier: MIT
#pragma once

#include <stdbool.h>
#include <switch.h>

Result audio_route(AudioTarget target);

// clamps to the hw range, returns what it set or -1
s32 audio_set_speaker_volume(s32 volume);

AudioTarget audio_default_target(void);

const char *audio_target_name(AudioTarget target);
