// SPDX-License-Identifier: GPL-3.0-only
#include "veyra/engine/LiveScreenshot.h"
#include "veyra/Log.h"

#include <chrono>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <DirectXPackedVector.h>
#include <cwctype>
#include <filesystem>
#include <format>
#include <objbase.h>
#include <utility>

namespace veyra::engine {
namespace {
bool isJpegExtension(const std::wstring& path) {
    auto ext = std::filesystem::path(path).extension().wstring();
    for (auto& c : ext) c = std::towlower(c);
    return ext == L".jpg" || ext == L".jpeg";
}
LiveScreenshot::Result writeScreenshot(std::wstring path, sink::ImageReadback readback,
                                       sink::HdrScreenshotMode hdrMode, float hdrSourcePeakNits, bool original, bool originalHdr) {
    const bool hdr = original ? originalHdr : readback.format != DXGI_FORMAT_R8G8B8A8_UNORM;
    const auto result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(result)) {
        log::warn("image-save", std::format("live screenshot COM initialization failed hr=0x{:08X}", unsigned(result)));
        return {std::move(path), {}, hdr, false, false};
    }
    struct ComScope { ~ComScope() { CoUninitialize(); } } com;
    try {
        sink::RgbaImage raw;
        if (!sink::readImagePixels(readback, raw)) return {std::move(path), {}, hdr, false, false};
        readback.buffer.Reset();
        if (original && !hdr) {
            if (readback.format != DXGI_FORMAT_R16G16B16A16_FLOAT || raw.pixels.size() != size_t(raw.width)*raw.height*8) return {std::move(path), {}, false, false, false};
            sink::RgbaImage sdr; sdr.width=raw.width; sdr.height=raw.height; sdr.pixels.resize(size_t(raw.width)*raw.height*4);
            for(size_t i=0;i<size_t(raw.width)*raw.height;++i) {
                uint16_t half[4]; std::memcpy(half,raw.pixels.data()+i*8,8);
                for(size_t c=0;c<3;++c) {
                    float v=DirectX::PackedVector::XMConvertHalfToFloat(half[c]);
                    if(!std::isfinite(v)) v=0; v=std::clamp(v,0.0f,1.0f);
                    v=v<=0.0031308f ? 12.92f*v : 1.055f*std::pow(v,1.0f/2.4f)-0.055f;
                    sdr.pixels[i*4+c]=static_cast<uint8_t>(std::lround(v*255.0f));
                }
                sdr.pixels[i*4+3]=255;
            }
            const bool saved=sink::saveImage(path,sdr,isJpegExtension(path),sink::ImageAlpha::Opaque);
            return {std::move(path),{},false,false,saved};
        }
        if (hdr) {
            auto saved = sink::saveHdrFrame(path, raw, readback.format, hdrMode, hdrSourcePeakNits);
            if (saved.saved) {
                log::info("image-save", std::format("live HDR screenshot saved extent={}x{} mode={} convertedToSdr={} dual={}",
                    raw.width, raw.height, int(hdrMode), saved.convertedToSdr, !saved.secondaryPath.empty()));
            }
            return {std::move(saved.primaryPath), std::move(saved.secondaryPath), true, saved.convertedToSdr, saved.saved};
        }
        const bool saved = sink::saveImage(path, raw, isJpegExtension(path), sink::ImageAlpha::Opaque);
        if (saved) log::info("image-save", std::format("live screenshot saved extent={}x{} hdr=false", raw.width, raw.height));
        return {std::move(path), {}, false, false, saved};
    } catch (const std::exception& e) {
        log::warn("image-save", std::format("live screenshot write error: {}", e.what()));
        return {std::move(path), {}, hdr, false, false};
    }
}
}

void LiveScreenshot::request(std::wstring path, sink::HdrScreenshotMode hdrMode, float hdrSourcePeakNits, bool original) {
    path_ = std::move(path);
    original_ = original;
    deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    hdrMode_ = hdrMode;
    hdrSourcePeakNits_ = hdrSourcePeakNits;
}

bool LiveScreenshot::active() const {
    return !path_.empty() || writer_.valid() || failed_.has_value();
}

bool LiveScreenshot::needsFrame() const {
    return !path_.empty() && !readback_.buffer;
}

bool LiveScreenshot::record(ID3D12GraphicsCommandList* list, const Frame& frame) {
    if (!needsFrame() || frame.generated) return false;
    auto* texture=original_ ? frame.originalTexture : frame.texture;
    if(original_ && !texture) return false;
    capturedOriginalHdr_=frame.originalHdr;
    Microsoft::WRL::ComPtr<ID3D12Device> device;
    if (!texture || FAILED(texture->GetDevice(IID_PPV_ARGS(&device))) ||
        !sink::prepareImageReadback(device.Get(), texture, readback_)) {
        failed_ = Result{std::exchange(path_, {}), {}, frame.hdrMode != 0, false, false};
        return false;
    }
    sink::recordImageReadback(list, texture, readback_);
    return true;
}

void LiveScreenshot::submitted(ID3D12Fence* fence, uint64_t value) {
    if (readback_.buffer && !fence_) {
        fence_ = fence;
        fenceValue_ = value;
    }
}

void LiveScreenshot::discarded() {
    if (!fence_) readback_ = {};
}

std::optional<LiveScreenshot::Result> LiveScreenshot::poll() {
    if (failed_) return std::exchange(failed_, std::nullopt);
    if (needsFrame() && std::chrono::steady_clock::now() >= deadline_) {
        log::warn("image-save", "screenshot timed out waiting for a valid frame");
        return Result{std::exchange(path_, {}), {}, false, false, false};
    }
    if (fence_) {
        const auto completed = fence_->GetCompletedValue();
        if (completed == UINT64_MAX) {
            const bool hdr = readback_.format != DXGI_FORMAT_R8G8B8A8_UNORM;
            readback_ = {};
            fence_.Reset();
            return Result{std::exchange(path_, {}), {}, hdr, false, false};
        }
        if (completed >= fenceValue_) {
            fence_.Reset();
            const bool hdr = readback_.format != DXGI_FORMAT_R8G8B8A8_UNORM;
            auto captured = std::exchange(readback_, {});
            auto path = std::exchange(path_, {});
            const auto mode = hdrMode_;
            const float peak = hdrSourcePeakNits_;
            try {
                writer_ = std::async(std::launch::async, writeScreenshot, std::move(path), std::move(captured), mode, peak, original_, capturedOriginalHdr_);
            } catch (const std::exception& e) {
                log::warn("image-save", std::format("live screenshot writer start failed: {}", e.what()));
                return Result{{}, {}, hdr, false, false};
            }
        }
    }
    if (writer_.valid() && writer_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        return writer_.get();
    }
    return {};
}

std::optional<LiveScreenshot::Result> LiveScreenshot::finish() {
    if (auto result = poll()) return result;
    if (writer_.valid()) return writer_.get();
    return {};
}

} // namespace veyra::engine
