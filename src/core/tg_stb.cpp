/*
 * BENCtagger - the single-header libraries, compiled once.
 *
 * stb_truetype turns codepoints into glyphs for the interface; nanosvg reads
 * SVG artwork, which ffmpeg only does when it was built with librsvg.
 */

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#if defined(__GNUC__)
#pragma GCC diagnostic ignored "-Wpragmas"
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wstringop-truncation"
#endif

#define STB_TRUETYPE_IMPLEMENTATION
#include "../../vendor/stb/stb_truetype.h"

#define NANOSVG_IMPLEMENTATION
#include "../../vendor/nanosvg/nanosvg.h"
#define NANOSVGRAST_IMPLEMENTATION
#include "../../vendor/nanosvg/nanosvgrast.h"
