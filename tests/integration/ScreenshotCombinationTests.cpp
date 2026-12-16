#include "veyra/engine/EngineController.h"
#include "veyra/Log.h"
#include "veyra/gfx/PresentSink.h"
#include "veyra/sink/ImageExportSink.h"
#include <filesystem>
#include <chrono>
#include <cmath>
#include <thread>
#include <iostream>
#include <string_view>
using namespace veyra::engine;

namespace {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

int originalFixture(HWND window,const std::filesystem::path& dir,const std::wstring& video) {
    using namespace veyra::sink;
    RgbaImage input;input.width=128;input.height=128;input.pixels.resize(128*128*4);
    for(unsigned y=0;y<128;++y)for(unsigned x=0;x<128;++x){
        const size_t p=(size_t(y)*128+x)*4;
        input.pixels[p]=uint8_t(32+x);input.pixels[p+1]=uint8_t(40+y);
        input.pixels[p+2]=uint8_t(50+(x+y)/2);input.pixels[p+3]=255;
    }
    const auto fixture=dir/L"original-fixture-input.png";
    const auto processed=dir/L"original-fixture-processed.png";
    const auto original=dir/L"original-fixture-original.png";
    if(!saveImage(fixture.wstring(),input))return 1;
    EngineController engine;engine.setVolume(0,true);
    EnhancementSettings settings;settings.color.enabled=true;settings.color.exposure=1.0f;
    engine.open(window,video==L"unused"?fixture.wstring():video,PlayerOptions::from(settings));
    auto wait=[&](auto predicate){const auto end=Clock::now()+20s;
        while(Clock::now()<end){MSG m;while(PeekMessageW(&m,nullptr,0,0,PM_REMOVE)){TranslateMessage(&m);DispatchMessageW(&m);}
            const auto s=engine.snapshot();if(s.failed)return false;if(predicate(s))return true;std::this_thread::sleep_for(10ms);}return false;};
    bool ok=wait([](const auto& s){return s.frames>=1&&!s.applying;});
    if(ok){engine.saveFrame(processed.wstring());ok=wait([&](const auto& s){return s.savedFramePath==processed.wstring();});}
    if(ok){engine.comparison(1,false);engine.saveFrame(original.wstring(),0,HdrScreenshotMode::AutoSdr,true);engine.comparison(0,false);
        ok=wait([&](const auto& s){return s.savedFramePath==original.wstring();});}
    RgbaImage a,b;
    ok=ok&&loadImage(original.wstring(),a)&&loadImage(processed.wstring(),b)&&
       a.width==input.width&&a.height==input.height&&b.width==input.width&&b.height==input.height;
    if(ok){double sourceError=0,effectDifference=0;size_t n=0;
        for(size_t p=0;p<input.pixels.size();p+=4)for(size_t c=0;c<3;++c){
            sourceError+=std::abs(int(a.pixels[p+c])-int(input.pixels[p+c]));
            effectDifference+=std::abs(int(a.pixels[p+c])-int(b.pixels[p+c]));++n;}
        sourceError/=n;effectDifference/=n;
        std::cout<<"FIXTURE originalError="<<sourceError<<" effectDifference="<<effectDifference<<std::endl;
        ok=sourceError<=3.0&&effectDifference>=10.0;
    }
    engine.stop();return ok?0:1;
}

int liveScreenshot(HWND window, const wchar_t* input, const std::filesystem::path& dir,
                   bool capture, bool vfg, bool hdr, bool simulateCapture) {
    EngineController engine;
    engine.setVolume(0, true);
    PresentationSettings presentation;
    presentation.display = DisplaySync::Tearing;
    engine.requestPresentation(presentation);
    PlayerOptions options;
    options.fg = vfg;
    options.captureReplayForTest = simulateCapture;
    options.settings.content = ContentRate::Transport;
    if (vfg) {
        options.settings.frameGenerationBackend = FrameGenerationBackend::Vfg;
        options.settings.vfgQuality = 1;
        options.settings.vfgAutoRegulate = false;
    }
    RecordingSettings replay;
    replay.directory = dir.wstring();
    replay.audio = false;
    std::wstring error;
    if (!engine.setReplay(true, replay, error)) {
        std::wcerr << L"Cannot enable replay: " << error << L'\n';
        return 1;
    }
    engine.open(window, input, options);
    auto wait = [&](auto predicate, auto timeout) {
        const auto deadline = Clock::now() + timeout;
        while (Clock::now() < deadline) {
            MSG message;
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
            const auto status = engine.snapshot();
            const auto buffer = engine.replaySnapshot();
            if (status.failed || buffer.failed) {
                std::wcerr << status.status << L" / " << buffer.error << L'\n';
                return false;
            }
            if (predicate(status, buffer)) return true;
            std::this_thread::sleep_for(3ms);
        }
        return false;
    };
    const auto path = dir / L"live.png";
    auto actual = path;
    if (hdr) actual.replace_extension(L".jxr");
    bool ok = wait([&](const auto& status, const auto& buffer) {
        return status.frames >= 120 && buffer.frames >= 90 &&
               (!vfg || status.metrics.flow.counters.generatedPresented >= 20);
    }, 10s);
    if (ok) {
        const auto head = engine.snapshot();
        ok = head.sourceWidth == 3840 && head.sourceHeight == 2160 &&
             !head.nrActive && !head.srActive && head.fgActive == vfg && head.sourceHdr == hdr;
        const auto replayBefore = engine.replaySnapshot();
        const auto mark = Clock::now();
        const auto mark100ns = std::chrono::duration_cast<std::chrono::nanoseconds>(mark.time_since_epoch()).count() / 100;
        if (capture) engine.saveFrame(path.wstring(), 0,
            hdr ? veyra::sink::HdrScreenshotMode::HdrOnly : veyra::sink::HdrScreenshotMode::AutoSdr);
        std::cout << "SCREENSHOT_BEGIN capture=" << capture << " host100ns=" << mark100ns
                  << " source=" << head.sourceWidth << 'x' << head.sourceHeight
                  << " vfg=" << vfg << " hdr=" << hdr
                  << " generated=" << head.metrics.flow.counters.generatedPresented
                  << " replayFrames=" << replayBefore.frames << std::endl;
        if (capture) {
            uint64_t framesWhileSaving = 0;
            const bool saved = wait([&](const auto& status, const auto&) {
                if (status.savedFramePath == actual.wstring()) return true;
                framesWhileSaving = status.frames - head.frames;
                return false;
            }, 6s);
            const auto elapsed = Clock::now() - mark;
            std::cout << "SCREENSHOT_DONE saved=" << saved << " elapsedMs="
                      << std::chrono::duration<double, std::milli>(elapsed).count()
                      << " framesWhileSaving=" << framesWhileSaving << std::endl;
            // A fast encode can legitimately finish before the next live frame.
            ok = saved && (elapsed < 250ms || framesWhileSaving >= 3) && ok;
        }
        ok = wait([&](const auto&, const auto& buffer) {
            return Clock::now() >= mark + 2s && buffer.frames >= replayBefore.frames + 20;
        }, 6s) && ok;
        const auto replayAfter = engine.replaySnapshot();
        std::cout << "SCREENSHOT_WINDOW replayFrames=" << replayAfter.frames - replayBefore.frames
                  << " replayDrops=" << replayAfter.dropped - replayBefore.dropped << std::endl;
    }
    engine.setReplay(false, replay, error);
    engine.stop();
    const bool stopped = wait([&](const auto&, const auto&) { return engine.idle(); }, 6s);
    if (ok && capture) {
        veyra::sink::RgbaImage image;
        ok = veyra::sink::loadImage(actual.wstring(), image) && image.width == 3840 && image.height == 2160;
    }
    return ok && stopped ? 0 : 1;
}
}

int wmain(int argc,wchar_t** argv){
    constexpr std::wstring_view screenshotMode = L"--live-screenshot";
    constexpr std::wstring_view controlMode = L"--live-control";
    constexpr std::wstring_view fileScreenshotMode = L"--file-screenshot";
    constexpr std::wstring_view fileControlMode = L"--file-control";
    const auto mode = argc == 4 ? std::wstring_view(argv[3]) : std::wstring_view{};
    const bool file = mode.starts_with(fileScreenshotMode) || mode.starts_with(fileControlMode);
    const auto shot = file ? fileScreenshotMode : screenshotMode;
    const auto control = file ? fileControlMode : controlMode;
    const bool screenshot = mode.starts_with(shot);
    const size_t prefix = screenshot ? shot.size() : mode.starts_with(control) ? control.size() : 0;
    const auto suffix = mode.substr(prefix);
    const bool live = prefix && (suffix.empty() || suffix == L"-hdr" || suffix == L"-vfg" || suffix == L"-vfg-hdr");
    const bool fixture=argc==4&&mode==L"--original-fixture";
    if(argc!=3&&!live&&!fixture)return 2;
    const std::filesystem::path dir=argv[2];std::filesystem::create_directories(dir);
    if(live)veyra::Logger::instance().startAsync();
    veyra::Logger::instance().openFile((dir/L"engine.log").wstring());
    if(FAILED(CoInitializeEx(nullptr,COINIT_MULTITHREADED)))return 2;
    HWND window=CreateWindowExW(0,L"STATIC",L"Screenshot combination regression",WS_OVERLAPPEDWINDOW|WS_VISIBLE,80,80,960,600,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    if(!window){CoUninitialize();return 2;}
    if(fixture){const int result=originalFixture(window,dir,argv[1]);DestroyWindow(window);CoUninitialize();return result;}
    if(live){
        const int result=liveScreenshot(window, argv[1], dir, screenshot,
                                        suffix.starts_with(L"-vfg"), suffix.ends_with(L"-hdr"), !file);
        DestroyWindow(window);CoUninitialize();return result;
    }
    int failures=0;
    for(bool nr:{false,true})for(bool hdr:{false,true}){
        EngineController engine;engine.setVolume(0,true);EnhancementSettings settings;settings.nr=nr;settings.videoHdr.enabled=hdr;
        engine.open(window,argv[1],PlayerOptions::from(settings));
        auto wait=[&](auto predicate){const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(20);
            while(std::chrono::steady_clock::now()<end){MSG m;while(PeekMessageW(&m,nullptr,0,0,PM_REMOVE)){TranslateMessage(&m);DispatchMessageW(&m);}const auto s=engine.snapshot();if(s.failed)return false;if(predicate(s))return true;std::this_thread::sleep_for(std::chrono::milliseconds(10));}return false;};
        bool ok=wait([&](const auto& s){return s.frames>=12&&(!nr||s.nrActive);});
        for(bool paused:{false,true}){
            if(paused){engine.pause(true);ok=wait([](const auto& s){return s.transport==TransportState::Paused;})&&ok;}
            const auto base=dir/(std::to_wstring(nr)+L"-"+std::to_wstring(hdr)+L"-"+std::to_wstring(paused)+L".png");
            auto actual=base;const bool hdrOutput=hdr&&veyra::gfx::PresentSink::hdrDisplayActive(window);
            if(hdrOutput){
                // Exercise all three HDR screenshot modes (AutoSdr, Both, HdrOnly).
                const auto sdrPath=dir/(std::to_wstring(nr)+L"-"+std::to_wstring(hdr)+L"-"+std::to_wstring(paused)+L"-sdr.png");
                engine.saveFrame(sdrPath.wstring(), 0, veyra::sink::HdrScreenshotMode::AutoSdr);
                const bool sdrSaved=wait([&](const auto& s){return s.savedFramePath==sdrPath.wstring()&&std::filesystem::exists(sdrPath);});
                veyra::sink::RgbaImage sdrDecoded;
                ok=sdrSaved&&veyra::sink::loadImage(sdrPath.wstring(),sdrDecoded)&&sdrDecoded.width>0&&sdrDecoded.height>0&&ok;

                const auto bothPng=dir/(std::to_wstring(nr)+L"-"+std::to_wstring(hdr)+L"-"+std::to_wstring(paused)+L"-both.png");
                auto bothJxr=bothPng;bothJxr.replace_extension(L".jxr");
                engine.saveFrame(bothPng.wstring(), 0, veyra::sink::HdrScreenshotMode::Both);
                const bool bothSaved=wait([&](const auto& s){return s.savedFramePath==bothPng.wstring()&&s.savedFrameSecondaryPath==bothJxr.wstring()&&std::filesystem::exists(bothPng)&&std::filesystem::exists(bothJxr);});
                veyra::sink::RgbaImage bothSdrDecoded, bothHdrDecoded;
                ok=bothSaved&&veyra::sink::loadImage(bothPng.wstring(),bothSdrDecoded)&&veyra::sink::loadImage(bothJxr.wstring(),bothHdrDecoded)&&ok;

                actual.replace_extension(L".jxr");
                engine.saveFrame(base.wstring(), 0, veyra::sink::HdrScreenshotMode::HdrOnly);
            }else{
                engine.saveFrame(base.wstring());
            }
            const bool saved=wait([&](const auto&){return std::filesystem::exists(actual)&&std::filesystem::file_size(actual)>100;});
            veyra::sink::RgbaImage decoded;const bool reopened=saved&&veyra::sink::loadImage(actual.wstring(),decoded)&&decoded.width>0&&decoded.height>0;
            std::cout<<"SCREENSHOT nr="<<nr<<" hdrRequested="<<hdr<<" hdrOutput="<<hdrOutput<<" paused="<<paused<<" saved="<<saved<<" reopened="<<reopened<<std::endl;ok=reopened&&ok;
            // A hold request remains original even if comparison is released
            // immediately after the request. Exercise live and paused paths.
            const auto original=dir/(std::to_wstring(nr)+L"-"+std::to_wstring(hdr)+L"-"+std::to_wstring(paused)+L"-original.png");
            engine.comparison(1,false);
            engine.saveFrame(original.wstring(),0,veyra::sink::HdrScreenshotMode::AutoSdr,true);
            engine.comparison(0,false);
            const bool originalSaved=wait([&](const auto& s){return s.savedFramePath==original.wstring()&&std::filesystem::exists(original);});
            veyra::sink::RgbaImage originalImage;
            const bool originalReopened=originalSaved&&veyra::sink::loadImage(original.wstring(),originalImage)&&originalImage.width>0&&originalImage.height>0;
            std::cout<<"ORIGINAL nr="<<nr<<" hdrRequested="<<hdr<<" paused="<<paused<<" saved="<<originalSaved<<" reopened="<<originalReopened<<std::endl;
            ok=originalReopened&&ok;
            // On a paused SDR frame with all enhancements disabled, the two
            // paths must encode the same picture. This catches transfer-curve
            // mistakes and stale or unrelated originals, not just file I/O.
            if(paused&&!nr&&!hdr&&reopened&&originalReopened){
                bool matching=decoded.width==originalImage.width&&decoded.height==originalImage.height&&decoded.pixels.size()==originalImage.pixels.size();
                double total=0;size_t samples=0;
                if(matching){
                    for(size_t p=0;p+3<decoded.pixels.size();p+=4)for(size_t c=0;c<3;++c){
                        total+=std::abs(int(decoded.pixels[p+c])-int(originalImage.pixels[p+c]));++samples;
                    }
                    matching=samples&&total/double(samples)<=3.0;
                }
                std::cout<<"ORIGINAL_SDR meanError="<<(samples?total/double(samples):-1)<<" matching="<<matching<<std::endl;
                ok=matching&&ok;
            }
        }
        failures+=!ok;engine.stop();
    }
    DestroyWindow(window);CoUninitialize();return failures?1:0;
}
