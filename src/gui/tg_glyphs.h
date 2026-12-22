/*
 * BENCtagger GUI - drawing text somebody else wrote
 *
 * BENCsnip shows filenames and gets by with Latin-1. A tagger shows the names
 * of songs, which are in every script there is, and one that turns 坂本龍一
 * into four question marks cannot be trusted with the file it came from.
 *
 * So: Terminus for the thirteen hundred characters it has, and for anything
 * else a font the system already has, found the first time it is wanted. What
 * nothing has a glyph for is drawn as an empty box - and is still the right
 * character in the file. Right-to-left and joining scripts are drawn letter by
 * letter in storage order, which is legible rather than correct.
 */

#ifndef TG_GLYPHS_H
#define TG_GLYPHS_H

#include "raylib.h"

#include <string>

/* The codepoint at `s`, and how many bytes it took. Bad UTF-8 is one byte and
 * U+FFFD, so nothing here can run off the end or get stuck. */
int tg_utf8_next(const char *s, int *bytes);
std::string tg_utf8_encode(int cp);

/* The codepoints to load into each size of the interface font. */
const int *tg_glyph_set(int *count);

void tg_glyph_text(const Font &f, int size, const char *s, float x, float y, float spacing, Color c);
float tg_glyph_measure(const Font &f, int size, const char *s, float spacing);

void tg_glyphs_free(void);

#endif /* TG_GLYPHS_H */
