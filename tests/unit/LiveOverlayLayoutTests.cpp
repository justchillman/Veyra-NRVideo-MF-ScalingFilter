// SPDX-License-Identifier: GPL-3.0-only
// Overlay on source: a block's box (fractions of the picture the OCR read) must land on the same
// picture position for every window size, fullscreen, zoom, pan, rotation and display mode.
#include "veyra/ui/LiveOverlayLayout.h"
#include <cmath>
#include <iostream>
#include <stdexcept>

using namespace veyra;
static int checks = 0;
static void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
    ++checks;
}
static bool near(float a, float b, float eps = .05f) { return std::abs(a - b) < eps; }
static bool nearRect(const ui::OverlayRect& r, float x, float y, float w, float h, float eps = .05f) {
    return near(r.x, x, eps) && near(r.y, y, eps) && near(r.w, w, eps) && near(r.h, h, eps);
}

int main() {
    // black or white letters from the source text's colour
    check(ui::sourceLetterRgb(true, 0xF2F2F0, 0x123456) == 0xFFFFFFu && ui::sourceLetterRgb(true, 0xD4DAD7, 0x123456) == 0xFFFFFFu, "light source letters: white translation");
    check(ui::sourceLetterRgb(true, 0x2D2417, 0x123456) == 0x000000u && ui::sourceLetterRgb(true, 0x000000, 0x123456) == 0x000000u, "dark source letters: black translation");
    check(ui::sourceLetterRgb(true, 0xFFD030, 0) == 0xFFFFFFu && ui::sourceLetterRgb(true, 0x2040C0, 0xFFFFFF) == 0x000000u, "any other colour is only judged light or dark");
    check(ui::sourceLetterRgb(false, 0xFFFFFF, 0x123456) == 0x123456u, "an unknown source colour keeps the chosen colour");

    const ui::OverlayUv box{.25f, .5f, .75f, .6f}; // a block in the middle band of the picture
    engine::PreviewView view;

    // 16:9 picture on a 16:9 canvas: windowed and fullscreen are the same place in picture fractions
    auto windowed = ui::overlayDisplayRect(view, box, 1280, 720, 1920, 1080);
    auto full = ui::overlayDisplayRect(view, box, 1920, 1080, 1920, 1080);
    check(nearRect(windowed, 320, 360, 640, 72), "windowed 16:9");
    check(nearRect(full, 480, 540, 960, 108), "fullscreen 16:9");
    check(near(windowed.x / 1280, full.x / 1920) && near(windowed.y / 720, full.y / 1080) &&
          near(windowed.w / 1280, full.w / 1920) && near(windowed.h / 720, full.h / 1080), "same fractions of the canvas windowed and fullscreen");

    // the same box equals displayPoint, corner for corner
    {
        const auto a = view.displayPoint(box.u0, box.v0, 1280, 720, 1920, 1080), b = view.displayPoint(box.u1, box.v1, 1280, 720, 1920, 1080);
        check(near(windowed.x, a.first) && near(windowed.y, a.second) && near(windowed.right(), b.first) && near(windowed.bottom(), b.second),
              "agrees with PreviewView::displayPoint");
    }

    // 16:9 picture on a 21:9 canvas: pillarbox, the box moves in by the bar and scales by the height only
    auto wide = ui::overlayDisplayRect(view, box, 2560, 1080, 1920, 1080);
    check(nearRect(wide, (2560 - 1920) / 2.f + 480, 540, 960, 108), "pillarbox on a wider canvas");
    check(nearRect(ui::overlayPictureRect(view, 2560, 1080, 1920, 1080), 320, 0, 1920, 1080), "picture rectangle excludes the pillarbox bars");

    // 4:3 canvas: letterbox
    auto boxed = ui::overlayDisplayRect(view, box, 1024, 768, 1920, 1080);
    const float picH = 1024 * 1080.f / 1920, barY = (768 - picH) / 2;
    check(nearRect(boxed, 256, barY + picH * .5f, 512, picH * .1f), "letterbox on a 4:3 canvas");
    check(nearRect(ui::overlayPictureRect(view, 1024, 768, 1920, 1080), 0, barY, 1024, picH), "picture rectangle excludes the letterbox bars");

    // zoom 2x about the centre
    view.zoom = 2;
    auto zoom = ui::overlayDisplayRect(view, box, 1920, 1080, 1920, 1080);
    check(near(zoom.w, 1920) && near(zoom.h, 216) && near(zoom.centerX(), 960) && near(zoom.centerY(), 540 + (.55f - .5f) * 2160), "zoom 2x scales the box about the centre");
    check(ui::overlayPictureRect(view, 1920, 1080, 1920, 1080).w == 1920, "zoomed picture fills the canvas");
    // pan: the view centre moves right, the box moves left by the same amount of picture
    view.centerX = .6f;
    auto pan = ui::overlayDisplayRect(view, box, 1920, 1080, 1920, 1080);
    check(near(pan.x, zoom.x - .1f * 3840), "pan moves the box with the picture");
    view = {};

    // rotation: a quarter turn swaps the axes of the box
    view.userQuarterTurns = 1;
    auto turned = ui::overlayDisplayRect(view, {.0f, .0f, .5f, .1f}, 1080, 1920, 1920, 1080);
    // display = (1-v, u): u 0..0.5 -> y 0..0.5 of the canvas height, v 0..0.1 -> x 0.9..1.0 of the width
    check(nearRect(turned, 1080 * .9f, 0, 1080 * .1f, 1920 * .5f, .1f), "a quarter turn swaps the axes");
    for (unsigned q : {0u, 1u, 2u, 3u}) {
        engine::PreviewView r;
        r.userQuarterTurns = q;
        const float cw = (q & 1) ? 1080.f : 1920.f, ch = (q & 1) ? 1920.f : 1080.f;
        const auto rect = ui::overlayDisplayRect(r, box, cw, ch, 1920, 1080);
        const auto pic = ui::overlayPictureRect(r, cw, ch, 1920, 1080);
        check(rect.valid() && rect.x >= pic.x - .05f && rect.right() <= pic.right() + .05f && rect.y >= pic.y - .05f && rect.bottom() <= pic.bottom() + .05f,
              "a rotated box stays inside the picture");
        const auto c = r.displayPoint((box.u0 + box.u1) / 2, (box.v0 + box.v1) / 2, cw, ch, 1920, 1080);
        check(near(rect.centerX(), c.first) && near(rect.centerY(), c.second), "a rotated box is centred on its centre point");
    }
    view = {};
    view.rotationDegrees = 180;
    auto upside = ui::overlayDisplayRect(view, box, 1920, 1080, 1920, 1080);
    check(nearRect(upside, 1920 - 1440, 1080 - 648, 960, 108), "container rotation of 180 degrees");

    // adaptive wide mode: a full-width box fills the wide canvas, the centre box stays centred
    view = {};
    view.mode = engine::PreviewView::kAdaptiveWideMode;
    const auto adaptiveFull = ui::overlayPictureRect(view, 2560, 1080, 1920, 1080);
    check(near(adaptiveFull.w, 2560, .5f), "adaptive wide picture fills the canvas width");
    const auto adaptiveCenter = ui::overlayDisplayRect(view, {.45f, .5f, .55f, .6f}, 2560, 1080, 1920, 1080);
    check(near(adaptiveCenter.centerX(), 1280, .5f), "adaptive wide keeps the centre in the middle");

    // native pixels and integer scale
    view = {};
    view.mode = 1;
    auto native = ui::overlayDisplayRect(view, box, 1280, 720, 1920, 1080);
    check(nearRect(native, 640 - 960 + 480, 360 - 540 + 540, 960, 108), "native pixels: 1 picture pixel is 1 canvas pixel");
    view = {};
    view.upscaler = engine::PresentationUpscaler::Integer;
    auto integer = ui::overlayDisplayRect(view, box, 3840, 2160, 1920, 1080);
    check(nearRect(integer, 960, 1080, 1920, 216), "integer scale 2x");

    // degenerate input
    check(!ui::overlayDisplayRect(view, box, 0, 720, 1920, 1080).valid() && !ui::overlayDisplayRect(view, box, 1280, 720, 0, 1080).valid(), "no canvas, no rectangle");

    // font
    check(near(ui::overlayFontPixels(0, 30, 80, 2, 1080), 30), "mode 0 follows the Font size");
    check(near(ui::overlayFontPixels(1, 30, 80, 2, 1080), 34), "mode 1 follows the source line height");
    check(near(ui::overlayFontPixels(1, 30, 6, 1, 1080), 14), "never below 14 px");
    check(near(ui::overlayFontPixels(0, 6, 0, 1, 1080), 14), "never below 14 px (Font size)");
    check(near(ui::overlayFontPixels(1, 30, 900, 1, 1080), 270), "capped by a quarter of the picture height");
    check(near(ui::overlayTextWidth(100, 20, 1000), 160) && near(ui::overlayTextWidth(500, 20, 1000), 650) && near(ui::overlayTextWidth(2000, 20, 1000), 900),
          "text width: 1.3x the source, a few letters at least, inside the picture");

    // collisions
    const ui::OverlayRect bounds{0, 0, 1000, 600};
    auto apart = ui::overlaySeparate({{100, 100, 200, 50}, {100, 300, 200, 50}}, bounds, 4);
    check(nearRect(apart[0], 100, 100, 200, 50) && nearRect(apart[1], 100, 300, 200, 50), "rectangles that do not touch stay");
    auto pushed = ui::overlaySeparate({{100, 120, 200, 50}, {150, 100, 200, 50}}, bounds, 4);
    check(nearRect(pushed[1], 150, 100, 200, 50) && nearRect(pushed[0], 100, 154, 200, 50), "the lower one is moved below the upper");
    auto chain = ui::overlaySeparate({{0, 0, 100, 50}, {0, 10, 100, 50}, {0, 20, 100, 50}}, bounds, 0);
    check(near(chain[1].y, 50) && near(chain[2].y, 100), "a pile is laid out as a column");
    auto atBottom = ui::overlaySeparate({{0, 560, 100, 40}, {0, 570, 100, 40}}, bounds, 4);
    check(atBottom[1].bottom() <= 600.01f && atBottom[0].y >= 0, "a stack at the bottom stays on the picture");
    auto outside = ui::overlaySeparate({{-50, -20, 100, 50}}, bounds, 4);
    check(nearRect(outside[0], 0, 0, 100, 50), "a rectangle outside is brought inside");
    check(ui::overlaySeparate({}, bounds, 4).empty(), "nothing in, nothing out");

    std::cout << "Passed " << checks << " live overlay layout checks\n";
}
