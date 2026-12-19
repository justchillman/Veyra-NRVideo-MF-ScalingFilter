// SPDX-License-Identifier: GPL-3.0-only
// Overlay on source while the camera turns and the player stands still (seen in a real test: the boxes of the speech bubbles over the
// NPCs vanished and came back after every flick of the camera although the source text was in view the whole time). A D3D12 picture is
// presented at ~60 Hz: scenery and three speech bubbles slide sideways together in short flicks of the camera (with motion blur), the
// player in the middle stays; the real ScreenTextCapture reads it with Windows OCR and follows the bubbles, and the OverlayPresenter
// decides what is shown, with a hold of 0 (the harshest setting). Reported: how long each bubble's box was shown while its text was in
// view, how far it was from the text, and how many times it was taken down.
//
//   veyra_screen_text_pan_tests     (needs an English OCR language; says so and passes when there is none)
#include "../../src/ui/OverlayPresenter.h"
#include "veyra/engine/ScreenText.h"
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
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

using Microsoft::WRL::ComPtr;
using namespace veyra::engine;
using Clock = std::chrono::steady_clock;
using Presenter = veyra::ui::OverlayPresenter<std::string>;

namespace {
int failures = 0;
void check(bool ok, const char* label) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", label);
    if (!ok) ++failures;
}

constexpr int W = 1920, H = 1080;
constexpr double kSettle = 2.6;   // seconds before the first flick: the OCR reads the bubbles while the camera is still
constexpr double kTotal = 9.5;

struct Flick { double t0, delta, dur; };
// camera offset of the scenery (pixels the scene has slid to the left)
const Flick kFlicks[] = {{2.6, 300, 0.18}, {3.9, -350, 0.20}, {5.2, 250, 0.15}, {6.4, -200, 0.17}, {7.6, 160, 0.14}};
double smooth(double x) { x = std::clamp(x, 0.0, 1.0); return x * x * (3 - 2 * x); }
double cam(double t) {
    double c = 0;
    for (const auto& f : kFlicks) c += f.delta * smooth((t - f.t0) / f.dur);
    return c;
}
double camSpeed(double t) { return std::fabs(cam(t + 0.004) - cam(t - 0.004)) / 0.008; }

struct Bubble {
    const wchar_t* text;
    int worldX, y;
    std::vector<uint8_t> sprite;  // BGRA premultiplied
    int w = 0, h = 0;
};
// Bubbles 0-2 are the ones whose boxes are measured; the others are dark boxes with white letters of the same make, close by (in the real
// scene a neighbouring bubble was taken for the block whenever the search reached it).
Bubble gBubbles[5] = {
    {L"This way for all your smithing needs!", 300, 300},
    {L"It's a conundrum.", 900, 230},
    {L"Come back tomorrow, friend.", 1150, 470},
    {L"What to choose, what to choose...", 780, 380},         // right next to the first bubble, of the same make
    {L"This way for all your smithing needs!", 1250, 330},   // the same words as the first (two NPCs saying the same thing)
};
constexpr int kMeasured = 3;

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

constexpr int kWorldW = W + 1200;
std::vector<uint8_t> gWorld;   // RGBA scenery wider than the picture
std::vector<uint8_t> gPlayer;  // RGBA, W x H, alpha 0 outside the player

bool build() {
    gWorld.resize(size_t(kWorldW) * H * 4);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < kWorldW; ++x) {
            const uint32_t h = hash(uint32_t(x / 5), uint32_t(y / 5));
            const uint8_t v = uint8_t(70 + h % 110);
            uint8_t* p = &gWorld[(size_t(y) * kWorldW + x) * 4];
            p[0] = v; p[1] = uint8_t(v * 9 / 10); p[2] = uint8_t(v * 7 / 10); p[3] = 255;
        }
    gPlayer.assign(size_t(W) * H * 4, 0);
    for (int y = 480; y < 960; ++y)
        for (int x = 880; x < 1040; ++x) {
            const uint32_t h = hash(uint32_t(x / 4), uint32_t(y / 4));
            uint8_t* p = &gPlayer[(size_t(y) * W + x) * 4];
            p[0] = uint8_t(40 + h % 60); p[1] = uint8_t(90 + h % 50); p[2] = uint8_t(150 + h % 70); p[3] = 255;
        }
    Gdiplus::FontFamily family(L"Arial");
    Gdiplus::Font font(&family, 28, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    for (auto& b : gBubbles) {
        Gdiplus::Bitmap measure(8, 8, PixelFormat32bppPARGB);
        Gdiplus::Graphics mg(&measure);
        Gdiplus::RectF r;
        mg.MeasureString(b.text, -1, &font, Gdiplus::PointF(0, 0), &r);
        b.w = int(r.Width) + 34; b.h = int(r.Height) + 20;
        b.sprite.assign(size_t(b.w) * b.h * 4, 0);
        Gdiplus::Bitmap bmp(b.w, b.h, b.w * 4, PixelFormat32bppPARGB, b.sprite.data());
        Gdiplus::Graphics g(&bmp);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAlias);
        Gdiplus::SolidBrush back(Gdiplus::Color(225, 22, 22, 28));
        g.FillRectangle(&back, 0, 0, b.w, b.h);
        Gdiplus::SolidBrush white(Gdiplus::Color(255, 255, 255, 255));
        g.DrawString(b.text, -1, &font, Gdiplus::PointF(16, 9), &white);
        if (bmp.GetLastStatus() != Gdiplus::Ok) return false;
    }
    return true;
}

// One picture: the scenery slid by `cx` (blurred along the slide by `blur` pixels: three samples), the bubbles with it, the player in place.
void draw(uint8_t* out, uint32_t pitch, double cx, double blur) {
    const int base = 600;                         // the scenery column that is at x = 0 when the camera is at 0
    const bool blurred = blur >= 6;
    const int half = int(std::lround(blur / 2));
    const int c0 = base + int(std::lround(cx));
    auto column = [&](int offset) { return std::clamp(c0 + offset, 0, kWorldW - W); };
    for (int y = 0; y < H; ++y) {
        uint8_t* row = out + size_t(y) * pitch;
        const uint8_t* world = &gWorld[size_t(y) * kWorldW * 4];
        if (!blurred) {
            std::memcpy(row, world + size_t(column(0)) * 4, size_t(W) * 4);
        } else {
            const uint8_t* a = world + size_t(column(-half)) * 4;
            const uint8_t* b = world + size_t(column(0)) * 4;
            const uint8_t* c = world + size_t(column(half)) * 4;
            for (int i = 0; i < W * 4; ++i) row[i] = uint8_t((unsigned(a[i]) + b[i] + c[i]) / 3u);
            for (int x = 0; x < W; ++x) row[x * 4 + 3] = 255;
        }
    }
    for (const auto& bub : gBubbles) {
        const int bx = bub.worldX - int(std::lround(cx));
        for (int sy = 0; sy < bub.h; ++sy) {
            const int y = bub.y + sy;
            for (int sx = 0; sx < bub.w; ++sx) {
                const int x = bx + sx;
                if (x < 0 || x >= W) continue;
                unsigned s[4] = {0, 0, 0, 0};
                const int n = blurred ? 3 : 1;
                for (int k = 0; k < n; ++k) {
                    const int ox = !blurred ? 0 : (k - 1) * half;
                    const int px = std::clamp(sx + ox, 0, bub.w - 1);
                    const uint8_t* p = &bub.sprite[(size_t(sy) * bub.w + size_t(px)) * 4];
                    for (int c = 0; c < 4; ++c) s[c] += p[c];
                }
                uint8_t* d = out + size_t(y) * pitch + size_t(x) * 4;
                const unsigned a = s[3] / unsigned(n), inv = 255u - a;
                d[0] = uint8_t(s[2] / unsigned(n) + d[0] * inv / 255u);
                d[1] = uint8_t(s[1] / unsigned(n) + d[1] * inv / 255u);
                d[2] = uint8_t(s[0] / unsigned(n) + d[2] * inv / 255u);
            }
        }
    }
    for (int y = 480; y < 960; ++y)
        std::memcpy(out + size_t(y) * pitch + 880 * 4, &gPlayer[(size_t(y) * W + 880) * 4], 160 * 4);
}

struct Stats {
    int samples = 0, shown = 0, wrong = 0, takenDown = 0;
    double worst = 0;
    bool was = false;
};

} // namespace

int main(int argc, char** argv) {
    const bool follow = !(argc > 1 && std::string(argv[1]) == "nofollow");
    Gdiplus::GdiplusStartupInput in;
    ULONG_PTR token = 0;
    Gdiplus::GdiplusStartup(&token, &in, nullptr);
    Gpu gpu;
    if (!gpu.init()) { std::puts("SKIP no D3D12 device"); return 0; }
    if (!build()) { std::puts("FAIL cannot draw the scene"); return 1; }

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
    options.x = 0; options.y = 0; options.w = 1; options.h = 1;
    options.centeredOnly = false;
    options.language = L"en";
    options.intervalMs = 600;
    options.blocks = true;
    options.follow = follow;
    options.maxBlocks = 32;
    options.maxOcrWidth = 1920;
    capture.start(options);

    Presenter presenter;
    Stats stats[kMeasured];
    const auto begin = Clock::now();
    uint64_t frame = 0;
    std::vector<uint8_t> stage(size_t(pitch) * H);
    double msDraw = 0, msGpu = 0, msRest = 0;
    std::vector<std::string> translated; // text -> shown
    for (;;) {
        const double t = std::chrono::duration<double>(Clock::now() - begin).count();
        if (t > kTotal) break;
        const double c = cam(t);
        const auto tp0 = Clock::now();
        draw(stage.data(), pitch, c, camSpeed(t) * 0.008);
        std::memcpy(mapped, stage.data(), stage.size()); // the upload heap is write-combined: drawn in ordinary memory, copied in one go
        const auto tp1 = Clock::now();
        gpu.reset();
        D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
        dst.pResource = texture.Get(); dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.pResource = upload.Get(); src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, W, H, 1, pitch};
        gpu.list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        gpu.wait(gpu.submit());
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
        const auto tp2 = Clock::now();
        ++frame;
        const auto status = capture.status();
        if (status.failed || (!status.ready && t > 4.0)) { std::puts("SKIP no OCR engine for English on this machine"); return 0; }
        // what the app does with the blocks: the presenter with a hold of 0, every translation ready at once
        std::vector<Presenter::Source> sources;
        for (const auto& b : status.blocks) {
            Presenter::Source s;
            s.id = b.id;
            s.text = std::string(b.text.begin(), b.text.end());
            s.box = {b.u0, b.v0, b.u1, b.v1};
            s.lines = b.lines; s.lineH = b.lineH; s.missedReads = b.missedReads; s.unseenMs = b.unseenMs;
            s.movingLostMs = b.movingLostMs; s.recentlyMoving = b.recentlyMoving;
            s.pictureChanged = b.pictureChanged; s.followLostMs = b.followLostMs; s.panning = b.panning;
            sources.push_back(std::move(s));
        }
        presenter.sync(sources, 0, 32, 0);
        for (const auto& item : presenter.pending()) presenter.ready(item.id, item.source, "T");
        const auto shown = presenter.visible();
        if (t > kSettle - 0.3) {
            for (int k = 0; k < kMeasured; ++k) {
                auto& st = stats[k];
                const double truthX = double(gBubbles[k].worldX) - c;
                const double truthY = double(gBubbles[k].y);
                const Presenter::Item* match = nullptr;
                double best = 1e9;
                for (const auto& item : shown) {
                    const double cx = (double(item.box.u0) + item.box.u1) / 2 * W, cy = (double(item.box.v0) + item.box.v1) / 2 * H;
                    const double tx = truthX + gBubbles[k].w / 2.0, ty = truthY + gBubbles[k].h / 2.0;
                    const double d = std::hypot(cx - tx, cy - ty);
                    if (d < best) { best = d; match = &item; }
                }
                if (std::getenv("PAN_TRACE") && k == 0 && frame % 2 == 0)
                    std::printf("  [trace] t=%.2f cam=%.0f truthX=%.0f shown=%s%.0f dist=%.0f\n", t, c, truthX + gBubbles[0].w / 2.0, match ? "" : "none ",
                                match ? (double(match->box.u0) + match->box.u1) / 2 * W : 0.0, best);
                ++st.samples;
                const bool visible = match && best < 400;
                if (visible) {
                    ++st.shown;
                    st.worst = std::max(st.worst, best);
                    if (best > 80) ++st.wrong;
                }
                if (st.was && !visible) {
                    ++st.takenDown;
                    if (std::getenv("PAN_DEBUG")) {
                        const double tx = truthX + gBubbles[k].w / 2.0;
                        for (const auto& b : status.blocks) {
                            const double cx = (double(b.u0) + b.u1) / 2 * W;
                            if (std::fabs(cx - tx) < 500)
                                std::printf("  [debug] t=%.2f bubble %d down: block id%llu missed=%u unseen=%lld lostMs=%lld movingLost=%lld moving=%d changed=%d panning=%d followed=%d x=%.0f truth=%.0f\n",
                                            t, k + 1, (unsigned long long)b.id, b.missedReads, (long long)b.unseenMs, (long long)b.followLostMs, (long long)b.movingLostMs,
                                            int(b.recentlyMoving), int(b.pictureChanged), int(b.panning), int(b.followed), cx, tx);
                        }
                    }
                }
                st.was = visible;
            }
        }
        const auto tp3 = Clock::now();
        msDraw += std::chrono::duration<double, std::milli>(tp1 - tp0).count(); msGpu += std::chrono::duration<double, std::milli>(tp2 - tp1).count(); msRest += std::chrono::duration<double, std::milli>(tp3 - tp2).count();
        const double next = double(frame) / 60.0;
        const double now = std::chrono::duration<double>(Clock::now() - begin).count();
        if (next > now) std::this_thread::sleep_for(std::chrono::duration<double>(next - now));
    }
    capture.stop();
    upload->Unmap(0, nullptr);

    std::printf("per frame: draw %.1f ms, gpu %.1f ms, status+presenter %.1f ms\n", msDraw / frame, msGpu / frame, msRest / frame);
    std::printf("frames presented: %llu in %.1f s = %.0f fps (blur frames are slow to draw on the CPU)\n", (unsigned long long)frame, kTotal, double(frame) / kTotal);
    std::printf("camera flicks: %zu, scenery slides up to %.0f px/s; follow %s\n", sizeof(kFlicks) / sizeof(kFlicks[0]),
                [&] { double m = 0; for (double t = 0; t < kTotal; t += 0.004) m = std::max(m, camSpeed(t)); return m; }(), follow ? "on" : "off");
    int totalDown = 0, totalWrong = 0, totalShown = 0, totalSamples = 0;
    double worst = 0;
    for (int k = 0; k < kMeasured; ++k) {
        const auto& st = stats[k];
        std::printf("  bubble %d: shown %.0f%% of the time, taken down %d times, off the text by more than 80 px in %.1f%% of the time, worst %.0f px\n", k + 1,
                    st.samples ? 100.0 * st.shown / st.samples : 0.0, st.takenDown, st.samples ? 100.0 * st.wrong / st.samples : 0.0, st.worst);
        totalDown += st.takenDown; totalWrong += st.wrong; totalShown += st.shown; totalSamples += st.samples;
        worst = std::max(worst, st.worst);
    }
    std::printf("  all: shown %.1f%%, taken down %d, wrong place %.1f%%\n", totalSamples ? 100.0 * totalShown / totalSamples : 0.0, totalDown,
                totalSamples ? 100.0 * totalWrong / totalSamples : 0.0);
    // acceptance (for follow on): the text is in view the whole time, so its translation is too
    if (follow) {
        check(totalSamples > 100, "the run produced samples");
        check(totalShown >= 0.97 * totalSamples, "the boxes are shown at least 97% of the time the text is in view");
        check(totalDown <= 1, "at most one box was taken down during five camera flicks (it was ten before the camera was followed)");
        check(totalWrong <= 0.12 * totalSamples, "the boxes are on their text (within 80 px) except for the instants of a flick (a camera flick slides the scenery 2600 px/s)");
    }
    Gdiplus::GdiplusShutdown(token);
    std::puts(failures ? "FAILED" : "OK");
    return failures ? 1 : 0;
}
