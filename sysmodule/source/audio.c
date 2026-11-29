// SPDX-License-Identifier: MIT
#include "audio.h"

Result audio_route(AudioTarget target) {
    return audctlSetDefaultTarget(target, 0, 0);
}

s32 audio_set_speaker_volume(s32 volume) {
    s32 min = 0;
    s32 max = 0;

    if (R_FAILED(audctlGetTargetVolumeMin(&min)) || R_FAILED(audctlGetTargetVolumeMax(&max))) return -1;

    if (volume < min) volume = min;
    if (volume > max) volume = max;

    return R_SUCCEEDED(audctlSetTargetVolume(AudioTarget_Speaker, volume)) ? volume : -1;
}

AudioTarget audio_default_target(void) {
    AudioTarget target = AudioTarget_Invalid;
    if (R_FAILED(audctlGetDefaultTarget(&target))) return AudioTarget_Invalid;
    return target;
}

const char *audio_target_name(AudioTarget target) {
    switch (target) {
        case AudioTarget_Speaker:         return "speaker";
        case AudioTarget_Headphone:       return "headphone";
        case AudioTarget_Tv:              return "tv";
        case AudioTarget_UsbOutputDevice: return "usb";
        case AudioTarget_Bluetooth:       return "bluetooth";
        default:                          return "invalid";
    }
}
