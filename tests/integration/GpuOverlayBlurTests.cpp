// SPDX-License-Identifier: GPL-3.0-only
// The blur under a live-translation overlay (GpuOverlayImage::blurRects), drawn by the real compositor and shaders on the
// first GPU: a picture of one-pixel checkers is blurred inside the rectangle only, the overlay is drawn over it, and the
// result is read back. SDR (RGBA8), scRGB (half float) and HDR10 (10-bit PQ) targets.
//
//   veyra_gpu_overlay_blur_tests            (run from the build directory: it loads shaders/OverlayBlur_ps.dxil)
#include "veyra/engine/GpuOverlayPass.h"
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <DirectXPackedVector.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;
using namespace veyra::engine;
namespace pv = DirectX::PackedVector;

namespace {
int failures = 0;
void check(bool ok, const std::string& label) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", label.c_str());
    if (!ok) ++failures;
}

constexpr uint32_t kW = 128, kH = 96;

size_t bytesPerPixel(DXGI_FORMAT f) { return f == DXGI_FORMAT_R16G16B16A16_FLOAT ? 8 : 4; }

// One pixel of the checker (value 0 or 1 on every colour channel).
void putPixel(uint8_t* p, DXGI_FORMAT f, float v) {
    if (f == DXGI_FORMAT_R16G16B16A16_FLOAT) {
        const uint16_t h = pv::XMConvertFloatToHalf(v), a = pv::XMConvertFloatToHalf(1.0f);
        const uint16_t px[4]{h, h, h, a};
        std::memcpy(p, px, 8);
    } else if (f == DXGI_FORMAT_R10G10B10A2_UNORM) {
        const uint32_t c = uint32_t(v * 1023.0f + 0.5f);
        const uint32_t px = c | (c << 10) | (c << 20) | (3u << 30);
        std::memcpy(p, &px, 4);
    } else {
        const uint8_t c = uint8_t(v * 255.0f + 0.5f);
        p[0] = p[1] = p[2] = c; p[3] = 255;
    }
}
float readChannel(const uint8_t* p, DXGI_FORMAT f, int channel) {
    if (f == DXGI_FORMAT_R16G16B16A16_FLOAT) {
        uint16_t px[4];
        std::memcpy(px, p, 8);
        return pv::XMConvertHalfToFloat(px[channel]);
    }
    if (f == DXGI_FORMAT_R10G10B10A2_UNORM) {
        uint32_t px;
        std::memcpy(&px, p, 4);
        return float((px >> (10 * channel)) & 1023u) / 1023.0f;
    }
    return float(p[channel]) / 255.0f;
}

struct Gpu {
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    uint64_t value = 0;
    bool init() {
        if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)))) return false;
        D3D12_COMMAND_QUEUE_DESC qd{};
        qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        return SUCCEEDED(device->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue))) &&
               SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))) &&
               SUCCEEDED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list))) &&
               SUCCEEDED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))) && SUCCEEDED(list->Close());
    }
    void run() {
        ID3D12CommandList* lists[] = {list.Get()};
        queue->ExecuteCommandLists(1, lists);
        queue->Signal(fence.Get(), ++value);
        if (fence->GetCompletedValue() < value) {
            HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            fence->SetEventOnCompletion(value, event);
            WaitForSingleObject(event, 10000);
            CloseHandle(event);
        }
    }
    ComPtr<ID3D12Resource> buffer(uint64_t size, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state) {
        D3D12_HEAP_PROPERTIES hp{};
        hp.Type = type;
        D3D12_RESOURCE_DESC bd{};
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        bd.Width = size; bd.Height = 1; bd.DepthOrArraySize = 1; bd.MipLevels = 1;
        bd.SampleDesc.Count = 1; bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        ComPtr<ID3D12Resource> r;
        device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, state, nullptr, IID_PPV_ARGS(&r));
        return r;
    }
};

D3D12_RESOURCE_BARRIER transition(ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) {
    D3D12_RESOURCE_BARRIER x{};
    x.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    x.Transition = {r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, a, b};
    return x;
}

bool gStripes = false; // smudge scene: the picture just below the rectangle has fine vertical stripes (an ornamental panel edge)

// Draws the overlay over a checker picture; returns the picture read back (kW x kH, tightly packed).
std::vector<uint8_t> render(Gpu& gpu, GpuOverlayCompositor& compositor, DXGI_FORMAT format,
                            const GpuOverlayCompositor::FrameOverlays& overlays, uint32_t slot, bool& drawn, bool smudgeScene = false) {
    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC td{};
    td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    td.Width = kW; td.Height = kH; td.DepthOrArraySize = 1; td.MipLevels = 1; td.Format = format;
    td.SampleDesc.Count = 1; td.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    ComPtr<ID3D12Resource> target;
    gpu.device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&target));
    D3D12_DESCRIPTOR_HEAP_DESC rd{};
    rd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV; rd.NumDescriptors = 1;
    ComPtr<ID3D12DescriptorHeap> rtvHeap;
    gpu.device->CreateDescriptorHeap(&rd, IID_PPV_ARGS(&rtvHeap));
    gpu.device->CreateRenderTargetView(target.Get(), nullptr, rtvHeap->GetCPUDescriptorHandleForHeapStart());

    const size_t bpp = bytesPerPixel(format);
    const UINT pitch = (UINT(kW * bpp) + 255u) & ~255u;
    auto upload = gpu.buffer(uint64_t(pitch) * kH, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    auto readback = gpu.buffer(uint64_t(pitch) * kH, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    void* mapped = nullptr;
    upload->Map(0, nullptr, &mapped);
    for (uint32_t y = 0; y < kH; ++y)
        for (uint32_t x = 0; x < kW; ++x)
            {
            // smudge scene: flat 0.3 everywhere except one-pixel noise inside the rectangle that is to be smudged away
            const bool inside = x >= 32 && x < 96 && y >= 24 && y < 72;
            const float noise = ((x + y) & 1u) ? 1.0f : 0.0f;
            putPixel(static_cast<uint8_t*>(mapped) + size_t(y) * pitch + x * bpp, format, smudgeScene ? (inside ? noise : (gStripes && y >= 72 && y < 90 ? (((x / 2) & 1u) ? 0.1f : 0.6f) : 0.3f)) : noise);
        }
    upload->Unmap(0, nullptr);

    gpu.allocator->Reset();
    gpu.list->Reset(gpu.allocator.Get(), nullptr);
    D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
    dst.pResource = target.Get(); dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    src.pResource = upload.Get(); src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    src.PlacedFootprint.Footprint = {format, kW, kH, 1, pitch};
    auto b1 = transition(target.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
    gpu.list->ResourceBarrier(1, &b1);
    gpu.list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    auto b2 = transition(target.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_RENDER_TARGET);
    gpu.list->ResourceBarrier(1, &b2);
    const bool ready = compositor.prepareAndUpload(gpu.device.Get(), gpu.list.Get(), slot, format, overlays);
    drawn = ready;
    if (ready) compositor.draw(gpu.list.Get(), target.Get(), rtvHeap->GetCPUDescriptorHandleForHeapStart(), kW, kH, format, overlays, false);
    auto b3 = transition(target.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
    gpu.list->ResourceBarrier(1, &b3);
    D3D12_TEXTURE_COPY_LOCATION rb{}, from{};
    rb.pResource = readback.Get(); rb.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    rb.PlacedFootprint.Footprint = {format, kW, kH, 1, pitch};
    from.pResource = target.Get(); from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    gpu.list->CopyTextureRegion(&rb, 0, 0, 0, &from, nullptr);
    gpu.list->Close();
    gpu.run();
    compositor.commitUploads();

    std::vector<uint8_t> out(size_t(kW) * kH * bpp);
    const uint8_t* data = nullptr;
    readback->Map(0, nullptr, reinterpret_cast<void**>(const_cast<uint8_t**>(&data)));
    for (uint32_t y = 0; y < kH; ++y) std::memcpy(out.data() + size_t(y) * kW * bpp, data + size_t(y) * pitch, kW * bpp);
    readback->Unmap(0, nullptr);
    return out;
}

std::shared_ptr<GpuOverlayImage> overlayWith(bool blur, uint8_t mode = 0) {
    auto image = std::make_shared<GpuOverlayImage>();
    image->serial = GpuOverlayMailbox::nextSerial();
    image->canvasWidth = kW; image->canvasHeight = kH;
    image->rectX = 60; image->rectY = 40; image->rectW = 4; image->rectH = 4;
    image->format = OverlayPixelFormat::Rgba8Premultiplied;
    image->pixels.assign(4 * 4 * 4, 0);
    for (size_t i = 0; i < 16; ++i) { image->pixels[i * 4] = 255; image->pixels[i * 4 + 3] = 255; } // opaque red
    if (blur) image->blurRects.push_back({32.0f, 24.0f, 64.0f, 48.0f, 6.0f, mode});
    return image;
}
} // namespace

int main() {
    Gpu gpu;
    if (!gpu.init()) { std::puts("SKIP no D3D12 device"); return 0; }
    for (const DXGI_FORMAT format : {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R10G10B10A2_UNORM}) {
        const std::string name = format == DXGI_FORMAT_R8G8B8A8_UNORM ? "SDR" : format == DXGI_FORMAT_R16G16B16A16_FLOAT ? "scRGB" : "HDR10";
        const size_t bpp = bytesPerPixel(format);
        auto at = [&](const std::vector<uint8_t>& img, uint32_t x, uint32_t y, int c) { return readChannel(img.data() + (size_t(y) * kW + x) * bpp, format, c); };
        GpuOverlayCompositor compositor;
        // red over a checker: HDR10 maps the overlay red to about 203 nits in BT.2020 (PQ 0.53, 0.33, 0.22), so only red-over-green is compared there
        auto redDrawn = [&](const std::vector<uint8_t>& img, uint32_t x, uint32_t y) { return at(img, x, y, 0) > at(img, x, y, 1) + (format == DXGI_FORMAT_R10G10B10A2_UNORM ? 0.1f : 0.8f); };

        GpuOverlayCompositor::FrameOverlays plain;
        plain.subtitles = overlayWith(false);
        bool drawn = false;
        auto without = render(gpu, compositor, format, plain, 0, drawn);
        check(drawn, name + ": the overlay is drawn without blur");
        check(std::abs(at(without, 50, 30, 0) - at(without, 51, 30, 0)) > 0.9f, name + ": without blur rectangles the picture is left alone");
        check(redDrawn(without, 61, 41), name + ": the overlay itself is drawn (red)");

        GpuOverlayCompositor::FrameOverlays blurred;
        blurred.subtitles = overlayWith(true);
        auto with = render(gpu, compositor, format, blurred, 1, drawn);
        check(drawn && compositor.blurAvailable(), name + ": the blur is available");
        // inside the rectangle the one-pixel checker averages out, outside it stays as it was
        float lo = 1.0f, hi = 0.0f;
        for (uint32_t y = 30; y < 66; ++y)
            for (uint32_t x = 40; x < 90; ++x) {
                if (x >= 58 && x < 66 && y >= 38 && y < 46) continue; // the overlay
                lo = std::min(lo, at(with, x, y, 1));
                hi = std::max(hi, at(with, x, y, 1));
            }
        check(hi - lo < 0.2f, name + ": inside the rectangle the checker is blurred to a flat grey (spread " + std::to_string(hi - lo) + ")");
        check(std::abs(at(with, 60, 60, 1) - 0.5f) < (format == DXGI_FORMAT_R10G10B10A2_UNORM || format == DXGI_FORMAT_R8G8B8A8_UNORM ? 0.2f : 0.2f),
              name + ": the blurred value is the average of the picture");
        bool outsideSame = true;
        for (uint32_t y = 0; y < kH; ++y)
            for (uint32_t x = 0; x < kW; ++x) {
                const bool inside = x >= 32 - 8 && x < 96 + 8 && y >= 24 - 8 && y < 72 + 8; // the rectangle and its feather
                if (inside) continue;
                outsideSame = outsideSame && std::abs(at(with, x, y, 0) - at(without, x, y, 0)) < 0.02f;
            }
        check(outsideSame, name + ": nothing outside the rectangle and its feather changes");

        // smudge: noise under the rectangle is replaced by the flat colour around it (the text under it is not used at all)
        GpuOverlayCompositor::FrameOverlays smudged;
        smudged.subtitles = overlayWith(true, 1);
        auto filled = render(gpu, compositor, format, smudged, 2, drawn, true);
        auto reference = render(gpu, compositor, format, plain, 3, drawn, true);
        const float around = at(reference, 10, 10, 1);
        float worst = 0.0f;
        for (uint32_t y = 28; y < 68; ++y)
            for (uint32_t x = 36; x < 92; ++x) {
                if (x >= 58 && x < 66 && y >= 38 && y < 46) continue; // the overlay
                worst = std::max(worst, std::abs(at(filled, x, y, 1) - around));
            }
        check(drawn && worst < 0.03f, name + ": smudge fills the rectangle with the colour around it (largest difference " + std::to_string(worst) + ")");
        check(std::abs(at(reference, 50, 40, 1) - around) > 0.2f || std::abs(at(reference, 51, 40, 1) - around) > 0.2f, name + ": (the scene does have noise under the rectangle)");
        check(redDrawn(filled, 61, 41), name + ": the overlay is drawn over the smudge");
        {
            // a striped panel edge just below the rectangle must not be dragged into it as streaks: along the bottom rows the fill is smooth.
            // (stripes of 2 px against a 5 px cell here: the mean of nine samples still differs a little between places; it was 0.09 when the edge was sampled
            // at each pixel's own column, and a real panel edge has cells of 100+ px)
            gStripes = true;
            auto stripedFill = render(gpu, compositor, format, smudged, 2, drawn, true);
            gStripes = false;
            float lo = 9, hi = -9;
            for (uint32_t x = 36; x < 92; ++x) {
                const float v = at(stripedFill, x, 66, 1);
                lo = std::min(lo, v); hi = std::max(hi, v);
            }
            check(drawn && hi - lo < 0.065f, name + ": stripes below the rectangle do not streak into the smudge (spread along the bottom rows " + std::to_string(hi - lo) + ")");
        }
        // the edge melts into the picture: just outside the rectangle the blur is only partly there
        float partly = 0.0f;
        for (uint32_t y = 40; y < 56; ++y) partly = std::max(partly, std::abs(at(with, 30, y, 1) - at(without, 30, y, 1)));
        check(partly > 0.15f && partly < 0.7f, name + ": at the edge the blur fades out instead of being cut (change " + std::to_string(partly) + ")");
        check(std::abs(at(with, 22, 48, 1) - at(without, 22, 48, 1)) < 0.02f, name + ": and the fade stops a few pixels out");
        check(redDrawn(with, 61, 41), name + ": the overlay is drawn over the blur");
    }
    return failures ? 1 : 0;
}
