#include "tg_glyphs.h"

#include "tg_embed.h"
#include "tg_file.h"

#include "../../vendor/stb/stb_truetype.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <unordered_map>
#include <vector>

int tg_utf8_next(const char *str, int *bytes)
{
    const unsigned char *s = (const unsigned char *)str;
    int n = 1, cp = s[0];
    if (cp >= 0xF0 && cp < 0xF8) { n = 4; cp &= 7; }
    else if (cp >= 0xE0) { n = 3; cp &= 15; }
    else if (cp >= 0xC2) { n = 2; cp &= 31; }
    else if (cp >= 0x80) { *bytes = 1; return 0xFFFD; }
    for (int i = 1; i < n; i++) {
        if ((s[i] & 0xC0) != 0x80) { *bytes = 1; return 0xFFFD; }
        cp = cp << 6 | (s[i] & 0x3F);
    }
    *bytes = n;
    return cp;
}

std::string tg_utf8_encode(int c)
{
    std::string s;
    if (c < 0x80) s += (char)c;
    else if (c < 0x800) { s += (char)(0xC0 | c >> 6); s += (char)(0x80 | (c & 63)); }
    else if (c < 0x10000) {
        s += (char)(0xE0 | c >> 12);
        s += (char)(0x80 | (c >> 6 & 63));
        s += (char)(0x80 | (c & 63));
    } else {
        s += (char)(0xF0 | c >> 18);
        s += (char)(0x80 | (c >> 12 & 63));
        s += (char)(0x80 | (c >> 6 & 63));
        s += (char)(0x80 | (c & 63));
    }
    return s;
}

namespace {

/* Codepoint to its place in the glyph set, which is the same in every size. */
std::unordered_map<int, int> g_index;
std::vector<int> g_set;

/* ------------------------------------------------------------------ *
 * Somebody else's fonts
 * ------------------------------------------------------------------ */

struct SystemFont {
    std::vector<uint8_t> data;
    stbtt_fontinfo info;
};
std::vector<std::unique_ptr<SystemFont>> g_fonts;
std::vector<std::string> g_tried;

/* A font file from the system, or null. Each is opened once, whether or not
 * it turned out to be any use. */
SystemFont *openFont(const std::string &file)
{
    for (const std::string &t : g_tried)
        if (t == file) return nullptr;
    g_tried.push_back(file);
    auto f = std::make_unique<SystemFont>();
    std::string err;
    if (!tg::readFile(file, &f->data, &err, 128u << 20) || f->data.size() < 16) return nullptr;
    const int at = stbtt_GetFontOffsetForIndex(f->data.data(), 0);
    if (at < 0 || !stbtt_InitFont(&f->info, f->data.data(), at)) return nullptr;
    g_fonts.push_back(std::move(f));
    return g_fonts.back().get();
}

SystemFont *fontFor(int cp)
{
    for (auto &f : g_fonts)
        if (stbtt_FindGlyphIndex(&f->info, cp)) return f.get();

#if defined(_WIN32) || defined(__APPLE__)
    static const char *files[] = {
#if defined(_WIN32)
        "C:/Windows/Fonts/YuGothM.ttc", "C:/Windows/Fonts/msgothic.ttc",
        "C:/Windows/Fonts/msyh.ttc", "C:/Windows/Fonts/malgun.ttf",
        "C:/Windows/Fonts/segoeui.ttf", "C:/Windows/Fonts/seguisym.ttf",
        "C:/Windows/Fonts/LeelawUI.ttf", "C:/Windows/Fonts/Nirmala.ttf",
        "C:/Windows/Fonts/Nirmala.ttc",
#else
        "/System/Library/Fonts/ヒラギノ角ゴシック W3.ttc",
        "/System/Library/Fonts/Hiragino Sans GB.ttc",
        "/System/Library/Fonts/AppleSDGothicNeo.ttc",
        "/System/Library/Fonts/Supplemental/Arial Unicode.ttf",
        "/System/Library/Fonts/Apple Symbols.ttf",
#endif
    };
    for (const char *p : files) {
        SystemFont *f = openFont(p);
        if (f && stbtt_FindGlyphIndex(&f->info, cp)) return f;
    }
#else
    /* fontconfig knows, and asking it by running its command costs a few
     * milliseconds once per script, against linking a library for this. */
    char cmd[128], line[1024] = {0};
    snprintf(cmd, sizeof cmd, "fc-match -f '%%{file}' ':charset=%x' 2>/dev/null", cp);
    if (FILE *p = popen(cmd, "r")) {
        if (!fgets(line, sizeof line, p)) line[0] = 0;
        pclose(p);
    }
    if (line[0]) {
        SystemFont *f = openFont(line);
        if (f && stbtt_FindGlyphIndex(&f->info, cp)) return f;
    }
#endif
    return nullptr;
}

/* One character at one size, as a texture of its own. There are never many. */
struct Glyph {
    Texture2D tex{};
    int x = 0, y = 0;
    float advance = 0;
};
std::map<std::pair<int, int>, Glyph> g_cache;

const Glyph &fallback(int cp, int size)
{
    const auto key = std::make_pair(size, cp);
    const auto it = g_cache.find(key);
    if (it != g_cache.end()) return it->second;

    Glyph g;
    g.advance = (float)size;
    if (SystemFont *f = fontFor(cp)) {
        const float k = stbtt_ScaleForPixelHeight(&f->info, (float)size);
        int asc, desc, gap, adv, lsb, w = 0, h = 0;
        stbtt_GetFontVMetrics(&f->info, &asc, &desc, &gap);
        stbtt_GetCodepointHMetrics(&f->info, cp, &adv, &lsb);
        g.advance = std::ceil(adv * k);
        unsigned char *bits = stbtt_GetCodepointBitmap(&f->info, k, k, cp, &w, &h, &g.x, &g.y);
        g.y += (int)std::lround(asc * k);
        if (bits && w > 0 && h > 0) {
            std::vector<unsigned char> ga((size_t)w * h * 2);
            for (int i = 0; i < w * h; i++) { ga[i * 2] = 255; ga[i * 2 + 1] = bits[i]; }
            Image img{ga.data(), w, h, 1, PIXELFORMAT_UNCOMPRESSED_GRAY_ALPHA};
            g.tex = LoadTextureFromImage(img);
        }
        if (bits) stbtt_FreeBitmap(bits, nullptr);
    } else {
        g.advance = (float)(size * 5 / 8);
    }
    return g_cache[key] = g;
}

bool invisible(int cp)
{
    return cp < 0x20 || (cp >= 0x200B && cp <= 0x200F) || (cp >= 0xFE00 && cp <= 0xFE0F) || cp == 0xFEFF;
}

} /* namespace */

/* Everything Terminus has, rather than a list of blocks somebody thought of. */
const int *tg_glyph_set(int *count)
{
    if (g_set.empty()) {
        stbtt_fontinfo info;
        const bool ok = stbtt_InitFont(&info, TG_FONT_TTF, 0) != 0;
        for (int cp = 0x20; cp < 0x10000; cp++) {
            if (cp == 0x7F || (cp >= 0xD800 && cp < 0xF900) || invisible(cp)) continue;
            if (cp < 0x7F || (ok && stbtt_FindGlyphIndex(&info, cp))) {
                g_index[cp] = (int)g_set.size();
                g_set.push_back(cp);
            }
        }
    }
    *count = (int)g_set.size();
    return g_set.data();
}

static float walk(const Font &f, int size, const char *s, float x, float y, float spacing, Color c,
                  bool draw)
{
    const float x0 = x;
    while (*s) {
        int n;
        const int cp = tg_utf8_next(s, &n);
        s += n;
        if (invisible(cp)) continue;
        const auto it = g_index.find(cp);
        if (it != g_index.end() && it->second < f.glyphCount) {
            const GlyphInfo &g = f.glyphs[it->second];
            if (draw && cp != ' ')
                DrawTextureRec(f.texture, f.recs[it->second],
                               Vector2{x + (float)g.offsetX, y + (float)g.offsetY}, c);
            x += (g.advanceX ? (float)g.advanceX : f.recs[it->second].width) + spacing;
        } else {
            const Glyph &g = fallback(cp, size);
            if (draw && g.tex.id) DrawTexture(g.tex, (int)x + g.x, (int)y + g.y, c);
            else if (draw && cp > 0xFF)
                DrawRectangleLines((int)x + 1, (int)y + 2, (int)g.advance - 2, size - 4, c);
            x += g.advance + spacing;
        }
    }
    return x > x0 ? x - x0 - spacing : 0;
}

void tg_glyph_text(const Font &f, int size, const char *s, float x, float y, float spacing, Color c)
{
    walk(f, size, s, x, y, spacing, c, true);
}

float tg_glyph_measure(const Font &f, int size, const char *s, float spacing)
{
    return walk(f, size, s, 0, 0, spacing, WHITE, false);
}

void tg_glyphs_free(void)
{
    for (auto &g : g_cache)
        if (g.second.tex.id) UnloadTexture(g.second.tex);
    g_cache.clear();
    g_fonts.clear();
}
