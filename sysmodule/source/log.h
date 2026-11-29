// SPDX-License-Identifier: MIT
#pragma once

#include <stdbool.h>

#include "paths.h"

#define LOG_MAX_BYTES (64 * 1024)

void log_set_enabled(bool enabled);

// truncates at LOG_MAX_BYTES so it can't grow forever
void log_write(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
