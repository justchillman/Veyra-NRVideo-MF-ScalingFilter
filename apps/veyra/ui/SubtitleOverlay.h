#pragma once

// Layered subtitle overlay. One cue can carry several lines and a full style
// (font/size/colour/outline/shadow/background/alignment) coming from ASS/SSA or
// from the viewer's global preferences. Primary and secondary (dual language)
// lines are stacked bottom-up by the caller.
#include <windows.h>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "veyra/engine/GpuOverlay.h"
#include "veyra/engine/Subtitles.h"
#include "veyra/engine/PreviewView.h"
#include "veyra/ui/GameSubLayout.h"

namespace veyra::ui {
class AssSubtitleRenderer;
// Overlay on source: the line is drawn over the box (fractions of the picture) its source text
// was read from, wherever that is on the canvas (SubtitleView.preview maps it).
struct SubtitleAnchor {
    double u0=0,v0=0,u1=0,v1=0;
    unsigned lines=1;                  // lines of the source text
    double lineHeight=0;               // one line, fraction of the picture height (0: unknown)
};
struct SubtitleLine {
    std::wstring text;                 // '\n' separated
    engine::SubtitleStyle style;
    int alignOverride=0;               // {\anN}, 0 = style alignment
    double posX=-1,posY=-1;            // {\pos(x,y)} normalised to 0..1 (or -1)
    bool secondary=false;
    std::shared_ptr<const engine::SubtitleBitmapFrame> bitmap;
    // ASS/SSA track drawn by libass (builds that link it): the whole script is
    // rendered at assTimeMs inside the video area; `text` is only diagnostics.
    std::shared_ptr<const engine::SubtitleAssData> ass;
    double assTimeMs=0;
    bool liveCaption=false;
    GameSubSource gameSubSource = GameSubSource::Unknown;
    std::wstring gameSubSourceLabelOverride;
    int maximumLines=0;                // Live captions may ellipsize to this many lines.
    std::optional<double> scaleOverride;
    std::optional<double> shadowOffset; // logical pixels. 0 explicitly disables the shadow.
    // Live captions: an opaque black border of this thickness (logical pixels, as seen outside the letters). 0 none; unset: the usual thin one.
    std::optional<double> outlineThickness;
    // Live captions: the colour of the border (0xRRGGBB); unset: black.
    std::optional<uint32_t> outlineRgb;
    std::optional<SubtitleAnchor> anchor; // live translation over its source text
    // The translation of one screen made by the capture key (C): drawn beside the live one with an appearance of its own. Each of these, when set,
    // replaces the same field of SubtitleView for this line only; `snapshot` lines are also not hidden by the hide key.
    bool snapshot=false;
    std::optional<int> overlayBackground, overlayFontMode, overlayBlurStrength;
};
struct SubtitleView {
    double liveX=-1,liveY=-1;          // Normalized position of the entire live-caption block.
    double scale=1.0;                  // viewer size multiplier
    std::wstring fontOverride;         // empty = keep the style font
    bool outline=true;
    bool background=false;
    int bottomMargin=0;                // extra logical pixels above the bar
    int blockGap=6;                    // gap between the two languages
    int targetLines=2;                 // used only by the explicit fit-to-lines option
    bool fitToLines=false;             // otherwise preserve authored/user font size
    engine::PreviewView preview;
    double videoWidth=0,videoHeight=0;
    std::optional<GameSubAppearance> gameSub; // Only applies to liveCaption lines, never to authored subtitles.
    int controlsInset=0;                      // Logical pixels covered by Veyra's playback controls.
    // Lines with an anchor: 0 text only, 1 blur (not drawn yet: a dark box stands in), 2 black box.
    int overlayBackground=0;
    int overlayOpacity=85;                    // percent, of the black box
    int overlayFontMode=0;                    // 0 the live Font size, 1 follows the source text height
    int overlayBlurStrength=50;               // percent: how far the blur reaches (about a line of the source text at 50)
    // The part of the picture that is read for the on-screen text (fractions u0,v0,u1,v1), outlined while the settings are open; unset: none.
    std::optional<std::array<double,4>> regionFrame;
    // The capture translation (the C key) is being read and translated: a turning ring on the picture. The step (0..11) is where the ring is; -1: none.
    int captureSpinner=-1;
    bool captureSpinnerTop=false;             // the ring at the top centre (nothing found to put dots on yet)
    // Text waiting for its translation (the capture translation's, or the live overlay's): a wave of dots on each (fractions u0,v0,u1,v1), each at its own step.
    std::vector<std::array<double,4>> captureSpinnerBoxes;
    bool overlayBlurAvailable=true;           // the compositor can blur; false: a dark box takes its place
};
class SubtitleRasterizer {
public:
    SubtitleRasterizer();
    ~SubtitleRasterizer();
    SubtitleRasterizer(const SubtitleRasterizer&) = delete;
    SubtitleRasterizer& operator=(const SubtitleRasterizer&) = delete;

    // Rasterizes lines into a tight-cropped premultiplied BGRA8 GpuOverlayImage.
    // Sets unchanged=true and leaves outImage untouched if signature is unchanged.
    // Sets outImage=nullptr (unchanged=false) when lines become empty.
    void rasterize(int width, int height, UINT dpi,
                   const std::vector<SubtitleLine>& lines, const SubtitleView& view,
                   std::shared_ptr<const engine::GpuOverlayImage>& outImage,
                   bool& unchanged);
    void clearCache();

private:
    friend void updateSubtitleOverlay(HWND,const std::vector<SubtitleLine>&,const SubtitleView&);
    bool renderToDib(int width, int height, UINT dpi,
                     const std::vector<SubtitleLine>& lines, const SubtitleView& view,
                     bool& unchanged);
    void resetSignature();

    std::wstring lastSignature_;
    std::vector<std::shared_ptr<const engine::SubtitleBitmapFrame>> lastBitmaps_;
    std::array<std::unique_ptr<AssSubtitleRenderer>, 2> assRenderers_;
    uint64_t assGeneration_ = 0;
    HBITMAP cachedBitmap_ = nullptr;
    void* cachedBits_ = nullptr;
    int cachedW_ = 0;
    int cachedH_ = 0;
    int lastDirtyTop_ = 0;
    int lastDirtyBottom_ = 0; // exclusive [lastDirtyTop_, lastDirtyBottom_)
    std::vector<engine::OverlayBlurRect> blurRects_; // canvas pixels, of the image last rendered
    bool hadContent_ = false;
};

HWND createSubtitleOverlay(HWND parent);
void updateSubtitleOverlay(HWND,const std::vector<SubtitleLine>&,const SubtitleView&);
} // namespace veyra::ui
