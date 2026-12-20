#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string_view>
#include <vector>
#include <windows.h>

namespace veyra::source {

// Diagnostic hand-off, set on the delivering thread just before the delivery callback runs:
// MFSampleExtension_DeviceTimestamp of the current sample (100 ns units), or 0 if absent.
inline thread_local int64_t g_mfDeviceTimestamp100ns = 0;

class MfCaptureVideo {
public:
    enum class Pixel { Nv12, Yuy2, Uyvy, P010, Rgb24, Mjpeg, LegacyAuto,
        Yvyu, Nv21, I420, Yv12, P016, Y210, P210, Rgb32, Rgb555, Rgb565,
        H264, Hevc, Av1, Vp9, Iyuv, Argb32, Hdyc,
        H264Lower, X264, Avc1, HevcLower, H265 };
    static constexpr bool compressed(Pixel pixel) {
        return pixel==Pixel::Mjpeg||pixel==Pixel::H264||pixel==Pixel::H264Lower||pixel==Pixel::X264||pixel==Pixel::Avc1||
            pixel==Pixel::Hevc||pixel==Pixel::HevcLower||pixel==Pixel::H265||pixel==Pixel::Av1||pixel==Pixel::Vp9;
    }
    // These subtypes have an offline native-packet/queue/decoder regression.
    // Other subtypes remain selectable in DirectShow and disabled here until
    // their packet framing and reset behavior are covered as well.
    static constexpr bool enabledCompressed(Pixel pixel) {
        return pixel==Pixel::Mjpeg||pixel==Pixel::H264||pixel==Pixel::Hevc;
    }
    struct Mode { unsigned width, height; double fps; Pixel pixel = Pixel::LegacyAuto; unsigned numerator = 0, denominator = 0; unsigned interlace = 0; };
    static constexpr Mode presets[]{{3840, 2160, 60}, {3840, 2160, 30}, {2560, 1440, 60},
        {2560, 1440, 30}, {1920, 1080, 60}, {1920, 1080, 30}};
    using Delivery = std::function<void(const uint8_t*, size_t, unsigned, bool, int64_t, int64_t, bool)>;
    using Error = std::function<void(HRESULT)>;

    struct Format {
        unsigned rateNumerator = 0;
        unsigned rateDenominator = 0;
        unsigned nominalRange = 0;
        unsigned chromaSiting = 0; // MF_MT_VIDEO_CHROMA_SITING; zero means unknown
        unsigned matrix = 0;
        unsigned primaries = 0;
        unsigned transfer = 0;
        Pixel sourcePixel = Pixel::LegacyAuto;
        Pixel outputPixel = Pixel::LegacyAuto;
        // Unmodified MF sequence header; codec decoder receives it together
        // with the native packet representation (Annex B or length-prefixed).
        std::vector<uint8_t> sequenceHeader;
    };

    MfCaptureVideo();
    ~MfCaptureVideo();
    static HRESULT listModes(std::wstring_view devicePath, std::wstring_view deviceName,
        std::vector<Mode>& modes);
    HRESULT configure(std::wstring_view devicePath, std::wstring_view deviceName,
        const Mode& mode, Format& format);
    HRESULT start(Delivery delivery, Error error);
    void stop() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
