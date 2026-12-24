// Online play's text over the picture: news near the top ("Luigi joined"), who is playing at the right, and the names
// over the other players. The places are those of sms-pc-port's (MIT, platform/gx/src/gx_ext_overlay.cpp); the letters
// are Inter (SIL Open Font License 1.1), as it carries them.
#include <pthread.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>
#include <mutex>
#include <string>
#include <vector>
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "third_party/stb_truetype.h"
#include "third_party/inter_ascii.h"
#include "sms_gx/gx_pc.h"
#include "gx_text.h"

namespace {
std::mutex s_lock;
std::string s_panel[GXPC_EXT_OVERLAY_PANELS];
GXPCLabel s_label[GXPC_MAX_LABELS];
pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;  // the game sets these, the drawing's thread shows them
struct Lock { Lock() { pthread_mutex_lock(&s_lock); } ~Lock() { pthread_mutex_unlock(&s_lock); } };
int s_labels;
struct Kept { std::string text; int size = 0, fade = 0; } s_kept[gx::TEXTS];
gx::TextPicture s_picture[gx::TEXTS];
static_assert(GXPC_EXT_OVERLAY_PANELS + GXPC_MAX_LABELS == gx::TEXTS, "a place for each");

const stbtt_fontinfo& font() {
    static stbtt_fontinfo f;
    static bool ready;
    if (!ready) { ready = true; stbtt_InitFont(&f, kInterMedium, 0); }
    return f;
}
float widthOf(const std::string& t, float scale) {
    float x = 0;
    for (unsigned char c : t) { int a, l; stbtt_GetCodepointHMetrics(&font(), c, &a, &l); x += a * scale; }
    return x;
}
// "#rrggbb " in front of a line is its colour
uint32_t takeColour(std::string& t, uint32_t colour) {
    unsigned rgb;
    if (t.size() < 8 || t[0] != '#' || t[7] != ' ' || sscanf(t.c_str() + 1, "%6x", &rgb) != 1) return colour;
    t.erase(0, 8);
    return rgb;
}
void over(uint32_t& p, uint32_t rgb, int a) {  // not multiplied by its alpha, so that the blend is the usual one
    const int below = p >> 24, all = a + below * (255 - a) / 255;
    if (!all) return;
    uint32_t out = uint32_t(all) << 24;
    for (int s = 0; s < 24; s += 8) {
        const int n = rgb >> s & 255, o = p >> s & 255;
        out |= uint32_t((n * a + o * (all - a)) / all) << s;
    }
    p = out;
}
void write(gx::TextPicture& p, float x, int base, const std::string& t, float scale, uint32_t rgb, int alpha) {
    static std::vector<uint8_t> glyph;
    for (unsigned char c : t) {
        int a, l, x0, y0, x1, y1;
        stbtt_GetCodepointHMetrics(&font(), c, &a, &l);
        const float part = x - floorf(x);
        stbtt_GetCodepointBitmapBoxSubpixel(&font(), c, scale, scale, part, 0, &x0, &y0, &x1, &y1);
        const int w = x1 - x0, h = y1 - y0;
        if (w > 0 && h > 0) {
            glyph.assign(size_t(w) * h, 0);
            stbtt_MakeCodepointBitmapSubpixel(&font(), glyph.data(), w, h, w, scale, scale, part, 0, c);
            for (int j = 0; j < h; j++)
                for (int i = 0; i < w; i++) {
                    const int X = int(floorf(x)) + x0 + i, Y = base + y0 + j;
                    if (X >= 0 && Y >= 0 && X < p.w && Y < p.h && glyph[size_t(j) * w + i]) over(p.argb[size_t(Y) * p.w + X], rgb, glyph[size_t(j) * w + i] * alpha / 255);
                }
        }
        x += a * scale;
    }
}
// The lines on a dark plate with round corners
void compose(gx::TextPicture& p, const std::string& text, int size, int most, bool middle, int fade) {
    const float scale = stbtt_ScaleForPixelHeight(&font(), float(size));
    int up, down, gap;
    stbtt_GetFontVMetrics(&font(), &up, &down, &gap);
    struct Line { std::string t; uint32_t rgb; float w; };
    std::vector<Line> lines;
    std::string all = text;
    const uint32_t colour = takeColour(all, 0xFFFFFF);
    for (size_t at = 0; at <= all.size();) {
        const size_t end = std::min(all.find('\n', at), all.size());
        std::string t = all.substr(at, end - at);
        const uint32_t rgb = takeColour(t, colour);
        while (widthOf(t, scale) > most) {  // wrapped at a space
            size_t cut = t.size();
            do cut = cut ? t.rfind(' ', cut - 1) : std::string::npos; while (cut != std::string::npos && cut && widthOf(t.substr(0, cut), scale) > most);
            if (cut == std::string::npos || !cut) break;
            lines.push_back(Line{t.substr(0, cut), rgb, 0});
            t.erase(0, cut + 1);
        }
        lines.push_back(Line{t, rgb, 0});
        at = end + 1;
    }
    float widest = 0;
    for (Line& l : lines) widest = std::max(widest, l.w = widthOf(l.t, scale));
    const int step = size * 5 / 4, padX = size * 2 / 3, padY = size / 3;
    p.w = std::min(int(ceilf(widest)) + 2 * padX, 1920);
    p.h = std::min(step * int(lines.size()) + 2 * padY, 1080);
    p.argb.assign(size_t(p.w) * p.h, 0);
    const float r = std::min(size * 0.6f, p.h * 0.5f);
    for (int y = 0; y < p.h; y++)
        for (int x = 0; x < p.w; x++) {
            const float dx = std::max({r - (x + 0.5f), x + 0.5f - (p.w - r), 0.0f}), dy = std::max({r - (y + 0.5f), y + 0.5f - (p.h - r), 0.0f});
            const float in = std::min(1.0f, std::max(0.0f, r - sqrtf(dx * dx + dy * dy) + 0.5f));
            p.argb[size_t(y) * p.w + x] = uint32_t(in * 175 * fade / 16) << 24 | 0x0C141C;
        }
    for (size_t i = 0; i < lines.size(); i++)
        write(p, middle ? (p.w - lines[i].w) / 2 : float(padX), padY + step * int(i) + (step - size) / 2 + int(up * scale + 0.5f), lines[i].t, scale, lines[i].rgb, 255 * fade / 16);
}
}

namespace gx {
TextPicture* textPictures(int screenW, int screenH, int pw) {
    Lock lock;
    std::lock_guard<std::mutex> hold(s_lock);
    for (int i = 0; i < TEXTS; i++) {
        TextPicture& p = s_picture[i];
        Kept& k = s_kept[i];
        const int n = i - GXPC_EXT_OVERLAY_PANELS;
        const bool name = n >= 0, banner = i == GXPC_EXT_OVERLAY_BANNER;
        std::string text;
        int fade = 16;
        if (!name) text = s_panel[i];
        else if (n < s_labels) {
            text.assign(s_label[n].text, strnlen(s_label[n].text, sizeof s_label[n].text));
            fade = std::max(0, std::min(16, int(s_label[n].alpha * 16 + 0.5f)));
        }
        p.changed = false;
        if (text.empty() || !fade) { p.w = 0; k.text.clear(); continue; }
        const int size = std::max(14, screenH / (banner ? 14 : 30));
        if (!p.w || text != k.text || size != k.size || fade != k.fade) {
            k.text = text; k.size = size; k.fade = fade;
            compose(p, text, size, pw * (banner ? 8 : 6) / 10, name || banner || i == GXPC_EXT_OVERLAY_NOTICE, fade);
            p.changed = true;
        }
        const int left = (screenW - pw) / 2, margin = screenH / 20;
        if (name) {
            p.x = left + int(s_label[n].x * pw) - p.w / 2;
            p.y = int(s_label[n].y * screenH) - p.h;
        } else {
            p.x = i == GXPC_EXT_OVERLAY_STATUS ? left + pw - p.w - margin : i == GXPC_EXT_OVERLAY_BOARD ? left + margin : (screenW - p.w) / 2;
            p.y = screenH * (banner ? 36 : i == GXPC_EXT_OVERLAY_NOTICE ? 20 : 27) / 100;
        }
    }
    return s_picture;
}
}

extern "C" void GXPC_ExtOverlayLabels(const GXPCLabel* labels, int count) {
    Lock lock;
    std::lock_guard<std::mutex> hold(s_lock);
    s_labels = labels ? std::max(0, std::min(count, GXPC_MAX_LABELS)) : 0;
    if (s_labels) memcpy(s_label, labels, sizeof(GXPCLabel) * s_labels);
}
extern "C" void GXPC_ExtOverlaySet(int panel, const char* text) {
    Lock lock;
    if (panel < 0 || panel >= GXPC_EXT_OVERLAY_PANELS) return;
    std::lock_guard<std::mutex> hold(s_lock);
    if (s_panel[panel] != (text ? text : "")) s_panel[panel] = text ? text : "";
}
