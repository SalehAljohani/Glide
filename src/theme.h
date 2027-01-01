// Glide's look in one place: every size, corner, text style, colour and material the dock, labels, panels and menus use.
// Plain numbers only, no drawing or window types, so it doesn't matter which engine paints them.
// Sizes are in units at 100% size on a 100% scale screen.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace theme {

// ---- sizes
const float kPad = 6;          // dock: panel side to tile
const float kTile = 40;        // dock: one icon's square
const float kGap = 4;          // dock: between tiles
const float kDepth = kTile + 2 * kPad;
const float kIcon = 39;        // icon box; the art fills at most 84% of it, so it shows at 32
const float kSep = 9;          // room for a divider
const float kSepLine = 24;
const float kGlyph = 20;       // line icons
const float kMargin = 8;       // dock to screen edge, and panel to dock
const float kMark = 4;         // running dot; the active app's mark is kMarkLong along the dock
const float kMarkLong = 16;
const float kPanelPad = 8;     // panel side to card, and between cards
const float kPanelWidth = 320;
const float kCardPad = 12;     // card side to content
const float kLead = 32;        // column for the round button, icon or tick; text starts kCardPad after it
const float kRow = 40;         // one line of text
const float kRowTall = 56;     // two lines
const float kMenuRow = 36;
const float kInset = 4;        // hover highlight inside its row

// ---- text: two sizes, each with its line height; titles are the same size in semibold
const float kSmall = 12, kSmallLine = 16;
const float kBody = 14, kBodyLine = 20;

// ---- corners: an inner corner follows the outer one, so nested shapes stay parallel
inline float Inner(float outer, float pad) { return std::max(4.f, outer - pad); }

// ---- motion, in seconds
const float kDockIn = 0.26f, kDockOut = 0.2f, kDockOutFast = 0.1f;
const float kPanelIn = 0.18f;
const float kPanelTravel = 6;   // how far a panel moves while it opens

// ---- colours
struct Rgba { uint8_t r, g, b, a; };
enum class Material { Glass, Frosted, Solid };
static const wchar_t* const kMaterialNames[] = { L"Glass", L"Frosted", L"Solid" };   // panel and settings file

struct Look {
    Rgba tint;      // over the blurred background; the material itself when it is solid
    Rgba surface;   // the same material without blur, for menus and labels
    Rgba rim, edge; // light line inside the border, dark line outside it
    Rgba text, text2, off;
    Rgba card, hover, press, line, track;
    Rgba accent, onAccent;
    uint8_t shadow; // strength of each shadow layer
};
const Rgba kAttention = { 255, 160, 50, 255 };
const Rgba kClose = { 196, 43, 28, 255 };
const Rgba kWhite = { 255, 255, 255, 255 };

struct Preset { const wchar_t* name; Rgba base; };
static const Preset kAccents[] = { { L"Windows", {} }, { L"Blue", { 47, 111, 237, 255 } }, { L"Amber", { 245, 158, 11, 255 } }, { L"Rose", { 225, 29, 72, 255 } } };

inline float Luminance(Rgba c) {
    auto lin = [](uint8_t v) { float x = v / 255.f; return x <= 0.04045f ? x / 12.92f : powf((x + 0.055f) / 1.055f, 2.4f); };
    return 0.2126f * lin(c.r) + 0.7152f * lin(c.g) + 0.0722f * lin(c.b);
}
inline float Contrast(Rgba a, Rgba b) {
    float x = Luminance(a), y = Luminance(b);
    return (std::max(x, y) + 0.05f) / (std::min(x, y) + 0.05f);
}
// The accent made readable on a dark or light panel by changing only its lightness: mixing it with white instead
// washed dark accents out to grey.
inline Rgba ReadableAccent(Rgba c, bool dark) {
    float r = c.r / 255.f, g = c.g / 255.f, b = c.b / 255.f;
    float hi = std::max({ r, g, b }), lo = std::min({ r, g, b }), l = (hi + lo) / 2, d = hi - lo, h = 0, s = 0;
    if (d > 0.001f) {
        s = d / (1 - fabsf(2 * l - 1));
        h = hi == r ? (g - b) / d + (g < b ? 6 : 0) : hi == g ? (b - r) / d + 2 : (r - g) / d + 4;
    }
    if (s > 0.15f) s = std::min(0.9f, s * 1.2f);   // greys stay grey
    auto at = [&](float light) {
        float k = s * std::min(light, 1 - light);
        auto ch = [&](float n) {
            float q = fmodf(n + h * 2, 12.f);
            return (uint8_t)lroundf(255 * (light - k * std::max(-1.f, std::min({ q - 3, 9 - q, 1.f }))));
        };
        return Rgba{ ch(0), ch(8), ch(4), 255 };
    };
    const Rgba on = dark ? Rgba{ 60, 60, 70, 255 } : Rgba{ 240, 240, 244, 255 };
    l = dark ? std::max(l, 0.62f) : std::min(l, 0.42f);
    while (Contrast(at(l), on) < 4.5f && l > 0.05f && l < 0.95f) l += dark ? 0.02f : -0.02f;
    return at(l);
}

inline Look MakeLook(Material m, bool dark, Rgba accent) {
    Look k = {};
    if (dark) {
        k.tint = m == Material::Glass ? Rgba{ 20, 20, 34, 153 } : m == Material::Frosted ? Rgba{ 32, 32, 38, 219 } : Rgba{ 0, 0, 0, 255 };
        k.surface = m == Material::Glass ? Rgba{ 36, 36, 48, 255 } : m == Material::Frosted ? Rgba{ 36, 36, 42, 255 } : Rgba{ 0, 0, 0, 255 };
        k.rim = { 255, 255, 255, (uint8_t)(m == Material::Glass ? 70 : m == Material::Frosted ? 40 : 52) };
        k.edge = { 0, 0, 0, 130 };
        k.text = { 255, 255, 255, 255 }; k.text2 = { 255, 255, 255, 200 }; k.off = { 255, 255, 255, 130 };
        k.card = { 255, 255, 255, 20 }; k.hover = { 255, 255, 255, 34 }; k.press = { 255, 255, 255, 52 };
        k.line = { 255, 255, 255, 40 }; k.track = { 255, 255, 255, 64 };
        k.shadow = 16;
    } else {
        k.tint = m == Material::Glass ? Rgba{ 250, 248, 252, 158 } : m == Material::Frosted ? Rgba{ 246, 246, 249, 224 } : Rgba{ 251, 251, 253, 255 };
        k.surface = m == Material::Solid ? Rgba{ 251, 251, 253, 255 } : Rgba{ 246, 246, 249, 255 };
        k.rim = m == Material::Solid ? Rgba{ 0, 0, 0, 20 } : Rgba{ 255, 255, 255, 190 };
        k.edge = { 0, 0, 0, 46 };
        k.text = { 22, 22, 26, 255 }; k.text2 = { 22, 22, 26, 200 }; k.off = { 22, 22, 26, 130 };
        k.card = m == Material::Solid ? Rgba{ 0, 0, 0, 10 } : Rgba{ 255, 255, 255, 120 };
        k.hover = { 0, 0, 0, 22 }; k.press = { 0, 0, 0, 36 };
        k.line = { 0, 0, 0, 34 }; k.track = { 0, 0, 0, 52 };
        k.shadow = 9;
    }
    k.accent = ReadableAccent(accent, dark);
    const Rgba ink = { 10, 12, 18, 255 };
    k.onAccent = Contrast(k.accent, ink) > Contrast(k.accent, kWhite) ? ink : kWhite;
    return k;
}

}  // namespace theme
