// PNG and JPEG scans and photos, read by stb_image (public domain or MIT,
// lib/stb/stb_image.h, pinned at nothings/stb 1da9ade1). Only those two
// formats are compiled in; BMP stays with Scanner.c, which checks it field by
// field. Warnings are the vendored code's, not ours, and are kept out of -Werror.
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_MAX_DIMENSIONS 32768
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wtype-limits"
#include "stb_image.h"
#pragma GCC diagnostic pop
