// SPDX-License-Identifier: GPL-3.0-only
// Overlay on source, "Follow moving text", through the real ScreenTextCapture: a D3D12 picture is presented at 60 Hz with
// a speech bubble that stands still and then runs across it; Windows OCR reads it (a few times a second) and the capture's
// follower thread follows it between reads from windows copied out of the same pictures. The box the capture reports is
// compared with where the bubble really is, with and without following.
//
//   veyra_screen_text_follow_tests     (needs an English OCR language; says so and passes when there is none)
#include "veyra/engine/ScreenTextCapture.h"
#include <windows.h>
#include <d3d12.h>
#include <wrl/client.h>
#include <gdiplus.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

using Microsoft::WRL::ComPtr;
using namespace veyra::engine;
using Clock = std::chrono::steady_clock;

namespace {
int failures = 0;
void check(bool ok, const char* label) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", label);
    if (!ok) ++failures;
}

constexpr uint32_t W = 1920, H = 1080;
constexpr int kSpriteW = 520, kSpriteH = 72;
constexpr double kSpeed = 420.0;        // px/s: a running character
constexpr double kStillSeconds = 2.2;   // the bubble stands still while the OCR settles
constexpr double kRunSeconds = 2.6;

uint32_t hash(uint32_t a, uint32_t b) {
    uint32_t h = a * 374761393u + b * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}

struct Gpu {
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    uint64_t value = 0;
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    bool init() {
        if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)))) return false;
        D3D12_COMMAND_QUEUE_DESC qd{};
        qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        return SUCCEEDED(device->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue))) &&
               SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))) &&
               SUCCEEDED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list))) &&
               SUCCEEDED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))) && SUCCEEDED(list->Close());
    }
    void reset() { allocator->Reset(); list->Reset(allocator.Get(), nullptr); }
    uint64_t submit() {
        list->Close();
        ID3D12CommandList* lists[] = {list.Get()};
        queue->ExecuteCommandLists(1, lists);
        queue->Signal(fence.Get(), ++value);
        return value;
    }
    void wait(uint64_t v) {
        if (fence->GetCompletedValue() >= v) return;
        fence->SetEventOnCompletion(v, event);
        WaitForSingleObject(event, 10000);
    }
};

ComPtr<ID3D12Resource> buffer(Gpu& gpu, uint64_t size, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = type;
    D3D12_RESOURCE_DESC bd{};
    bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    bd.Width = size; bd.Height = 1; bd.DepthOrArraySize = 1; bd.MipLevels = 1;
    bd.SampleDesc.Count = 1; bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> r;
    gpu.device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, state, nullptr, IID_PPV_ARGS(&r));
    return r;
}

struct Scene {
    std::vector<uint8_t> background;  // RGBA, scenery that does not move
    std::vector<uint8_t> sprite;      // BGRA from GDI+ (premultiplied alpha): the bubble with its text
    bool build() {
        background.resize(size_t(W) * H * 4);
        for (uint32_t y = 0; y < H; ++y)
            for (uint32_t x = 0; x < W; ++x) {
                const uint32_t h = hash(x / 5, y / 5);
                const uint8_t v = uint8_t(70 + h % 110);
                uint8_t* p = &background[(size_t(y) * W + x) * 4];
                p[0] = uint8_t(v); p[1] = uint8_t(v * 9 / 10); p[2] = uint8_t(v * 7 / 10); p[3] = 255;
            }
        sprite.assign(size_t(kSpriteW) * kSpriteH * 4, 0);
        Gdiplus::Bitmap bmp(kSpriteW, kSpriteH, kSpriteW * 4, PixelFormat32bppPARGB, sprite.data());
        Gdiplus::Graphics g(&bmp);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAlias);
        Gdiplus::SolidBrush back(Gdiplus::Color(215, 30, 30, 36));
        g.FillRectangle(&back, 0, 0, kSpriteW, kSpriteH);
        Gdiplus::FontFamily family(L"Arial");
        Gdiplus::Font font(&family, 34, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::SolidBrush white(Gdiplus::Color(255, 255, 255, 255));
        g.DrawString(L"Running around the square!", -1, &font, Gdiplus::PointF(14, 16), &white);
        return bmp.GetLastStatus() == Gdiplus::Ok;
    }
    // The picture with the bubble's top-left at (bx,by), as RGBA with `pitch` bytes per row.
    void draw(uint8_t* out, uint32_t pitch, int bx, int by, bool bubble) const {
        for (uint32_t y = 0; y < H; ++y) std::memcpy(out + size_t(y) * pitch, &background[size_t(y) * W * 4], size_t(W) * 4);
        if (!bubble) return;
        for (int sy = 0; sy < kSpriteH; ++sy) {
            const int y = by + sy;
            if (y < 0 || y >= int(H)) continue;
            for (int sx = 0; sx < kSpriteW; ++sx) {
                const int x = bx + sx;
                if (x < 0 || x >= int(W)) continue;
                const uint8_t* s = &sprite[(size_t(sy) * kSpriteW + size_t(sx)) * 4]; // B G R A, premultiplied
                uint8_t* d = out + size_t(y) * pitch + size_t(x) * 4;
                const unsigned inv = 255u - s[3];
                d[0] = uint8_t(s[2] + d[0] * inv / 255u);
                d[1] = uint8_t(s[1] + d[1] * inv / 255u);
                d[2] = uint8_t(s[0] + d[2] * inv / 255u);
                d[3] = 255;
            }
        }
    }
};

struct Result {
    bool ocrMissing = false;
    bool settled = false;
    double worstMoving = 0, medianMoving = 0;
    int samples = 0;
    bool followedSeen = false;
    int colourBright = -1; // brightness of the letters' colour the capture reported for the bubble (white letters on a dark box)
    double evidenceAfter = -1; // seconds from the bubble leaving to a missed read with proof that it is gone (picture changed / follower lost)
    double goneAfter = -1;
    double offsetStill = 0, offsetEnd = 0; // the box's x minus the bubble's, while it stood still and at the end of the run // seconds from the bubble leaving the picture to the capture reporting it as missing
};

// Presents the scene at ~60 Hz for kStillSeconds + kRunSeconds with the capture armed; returns how far the reported box was
// from the bubble, relative to where it stood while still.
// region: the part of the picture the capture reads (Area to read), as fractions; {0,0,1,1} is the whole picture
struct Region { float x = 0, y = 0, w = 1, h = 1; };
Result run(Gpu& gpu, const Scene& scene, bool follow, double speed = kSpeed, Region region = {}, uint32_t maxOcrWidth = 1920) {
    Result result;
    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC td{};
    td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    td.Width = W; td.Height = H; td.DepthOrArraySize = 1; td.MipLevels = 1; td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1; td.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    ComPtr<ID3D12Resource> texture;
    gpu.device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&texture));
    const UINT pitch = (W * 4 + 255u) & ~255u;
    auto upload = buffer(gpu, uint64_t(pitch) * H, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    void* mapped = nullptr;
    upload->Map(0, nullptr, &mapped);

    ScreenTextCapture capture;
    ScreenTextOptions options;
    options.x = region.x; options.y = region.y; options.w = region.w; options.h = region.h;
    options.centeredOnly = false;
    options.language = L"en";
    options.intervalMs = 300;
    options.blocks = true;
    options.follow = follow;
    options.maxOcrWidth = maxOcrWidth;
    capture.start(options);

    const int startX = 1150, y = 420;
    const auto begin = Clock::now();
    const double total = kStillSeconds + kRunSeconds;
    const double end = total + 1.5; // the bubble is gone for the last 1.5 s (it walked out of sight)
    double offset = 0;
    bool haveOffset = false;
    std::vector<double> deviations;
    uint64_t frame = 0;
    for (;;) {
        const double t = std::chrono::duration<double>(Clock::now() - begin).count();
        if (t > end) break;
        const double bx = startX - speed * std::max(0.0, t - kStillSeconds);
        // 1. the picture (its own submission: it is in COMMON again when the capture looks at it)
        scene.draw(static_cast<uint8_t*>(mapped), pitch, int(std::lround(bx)), y, t <= total);
        gpu.reset();
        D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
        dst.pResource = texture.Get(); dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.pResource = upload.Get(); src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, W, H, 1, pitch};
        gpu.list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        gpu.wait(gpu.submit());
        // 2. the presenter's list: the capture records its copies into it
        gpu.reset();
        PresentCapture::Frame f;
        f.texture = texture.Get(); f.format = DXGI_FORMAT_R8G8B8A8_UNORM; f.width = W; f.height = H;
        if (capture.record(gpu.list.Get(), f)) {
            const uint64_t v = gpu.submit();
            capture.submitted(gpu.fence.Get(), v);
            gpu.wait(v);
        } else {
            gpu.list->Close();
        }
        ++frame;
        const auto status = capture.status();
        if (status.failed || (!status.ready && t > 4.0)) { result.ocrMissing = true; break; }
        if (!status.blocks.empty()) {
            const auto& b = status.blocks.front();
            const double x0 = double(b.u0) * W;
            if (b.followed) result.followedSeen = true;
            if (b.hasColor) result.colourBright = int(((b.rgb >> 16) & 255) * 0.2126 + ((b.rgb >> 8) & 255) * 0.7152 + (b.rgb & 255) * 0.0722);
            if (t > total && result.goneAfter < 0 && b.movingLostMs >= 0) result.goneAfter = t - total;
            if (t > total && result.evidenceAfter < 0 && b.missedReads >= 1 && (b.pictureChanged || b.followLostMs >= 0)) result.evidenceAfter = t - total;
            if (t > kStillSeconds - 0.3 && t <= kStillSeconds && b.missedReads == 0) { offset = x0 - bx; haveOffset = true; }
            if (t > total - 0.3 && t <= total) result.offsetEnd = x0 - bx;
            if (haveOffset && t > kStillSeconds + 0.6 && t <= total) deviations.push_back(std::fabs((x0 - bx) - offset));
        }
        // 60 Hz
        const double next = double(frame) / 60.0;
        const double now = std::chrono::duration<double>(Clock::now() - begin).count();
        if (next > now) std::this_thread::sleep_for(std::chrono::duration<double>(next - now));
    }
    capture.stop();
    upload->Unmap(0, nullptr);
    result.settled = haveOffset;
    result.offsetStill = offset;
    result.samples = int(deviations.size());
    if (!deviations.empty()) {
        std::sort(deviations.begin(), deviations.end());
        result.worstMoving = deviations.back();
        result.medianMoving = deviations[deviations.size() / 2];
    }
    return result;
}

// The capture translation (the C key) reads the whole picture with a second ScreenTextCapture while the live one reads another part:
// both sit in one fan-out of the presenter, take the same frames, and each reports only what is in its own region.
struct TwoResult { bool ocrMissing = false; bool wholeFound = false, partFound = false, wholeFailed = false, partFailed = false; uint64_t readsWhole = 0, readsPart = 0; double maxRecordMs = 0; };
TwoResult runTwo(Gpu& gpu, const Scene& scene) {
    TwoResult result;
    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC td{};
    td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    td.Width = W; td.Height = H; td.DepthOrArraySize = 1; td.MipLevels = 1; td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1; td.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    ComPtr<ID3D12Resource> texture;
    gpu.device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&texture));
    const UINT pitch = (W * 4 + 255u) & ~255u;
    auto upload = buffer(gpu, uint64_t(pitch) * H, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    void* mapped = nullptr;
    upload->Map(0, nullptr, &mapped);
    ScreenTextCapture live, snapshot;
    PresentCaptureFanout both(live, snapshot);
    ScreenTextOptions a;                      // live: a band at the top (no text there)
    a.x = 0.0f; a.y = 0.0f; a.w = 1.0f; a.h = 0.2f; a.centeredOnly = false; a.language = L"en"; a.intervalMs = 250; a.blocks = true; a.follow = true;
    ScreenTextOptions b;                      // capture: the whole picture, read as it is
    b.x = 0.0f; b.y = 0.0f; b.w = 1.0f; b.h = 1.0f; b.centeredOnly = false; b.language = L"en"; b.intervalMs = 500; b.blocks = true; b.follow = true;
    b.maxBlocks = 256; b.maxOcrWidth = 3840;
    live.start(a);
    snapshot.start(b);
    scene.draw(static_cast<uint8_t*>(mapped), pitch, 600, 420, true);
    gpu.reset();
    D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
    dst.pResource = texture.Get(); dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    src.pResource = upload.Get(); src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    src.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, W, H, 1, pitch};
    gpu.list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    gpu.wait(gpu.submit());
    const auto begin = Clock::now();
    uint64_t frame = 0;
    for (;;) {
        const double t = std::chrono::duration<double>(Clock::now() - begin).count();
        if (t > 9.0) break;
        gpu.reset();
        PresentCapture::Frame f;
        f.texture = texture.Get(); f.format = DXGI_FORMAT_R8G8B8A8_UNORM; f.width = W; f.height = H;
        const auto r0 = Clock::now();
        const bool recorded = both.record(gpu.list.Get(), f);
        result.maxRecordMs = std::max(result.maxRecordMs, std::chrono::duration<double, std::milli>(Clock::now() - r0).count());
        if (recorded) {
            const uint64_t v = gpu.submit();
            both.submitted(gpu.fence.Get(), v);
            gpu.wait(v);
        } else {
            gpu.list->Close();
        }
        ++frame;
        const auto sa = live.status(), sb = snapshot.status();
        if (sa.failed || sb.failed) { result.ocrMissing = sa.failed && sb.failed; result.wholeFailed = sb.failed; result.partFailed = sa.failed; }
        if (!sb.ready && t > 5.0) { result.ocrMissing = true; break; }
        if (!sb.blocks.empty()) result.wholeFound = true;
        if (!sa.blocks.empty()) result.partFound = true;
        result.readsWhole = sb.reads; result.readsPart = sa.reads;
        if (result.wholeFound && sa.reads >= 3) break;
        const double next = double(frame) / 60.0;
        const double now = std::chrono::duration<double>(Clock::now() - begin).count();
        if (next > now) std::this_thread::sleep_for(std::chrono::duration<double>(next - now));
    }
    live.stop();
    snapshot.stop();
    upload->Unmap(0, nullptr);
    return result;
}
} // namespace

int main() {
    Gdiplus::GdiplusStartupInput in;
    ULONG_PTR token = 0;
    Gdiplus::GdiplusStartup(&token, &in, nullptr);
    Gpu gpu;
    if (!gpu.init()) { std::puts("SKIP no D3D12 device"); return 0; }
    Scene scene;
    if (!scene.build()) { std::puts("FAIL cannot draw the scene"); return 1; }

    const Result still = run(gpu, scene, false);
    if (still.ocrMissing) { std::puts("SKIP no OCR engine for English on this machine"); return 0; }
    check(still.settled, "the OCR reads the bubble while it stands still (no following)");
    const Result followed = run(gpu, scene, true);
    check(followed.settled, "the OCR reads the bubble while it stands still (following)");
    std::printf("  letters' colour reported by the capture: brightness %d (white letters)\n", followed.colourBright);
    check(followed.colourBright > 200, "the capture reports the letters' colour (white on a dark bubble)");
    check(followed.followedSeen, "the capture reports a box that is followed");
    std::printf("  box vs bubble while it runs at %.0f px/s: read only  median %.0f px, worst %.0f px (%d samples)\n", kSpeed,
                still.medianMoving, still.worstMoving, still.samples);
    std::printf("  box vs bubble while it runs at %.0f px/s: following  median %.0f px, worst %.0f px (%d samples)\n", kSpeed,
                followed.medianMoving, followed.worstMoving, followed.samples);
    std::printf("  bubble gone -> reported missing after %.2f s (following)\n", followed.goneAfter);
    check(followed.goneAfter >= 0 && followed.goneAfter < 0.6, "a bubble that was running and left is reported missing within 0.6 s");
    // A bubble that stands still and then goes (a window closing): the first read that misses it must come with proof.
    const Result standing = run(gpu, scene, true, 0.0);
    std::printf("  standing bubble gone -> missed read with proof after %.2f s\n", standing.evidenceAfter);
    check(standing.evidenceAfter >= 0 && standing.evidenceAfter < 1.4, "a standing bubble that closes is reported missing with proof by the next OCR read");
    // A bubble that stands still while only part of the picture is read (Area to read: bottom subtitles, custom ...), at 1920 wide so the read
    // is a whole factor smaller than the frame is not needed; at a crop that starts at an odd pixel: the box must stay on the text, not drift.
    {
        const Region bottom{0.0807f, 0.3004f, 0.84f, 0.45f}; // the crop starts at an odd pixel (155, 324) while the read is at half size
        const Result part = run(gpu, scene, true, 0.0, bottom, 960); // 960: the 1920 picture is read at half size, like a 4K picture at 1920
        std::printf("  part of the picture read, bubble still: box - text %.1f px at first, %.1f px at the end (%d samples, worst %.0f px)\n", part.offsetStill, part.offsetEnd, part.samples, part.worstMoving);
        std::printf("  (whole picture, bubble still: box - text %.1f px at first, %.1f px at the end)\n", standing.offsetStill, standing.offsetEnd);
        check(part.settled && std::fabs(part.offsetEnd - part.offsetStill) < 6.0 && std::fabs(part.offsetStill - standing.offsetStill) < 8.0, "reading only part of the picture: a still bubble's box is where it is when the whole picture is read, and does not drift");
    }
    {
        const TwoResult two = runTwo(gpu, scene);
        std::printf("  two readers: whole-picture reads %llu (found text: %d), top-band reads %llu (found text: %d), slowest record() %.2f ms\n",
                    (unsigned long long)two.readsWhole, two.wholeFound ? 1 : 0, (unsigned long long)two.readsPart, two.partFound ? 1 : 0, two.maxRecordMs);
        check(!two.wholeFailed && !two.partFailed, "two readers at once: neither fails");
        check(two.wholeFound, "two readers at once: the whole-picture reader finds the text");
        check(!two.partFound && two.readsPart >= 3, "two readers at once: the other reader reads its own band only (no text in it) and keeps reading");
        check(two.maxRecordMs < 8.0, "two readers at once: record() never waits (under 8 ms)");
    }
    check(still.samples > 20 && followed.samples > 20, "boxes were reported all along the run");
    check(followed.worstMoving < 60.0, "following: the box stays within 60 px of a bubble running at 420 px/s");
    check(followed.medianMoving * 3.0 < still.medianMoving, "following keeps up at least three times better than the OCR alone");
    Gdiplus::GdiplusShutdown(token);
    std::puts(failures ? "FAILED" : "OK");
    return failures ? 1 : 0;
}
