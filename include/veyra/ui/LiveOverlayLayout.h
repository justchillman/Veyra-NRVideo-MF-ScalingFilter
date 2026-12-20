// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Where the translation of a text block goes when it is drawn over its source on the
// picture (live translation, "Overlay on source"). Portable geometry, no GDI+ and no Qt.
//
// A block's box is kept as fractions (u,v) of the picture the OCR read. It is mapped to the
// canvas on every draw with PreviewView::displayPoint, which already knows letterboxing,
// zoom, pan, fit/fill/native/adaptive-wide, rotation and integer scaling: the same picture
// position gives the same place windowed, fullscreen, on another monitor or at another zoom.
#include "veyra/engine/PreviewView.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace veyra::ui {

struct OverlayRect {
    float x = 0, y = 0, w = 0, h = 0;
    float right() const { return x + w; }
    float bottom() const { return y + h; }
    float centerX() const { return x + w * .5f; }
    float centerY() const { return y + h * .5f; }
    bool valid() const { return w > 0 && h > 0 && std::isfinite(x) && std::isfinite(y) && std::isfinite(w) && std::isfinite(h); }
};

struct OverlayUv { float u0 = 0, v0 = 0, u1 = 0, v1 = 0; };

// The rectangle spanned by the image's corners (u0,v0)-(u1,v1) on a canvas of cw x ch pixels
// showing an image of iw x ih. Corners are mapped one by one: a quarter turn swaps the axes.
inline OverlayRect overlayDisplayRect(const engine::PreviewView& view, OverlayUv uv, float cw, float ch, float iw, float ih) {
    if (!(cw > 0 && ch > 0 && iw > 0 && ih > 0)) return {};
    const auto a = view.displayPoint(uv.u0, uv.v0, cw, ch, iw, ih);
    const auto b = view.displayPoint(uv.u1, uv.v0, cw, ch, iw, ih);
    const auto c = view.displayPoint(uv.u0, uv.v1, cw, ch, iw, ih);
    const auto d = view.displayPoint(uv.u1, uv.v1, cw, ch, iw, ih);
    const float x0 = std::min({a.first, b.first, c.first, d.first}), x1 = std::max({a.first, b.first, c.first, d.first});
    const float y0 = std::min({a.second, b.second, c.second, d.second}), y1 = std::max({a.second, b.second, c.second, d.second});
    if (!(std::isfinite(x0) && std::isfinite(x1) && std::isfinite(y0) && std::isfinite(y1))) return {};
    return {x0, y0, x1 - x0, y1 - y0};
}

inline OverlayRect overlayIntersect(const OverlayRect& a, const OverlayRect& b) {
    const float x0 = std::max(a.x, b.x), y0 = std::max(a.y, b.y);
    const float x1 = std::min(a.right(), b.right()), y1 = std::min(a.bottom(), b.bottom());
    if (!(x1 > x0 && y1 > y0)) return {};
    return {x0, y0, x1 - x0, y1 - y0};
}

// The part of the picture that is on the canvas (letterbox bars and what zoom pushed out of view excluded).
inline OverlayRect overlayPictureRect(const engine::PreviewView& view, float cw, float ch, float iw, float ih) {
    return overlayIntersect(overlayDisplayRect(view, {0, 0, 1, 1}, cw, ch, iw, ih), {0, 0, cw, ch});
}

// Moves a rectangle inside bounds (it is made smaller when it does not fit).
inline OverlayRect overlayClamp(OverlayRect r, const OverlayRect& bounds) {
    r.w = std::min(r.w, bounds.w);
    r.h = std::min(r.h, bounds.h);
    r.x = std::clamp(r.x, bounds.x, std::max(bounds.x, bounds.right() - r.w));
    r.y = std::clamp(r.y, bounds.y, std::max(bounds.y, bounds.bottom() - r.h));
    return r;
}

constexpr float kOverlayMinFontPx = 14.0f;

// Font size in screen pixels. mode 0: the user's Font size; mode 1: follows the height of one
// line of the source text (a little smaller, so the translation fits the box). Never below ~14 px.
inline float overlayFontPixels(int mode, float userFontPx, float sourceHeightPx, unsigned lines, float pictureHeightPx) {
    float px = userFontPx;
    if (mode == 1 && sourceHeightPx > 0) px = sourceHeightPx / float(std::max(1u, lines)) * 0.85f;
    if (pictureHeightPx > 0) px = std::min(px, pictureHeightPx * .25f);
    return std::max(px, kOverlayMinFontPx);
}

// Width the translated text may take: about 1.3 times its source (it may be longer), centred on it,
// but never narrower than a few letters nor wider than the picture.
inline float overlayTextWidth(float sourceWidthPx, float fontPx, float pictureWidthPx) {
    const float wanted = std::max(sourceWidthPx * 1.3f, fontPx * 8.0f);
    return std::max(1.0f, std::min(wanted, pictureWidthPx * .9f));
}

// Keeps rectangles off each other: from the top down, a rectangle that overlaps one already
// placed is moved below it; then everything is kept inside bounds (a stack that does not fit is
// moved up as a whole against the bottom edge, before it is clamped).
inline std::vector<OverlayRect> overlaySeparate(std::vector<OverlayRect> rects, const OverlayRect& bounds, float gap) {
    std::vector<size_t> order(rects.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return rects[a].y < rects[b].y; });
    std::vector<size_t> placed;
    for (const size_t i : order) {
        auto& r = rects[i];
        r = overlayClamp(r, bounds);
        for (size_t pass = 0; pass <= placed.size(); ++pass) {
            bool moved = false;
            for (const size_t j : placed) {
                const auto& p = rects[j];
                if (std::min(r.right(), p.right()) - std::max(r.x, p.x) <= 0) continue;
                if (std::min(r.bottom(), p.bottom()) - std::max(r.y, p.y) <= 0) continue;
                r.y = p.bottom() + gap;
                moved = true;
            }
            if (!moved) break;
        }
        if (r.bottom() > bounds.bottom()) r.y = std::max(bounds.y, bounds.bottom() - r.h); // may overlap now: better than leaving the picture
        placed.push_back(i);
    }
    return rects;
}

// The translation's letters in black or white only, whichever the source text is not: light source letters (brightness >= 128 of 255) give
// white, dark ones black. Other colours make a translation hard to read. `fallback` (0xRRGGBB) when the source colour is not known.
inline uint32_t sourceLetterRgb(bool hasColor, uint32_t sourceRgb, uint32_t fallback) {
    if (!hasColor) return fallback;
    const uint32_t brightness = (((sourceRgb >> 16) & 0xFFu) * 2126u + ((sourceRgb >> 8) & 0xFFu) * 7152u + (sourceRgb & 0xFFu) * 722u) / 10000u;
    return brightness >= 128u ? 0xFFFFFFu : 0x000000u;
}

// The border colour "Auto": the one of black and white that contrasts with the letters (dark letters get a white border, light ones a black one).
inline uint32_t autoOutline(uint32_t fillRgb) {
    const unsigned brightness = (((fillRgb >> 16) & 0xFFu) * 2126u + ((fillRgb >> 8) & 0xFFu) * 7152u + (fillRgb & 0xFFu) * 722u) / 10000u;
    return brightness >= 128u ? 0x000000u : 0xFFFFFFu;
}

// How the capture translation (the C key) looks. Fixed: it does not follow the live translation's settings (Sub background, Blur strength,
// Shadow offset, Text outline and its colour, Overlay font size, the colour from the source) and has no settings of its own.
// The letters are sized like the live translation's "Match source text": from the height of the source line, not from the Font size.
struct CaptureTranslationStyle {
    static constexpr int background = 3;        // Smudge
    static constexpr int blurStrength = 100;    // percent
    static constexpr double shadowOffset = 1.0; // px
    static constexpr double outline = 0.0;      // px (the colour is Auto)
    static constexpr int fontMode = 1;          // Match source text (1); 0 would be the Font size
};

} // namespace veyra::ui
