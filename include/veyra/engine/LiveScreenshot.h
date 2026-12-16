// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "veyra/engine/PresentCapture.h"
#include "veyra/sink/ImageExportSink.h"
#include <future>
#include <chrono>
#include <optional>

namespace veyra::engine {

// One explicit screenshot of a real video frame. The presenter records the
// copy before releasing the frame lease. Only the writer maps CPU pixels.
class LiveScreenshot final : public PresentCapture {
public:
    struct Result {
        std::wstring path;
        std::wstring secondaryPath;
        bool hdr = false;
        bool convertedToSdr = false;
        bool saved = false;
    };

    void request(std::wstring path, sink::HdrScreenshotMode hdrMode = sink::HdrScreenshotMode::AutoSdr,
                 float hdrSourcePeakNits = 1000.0f, bool original = false);
    bool active() const;
    bool needsFrame() const override;
    bool needsOriginal() const { return needsFrame() && original_; }
    bool record(ID3D12GraphicsCommandList* list, const Frame& frame) override;
    void submitted(ID3D12Fence* fence, uint64_t value) override;
    void discarded() override;
    std::optional<Result> poll();
    std::optional<Result> finish();

private:
    std::wstring path_;
    sink::HdrScreenshotMode hdrMode_ = sink::HdrScreenshotMode::AutoSdr;
    float hdrSourcePeakNits_ = 1000.0f;
    bool original_ = false;
    bool capturedOriginalHdr_ = false;
    std::chrono::steady_clock::time_point deadline_{};
    sink::ImageReadback readback_;
    Microsoft::WRL::ComPtr<ID3D12Fence> fence_;
    uint64_t fenceValue_ = 0;
    std::future<Result> writer_;
    std::optional<Result> failed_;
};

} // namespace veyra::engine
