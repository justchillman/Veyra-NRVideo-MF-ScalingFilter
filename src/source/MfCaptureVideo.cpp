#include "veyra/source/MfCaptureVideo.h"
#include "veyra/source/CaptureFrameRate.h"
#include "veyra/source/MfCaptureBuffer.h"
#include "veyra/source/MfCaptureIdentity.h"
#include "veyra/Log.h"
#include <mfapi.h>
#include <mfidl.h>
#include <mferror.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include <wrl/implements.h>
#include <algorithm>
#include <cmath>
#include <format>
#include <mutex>
#include <numeric>
#include <string>
#include <utility>

namespace veyra::source {
using Microsoft::WRL::ComPtr;
namespace {

constexpr DWORD videoStream = MF_SOURCE_READER_FIRST_VIDEO_STREAM;

using Pixel = MfCaptureVideo::Pixel;
constexpr GUID fourccSubtype(char a,char b,char c,char d) {
    return GUID{uint32_t(uint8_t(a))|(uint32_t(uint8_t(b))<<8)|(uint32_t(uint8_t(c))<<16)|(uint32_t(uint8_t(d))<<24),0,0x10,{0x80,0,0,0xaa,0,0x38,0x9b,0x71}};
}

bool pixelForSubtype(REFGUID subtype, Pixel& pixel)
{
    if (subtype == MFVideoFormat_NV12) pixel = Pixel::Nv12;
    else if (subtype == MFVideoFormat_YUY2) pixel = Pixel::Yuy2;
    else if (subtype == MFVideoFormat_UYVY) pixel = Pixel::Uyvy;
    else if (subtype == MFVideoFormat_P010) pixel = Pixel::P010;
    else if (subtype == MFVideoFormat_RGB24) pixel = Pixel::Rgb24;
    else if (subtype == MFVideoFormat_MJPG) pixel = Pixel::Mjpeg;
    else if (subtype == MFVideoFormat_YVYU) pixel = Pixel::Yvyu;
    else if (subtype == MFVideoFormat_NV21) pixel = Pixel::Nv21;
    else if (subtype == MFVideoFormat_I420) pixel = Pixel::I420;
    else if (subtype == MFVideoFormat_IYUV) pixel = Pixel::Iyuv;
    else if (subtype == MFVideoFormat_YV12) pixel = Pixel::Yv12;
    else if (subtype == MFVideoFormat_P016) pixel = Pixel::P016;
    else if (subtype == MFVideoFormat_Y210) pixel = Pixel::Y210;
    else if (subtype == MFVideoFormat_P210) pixel = Pixel::P210;
    else if (subtype == MFVideoFormat_RGB32) pixel = Pixel::Rgb32;
    else if (subtype == MFVideoFormat_ARGB32) pixel = Pixel::Argb32;
    else if (subtype == MFVideoFormat_RGB555) pixel = Pixel::Rgb555;
    else if (subtype == MFVideoFormat_RGB565) pixel = Pixel::Rgb565;
    else if (subtype == MFVideoFormat_H264) pixel = Pixel::H264;
    else if (subtype == fourccSubtype('h','2','6','4')) pixel = Pixel::H264Lower;
    else if (subtype == fourccSubtype('X','2','6','4')) pixel = Pixel::X264;
    else if (subtype == fourccSubtype('a','v','c','1')) pixel = Pixel::Avc1;
    else if (subtype == MFVideoFormat_HEVC) pixel = Pixel::Hevc;
    else if (subtype == fourccSubtype('h','e','v','c')) pixel = Pixel::HevcLower;
    else if (subtype == fourccSubtype('H','2','6','5')) pixel = Pixel::H265;
    else if (subtype == MFVideoFormat_AV1) pixel = Pixel::Av1;
    else if (subtype == MFVideoFormat_VP90) pixel = Pixel::Vp9;
    else if (subtype == fourccSubtype('H','D','Y','C')) pixel = Pixel::Hdyc;
    else return false;
    return true;
}

bool semiplanar(Pixel pixel) { return pixel == Pixel::Nv12 || pixel == Pixel::Nv21 || pixel == Pixel::I420 || pixel==Pixel::Iyuv || pixel == Pixel::Yv12 || pixel == Pixel::P010 || pixel == Pixel::P016 || pixel == Pixel::P210; }
bool compressed(Pixel pixel) { return MfCaptureVideo::compressed(pixel); }
bool validDimensions(Pixel pixel,unsigned width,unsigned height) {
    if(!width||!height||width>3840||height>2160)return false;
    if(pixel==Pixel::Rgb24||pixel==Pixel::Rgb32||pixel==Pixel::Argb32||pixel==Pixel::Rgb555||pixel==Pixel::Rgb565)return true;
    if(width%2)return false;
    if(pixel==Pixel::Yuy2||pixel==Pixel::Uyvy||pixel==Pixel::Hdyc||pixel==Pixel::Yvyu||pixel==Pixel::Y210||pixel==Pixel::P210)return true;
    return height%2==0;
}
unsigned alignment(Pixel pixel) { return pixel==Pixel::P010||pixel==Pixel::P016||pixel==Pixel::P210||pixel==Pixel::Y210||pixel==Pixel::I420||pixel==Pixel::Iyuv||pixel==Pixel::Yv12 ? 2u : 1u; }
unsigned rowBytes(Pixel pixel, unsigned width)
{
    return width * (pixel == Pixel::Rgb32||pixel==Pixel::Argb32||pixel==Pixel::Y210 ? 4u : pixel == Pixel::Rgb24 ? 3u : pixel == Pixel::Nv12||pixel==Pixel::Nv21||pixel==Pixel::I420||pixel==Pixel::Iyuv||pixel==Pixel::Yv12 ? 1u : 2u);
}

std::wstring attributeString(IMFAttributes* attrs, REFGUID key)
{
    wchar_t* value = nullptr;
    if (FAILED(attrs->GetAllocatedString(key, &value, nullptr))) return {};
    const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> owned(value, CoTaskMemFree);
    return std::wstring(owned.get());
}

HRESULT findCamera(std::wstring_view path, std::wstring_view name, ComPtr<IMFActivate>& result)
{
    ComPtr<IMFAttributes> attrs;
    HRESULT hr = MFCreateAttributes(&attrs, 1);
    if (SUCCEEDED(hr)) hr = attrs->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    IMFActivate** devices = nullptr;
    UINT32 count = 0;
    if (SUCCEEDED(hr)) hr = MFEnumDeviceSources(attrs.Get(), &devices, &count);
    if (FAILED(hr)) return hr;
    struct Devices {
        IMFActivate** list;
        UINT32 count;
        ~Devices() { for (UINT32 i = 0; i < count; ++i) list[i]->Release(); CoTaskMemFree(list); }
    } owned{devices, count};

    ComPtr<IMFActivate> byName;
    unsigned nameMatches = 0;
    MfIdentityMatches matches;
    for (UINT32 i = 0; i < count; ++i) {
        const auto link = attributeString(devices[i], MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK);
        matches.add(path,link,i);
        if (mfIdentityTextEqual(attributeString(devices[i], MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME), name)) {
            byName = devices[i];
            ++nameMatches;
        }
    }
    if(!path.empty()){
        const auto match=matches.selected();
        if(!match)return MF_E_NOT_FOUND;
        result=devices[*match];
        if(!matches.exact)log::info("capture-mf","matched unique MF video interface by full PnP hardware instance");
        return S_OK;
    }
    // A stable device path must never silently bind to a different camera.
    if (nameMatches != 1) return MF_E_NOT_FOUND;
    log::info("capture-mf", "matched the unique Media Foundation device by friendly name");
    result = std::move(byName);
    return S_OK;
}

bool readMode(IMFMediaType* type, unsigned width, unsigned height, double fps, GUID& subtype,
    UINT32& numerator, UINT32& denominator, unsigned expectedInterlace)
{
    UINT32 w = 0, h = 0, interlace = MFVideoInterlace_Unknown;
    type->GetUINT32(MF_MT_INTERLACE_MODE, &interlace);
    return SUCCEEDED(type->GetGUID(MF_MT_SUBTYPE, &subtype)) &&
        (interlace == expectedInterlace ||
         ((interlace == MFVideoInterlace_Unknown || interlace == MFVideoInterlace_Progressive) &&
          (expectedInterlace == MFVideoInterlace_Unknown || expectedInterlace == MFVideoInterlace_Progressive))) &&
        SUCCEEDED(MFGetAttributeSize(type, MF_MT_FRAME_SIZE, &w, &h)) && w == width && h == height &&
        SUCCEEDED(MFGetAttributeRatio(type, MF_MT_FRAME_RATE, &numerator, &denominator)) &&
        numerator != 0 && denominator != 0 &&
        captureFrameRateMatches(fps, captureFrameInterval(double(numerator) / denominator));
}

class ReaderCallback final : public Microsoft::WRL::RuntimeClass<
    Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IMFSourceReaderCallback> {
public:
    ReaderCallback(unsigned width, unsigned height) : width_(width), height_(height) {}

    void setLayout(Pixel pixel, LONG stride) { pixel_ = pixel; defaultStride_ = stride; }

    HRESULT start(IMFSourceReader* reader, MfCaptureVideo::Delivery delivery, MfCaptureVideo::Error error)
    {
        std::lock_guard lock(mutex_);
        reader_ = reader;
        delivery_ = std::move(delivery);
        error_ = std::move(error);
        const HRESULT hr = request();
        if (FAILED(hr)) reader_ = nullptr;
        return hr;
    }

    void detach()
    {
        std::lock_guard lock(mutex_);
        reader_ = nullptr;
        delivery_ = {};
        error_ = {};
    }

    STDMETHODIMP OnReadSample(HRESULT status, DWORD, DWORD flags, LONGLONG timestamp, IMFSample* sample) override
    {
        std::lock_guard lock(mutex_);
        if (!reader_) return S_OK;
        if (SUCCEEDED(status) && (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM |
            MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED | MF_SOURCE_READERF_NATIVEMEDIATYPECHANGED))) {
            status = MF_E_INVALIDMEDIATYPE;
        }
        if (SUCCEEDED(status) && sample) {
            try {
                if (!publish(sample, timestamp)) status = MF_E_INVALIDMEDIATYPE;
            } catch (...) {
                status = E_FAIL;
            }
        }
        if (SUCCEEDED(status)) status = request();
        if (FAILED(status)) {
            reader_ = nullptr;
            error_(status);
        }
        return S_OK;
    }

    STDMETHODIMP OnEvent(DWORD, IMFMediaEvent*) override { return S_OK; }
    STDMETHODIMP OnFlush(DWORD) override { return S_OK; }

private:
    HRESULT request() { return reader_->ReadSample(videoStream, 0, nullptr, nullptr, nullptr, nullptr); }
    bool publish(IMFSample* sample, int64_t timestamp)
    {
        LONGLONG duration = 0;
        sample->GetSampleDuration(&duration);
        UINT32 discontinuity = 0;
        sample->GetUINT32(MFSampleExtension_Discontinuity, &discontinuity);
        UINT64 deviceTimestamp = 0;
        g_mfDeviceTimestamp100ns = SUCCEEDED(sample->GetUINT64(MFSampleExtension_DeviceTimestamp, &deviceTimestamp)) ? int64_t(deviceTimestamp) : 0;
        ComPtr<IMFMediaBuffer> buffer;
        DWORD count = 0;
        if (FAILED(sample->GetBufferCount(&count)) || !count) return false;
        if (FAILED(count == 1 ? sample->GetBufferByIndex(0, &buffer) : sample->ConvertToContiguousBuffer(&buffer))) return false;

        if(compressed(pixel_)){
            BYTE* data=nullptr;DWORD length=0;
            if(FAILED(buffer->Lock(&data,nullptr,&length)))return false;
            struct Unlock { IMFMediaBuffer* buffer; ~Unlock(){buffer->Unlock();} } unlock{buffer.Get()};
            if(!data||!length)return false;
            delivery_(data,length,0,false,timestamp,duration,discontinuity!=0);
            return true;
        }

        ComPtr<IMF2DBuffer2> plane;
        BYTE* scanline = nullptr;
        BYTE* start = nullptr;
        LONG pitch = 0;
        DWORD length = 0;
        if (SUCCEEDED(buffer.As(&plane)) && SUCCEEDED(plane->Lock2DSize(
            MF2DBuffer_LockFlags_Read, &scanline, &pitch, &start, &length))) {
            struct Unlock { IMF2DBuffer2* buffer; ~Unlock() { buffer->Unlock2D(); } } unlock{plane.Get()};
            const auto base = reinterpret_cast<uintptr_t>(start);
            const auto first = reinterpret_cast<uintptr_t>(scanline);
            MfCaptureBufferView view;
            if (start && scanline && first >= base && first - base <= length &&
                mfCaptureBufferView(length, size_t(first - base), pitch, rowBytes(pixel_, width_), height_, semiplanar(pixel_), view, alignment(pixel_), pixel_==Pixel::P210)) {
                delivery_(start + view.offset, length - view.offset, view.stride, view.bottomUp,
                    timestamp, duration, discontinuity != 0);
                return true;
            }
            return false;
        }

        BYTE* data = nullptr;
        if (FAILED(buffer->Lock(&data, nullptr, &length))) return false;
        struct Unlock { IMFMediaBuffer* buffer; ~Unlock() { buffer->Unlock(); } } unlock{buffer.Get()};
        // IMFMediaBuffer::Lock exposes contiguous planes, including for a 2D buffer.
        const uint64_t stride = defaultStride_ < 0 ? uint64_t(-int64_t(defaultStride_)) : uint64_t(defaultStride_);
        const uint64_t first = defaultStride_ < 0 ? stride * (height_ - 1) : 0;
        MfCaptureBufferView view;
        if (data && first <= length && mfCaptureBufferView(length, size_t(first), defaultStride_,
            rowBytes(pixel_, width_), height_, semiplanar(pixel_), view, alignment(pixel_), pixel_==Pixel::P210)) {
            delivery_(data + view.offset, length - view.offset, view.stride, view.bottomUp,
                timestamp, duration, discontinuity != 0);
            return true;
        }
        return false;
    }

    std::mutex mutex_;
    IMFSourceReader* reader_ = nullptr; // The owner detaches before releasing the reader.
    MfCaptureVideo::Delivery delivery_;
    MfCaptureVideo::Error error_;
    unsigned width_;
    unsigned height_;
    Pixel pixel_ = Pixel::Nv12;
    LONG defaultStride_ = 0;
};

}

struct MfCaptureVideo::Impl {
    ComPtr<IMFMediaSource> source;
    ComPtr<ReaderCallback> callback;
    ComPtr<IMFSourceReader> reader;
    bool startedMf = false;
    HRESULT openDevice(std::wstring_view path, std::wstring_view name)
    {
        HRESULT hr = MFStartup(MF_VERSION, MFSTARTUP_FULL);
        if (FAILED(hr)) return hr;
        startedMf = true;
        ComPtr<IMFActivate> device;
        hr = findCamera(path, name, device);
        if (SUCCEEDED(hr)) hr = device->ActivateObject(IID_PPV_ARGS(&source));
        return hr;
    }
};

MfCaptureVideo::MfCaptureVideo() : impl_(std::make_unique<Impl>()) {}
MfCaptureVideo::~MfCaptureVideo() { stop(); }

HRESULT MfCaptureVideo::listModes(std::wstring_view path, std::wstring_view name, std::vector<Mode>& modes)
{
    modes.clear();
    MfCaptureVideo probe;
    auto& p = *probe.impl_;
    HRESULT hr = p.openDevice(path, name);
    if (SUCCEEDED(hr)) hr = MFCreateSourceReaderFromMediaSource(p.source.Get(), nullptr, &p.reader);
    if (FAILED(hr)) return hr;

    for (DWORD i = 0; i < 4096; ++i) {
        ComPtr<IMFMediaType> media;
        hr = p.reader->GetNativeMediaType(videoStream, i, &media);
        if (hr == MF_E_NO_MORE_TYPES) break;
        if (FAILED(hr)) return hr;
        GUID subtype{};
        UINT32 w = 0, h = 0, num = 0, den = 0, interlace = MFVideoInterlace_Unknown;
        Pixel pixel{};
        media->GetUINT32(MF_MT_INTERLACE_MODE, &interlace);
        if (FAILED(media->GetGUID(MF_MT_SUBTYPE, &subtype)) || !pixelForSubtype(subtype, pixel) ||
            FAILED(MFGetAttributeSize(media.Get(), MF_MT_FRAME_SIZE, &w, &h)) ||
            FAILED(MFGetAttributeRatio(media.Get(), MF_MT_FRAME_RATE, &num, &den)) ||
            !validDimensions(pixel,w,h) || !num || !den ||
            (interlace != MFVideoInterlace_Unknown && interlace != MFVideoInterlace_Progressive &&
             interlace != MFVideoInterlace_FieldInterleavedUpperFirst && interlace != MFVideoInterlace_FieldInterleavedLowerFirst) ||
            !validCaptureFrameRate(double(num) / den)) continue;
        const auto divisor = std::gcd(num, den);
        const Mode mode{w, h, double(num) / den, pixel, num / divisor, den / divisor, interlace};
        const auto duplicate = std::ranges::find_if(modes, [&](const Mode& existing) {
            return existing.width == w && existing.height == h && existing.pixel == pixel && existing.interlace == interlace &&
                uint64_t(existing.numerator) * den == uint64_t(num) * existing.denominator;
        });
        if (duplicate == modes.end()) modes.push_back(mode);
    }
    return S_OK;
}

HRESULT MfCaptureVideo::configure(std::wstring_view path, std::wstring_view name,
    const Mode& mode, Format& format)
{
    const auto width = mode.width, height = mode.height;
    const auto fps = mode.fps;
    // Never let an untested subtype fall through to MF's implicit 8-bit
    // decoder. Supported compressed packets stay native for Veyra's worker.
    if ((compressed(mode.pixel)&&!enabledCompressed(mode.pixel)) || mode.pixel == Pixel::LegacyAuto) return MF_E_INVALIDMEDIATYPE;
    if (!validDimensions(mode.pixel,width,height) ||
        !validCaptureFrameRate(fps) || fps == 0) return E_INVALIDARG;

    auto& p = *impl_;
    HRESULT hr = p.openDevice(path, name);
    if (FAILED(hr)) return hr;

    p.callback = Microsoft::WRL::Make<ReaderCallback>(width, height);
    if (!p.callback) return E_OUTOFMEMORY;
    ComPtr<IMFAttributes> attrs;
    hr = MFCreateAttributes(&attrs, 3);
    if (SUCCEEDED(hr)) hr = attrs->SetUINT32(MF_LOW_LATENCY, TRUE);
    if (SUCCEEDED(hr)) hr = attrs->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    if (SUCCEEDED(hr)) hr = attrs->SetUnknown(MF_SOURCE_READER_ASYNC_CALLBACK, p.callback.Get());
    if (SUCCEEDED(hr)) hr = MFCreateSourceReaderFromMediaSource(p.source.Get(), attrs.Get(), &p.reader);
    if (SUCCEEDED(hr)) hr = p.reader->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS, FALSE);
    if (SUCCEEDED(hr)) hr = p.reader->SetStreamSelection(videoStream, TRUE);
    if (FAILED(hr)) return hr;

    // Select and verify the native source and output types. A compressed
    // source remains compressed for the existing Veyra decode worker.
    ComPtr<IMFMediaType> native;
    Pixel selectedPixel = Pixel::LegacyAuto;
    double bestDelta = 1000;
    for (DWORD i = 0; i < 4096; ++i) {
        ComPtr<IMFMediaType> media;
        if (FAILED(p.reader->GetNativeMediaType(videoStream, i, &media))) break;
        GUID subtype{};
        UINT32 num = 0, den = 0;
        if (!readMode(media.Get(), width, height, fps, subtype, num, den,mode.interlace)) continue;
        Pixel pixel{};
        if (!pixelForSubtype(subtype, pixel)) continue;
        if (mode.pixel == Pixel::LegacyAuto ? (pixel != Pixel::Nv12 && pixel != Pixel::Mjpeg) : pixel != mode.pixel) continue;
        if (mode.numerator && uint64_t(num) * mode.denominator != uint64_t(mode.numerator) * den) continue;
        const double delta = std::abs(double(num) / den - fps);
        if (native && ((mode.pixel == Pixel::LegacyAuto && selectedPixel == Pixel::Nv12 && pixel != Pixel::Nv12) ||
            (selectedPixel == pixel && delta >= bestDelta))) continue;
        selectedPixel = pixel;
        bestDelta = delta;
        native = std::move(media);
    }
    if (!native) return MF_E_INVALIDMEDIATYPE;
    ComPtr<IMFSourceReaderEx> readerEx;
    hr = p.reader.As(&readerEx);
    DWORD flags = 0;
    if (SUCCEEDED(hr)) hr = readerEx->SetNativeMediaType(videoStream, native.Get(), &flags);
    ComPtr<IMFMediaType> output = native;
    if (SUCCEEDED(hr)) hr = p.reader->SetCurrentMediaType(videoStream, nullptr, output.Get());
    ComPtr<IMFMediaType> actual;
    if (SUCCEEDED(hr)) hr = p.reader->GetCurrentMediaType(videoStream, &actual);
    if (FAILED(hr)) return hr;
    GUID subtype{};
    Pixel actualPixel{};
    const Pixel outputPixel = selectedPixel;
    if (!readMode(actual.Get(), width, height, fps, subtype, format.rateNumerator, format.rateDenominator,mode.interlace) ||
        !pixelForSubtype(subtype, actualPixel) || actualPixel != outputPixel) return MF_E_INVALIDMEDIATYPE;
    const GUID outputSubtype = subtype;
    ComPtr<IMFMediaType> actualNative;
    UINT32 nativeNum = 0, nativeDen = 0;
    if (FAILED(p.reader->GetNativeMediaType(videoStream, MF_SOURCE_READER_CURRENT_TYPE_INDEX, &actualNative)) ||
        !readMode(actualNative.Get(), width, height, fps, subtype, nativeNum, nativeDen,mode.interlace) ||
        !pixelForSubtype(subtype, actualPixel) || actualPixel != selectedPixel ||
        (mode.numerator && uint64_t(nativeNum) * mode.denominator != uint64_t(mode.numerator) * nativeDen) ||
        uint64_t(nativeNum) * format.rateDenominator != uint64_t(format.rateNumerator) * nativeDen)
        return MF_E_INVALIDMEDIATYPE;
    UINT32 strideValue = 0;
    LONG stride = 0;
    if (compressed(outputPixel)) stride=0;
    else if (SUCCEEDED(actual->GetUINT32(MF_MT_DEFAULT_STRIDE, &strideValue))) stride = LONG(strideValue);
    else if (FAILED(MFGetStrideForBitmapInfoHeader(outputSubtype.Data1, width, &stride))) {
        stride = LONG(rowBytes(outputPixel, width));
        if (outputPixel == Pixel::Rgb24) stride = -LONG((unsigned(stride) + 3u) & ~3u);
    }
    p.callback->setLayout(outputPixel, stride);
    format.sourcePixel = selectedPixel;
    format.outputPixel = outputPixel;
    if(compressed(selectedPixel)){
        UINT32 size=0;
        if(SUCCEEDED(native->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER,&size))&&size){
            if(size>256u*1024u)return MF_E_INVALIDMEDIATYPE;
            format.sequenceHeader.resize(size);
            UINT32 copied=0;
            if(FAILED(native->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER,format.sequenceHeader.data(),size,&copied))||copied!=size)return MF_E_INVALIDMEDIATYPE;
        }
    }
    UINT32 siting = MFVideoChromaSubsampling_Unknown;
    if (actual->GetUINT32(MF_MT_VIDEO_CHROMA_SITING, &siting) == MF_E_ATTRIBUTENOTFOUND && subtype == outputSubtype)
        actualNative->GetUINT32(MF_MT_VIDEO_CHROMA_SITING, &siting);
    format.chromaSiting = siting;
    if(FAILED(actual->GetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, &format.nominalRange)))native->GetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, &format.nominalRange);
    if(FAILED(actual->GetUINT32(MF_MT_YUV_MATRIX, &format.matrix)))native->GetUINT32(MF_MT_YUV_MATRIX, &format.matrix);
    if(FAILED(actual->GetUINT32(MF_MT_VIDEO_PRIMARIES, &format.primaries)))native->GetUINT32(MF_MT_VIDEO_PRIMARIES, &format.primaries);
    if(FAILED(actual->GetUINT32(MF_MT_TRANSFER_FUNCTION, &format.transfer)))native->GetUINT32(MF_MT_TRANSFER_FUNCTION, &format.transfer);
    return S_OK;
}

HRESULT MfCaptureVideo::start(Delivery delivery, Error error)
{
    auto& p = *impl_;
    if (!p.reader || !p.callback) return MF_E_NOT_INITIALIZED;
    return p.callback->start(p.reader.Get(), std::move(delivery), std::move(error));
}

void MfCaptureVideo::stop() noexcept
{
    auto& p = *impl_;
    if (p.callback) p.callback->detach();
    p.reader.Reset();
    if (p.source) p.source->Shutdown();
    p.source.Reset();
    p.callback.Reset();
    if (p.startedMf) MFShutdown();
    p.startedMf = false;
}

}
