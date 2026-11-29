// SPDX-License-Identifier: MIT
// Single compilation unit for the vendored stb libraries.
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include "vendor/stb_image.h"

#define STB_TRUETYPE_IMPLEMENTATION
#include "vendor/stb_truetype.h"
