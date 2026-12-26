// QML bridge: Subtitles responsibilities.
#include "../QmlPlayerBridge_p.h"
#include "../LiveTranslation.h"
#include "../GameSubController.h"
#include "../GameSubPaths.h"
#include "../GameSubSubtitlePolicy.h"
#include <QThread>
#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include "veyra/ui/VideoOverlayLayout.h"
#include "veyra/ui/LiveOverlayLayout.h"
#include <QDesktopServices>
#include <QUrl>

namespace veyra::ui {
// --- subtitles (P4-c) --------------------------------------------------------
namespace {
const wchar_t* const kSubtitleFonts[] = {L"Microsoft YaHei UI", L"SimHei", L"SimSun", L"DengXian", L"Arial", L"Segoe UI"};
bool subtitleIsChinese(const engine::SubtitleTrack& t) {
    const auto has = [](const std::wstring& s, const wchar_t* k) { return s.find(k) != std::wstring::npos; };
    return has(t.language, L"chi") || has(t.language, L"zho") || has(t.language, L"zh") || has(t.name, L"中") ||
           has(t.name, L"简") || has(t.name, L"繁");
}
} // namespace
void ensureGdiplus() {
    static ULONG_PTR token = 0;
    if (token) return;
    Gdiplus::GdiplusStartupInput input;
    if (Gdiplus::GdiplusStartup(&token, &input, nullptr) != Gdiplus::Ok) token = 0;
}
void QmlPlayerBridge::refreshSubtitles(const std::wstring& media, const std::wstring& sidecarHint) {
    auto& i = *impl_;
    i.subTracks.clear(); i.subExternal = i.subLoaded = 0;
    i.subPrimary = i.subSecondary = -1; i.subPrimaryChosen = i.subSecondaryChosen = false;
    i.subSidecarHint = sidecarHint;
    const bool hasLocalScan = QFileInfo(QString::fromStdWString(media)).isFile() ||
                              (!sidecarHint.empty() && QFileInfo(QString::fromStdWString(sidecarHint)).isFile());
    i.subStatus = hasLocalScan ? tr("正在读取字幕") : QString{};
    if(i.subFileLoader)i.subFileGeneration=i.subFileLoader->requestFile(L"");
    i.subFilePath.clear();
    if (i.subAlignWorker.joinable()) { i.subAlignWorker.request_stop(); i.subAlignWorker = {}; }
    i.subAligning = false; i.subAlignReady = false;
    requestSubtitleScan(media, sidecarHint);
    emit subtitlesChanged();
}
void QmlPlayerBridge::requestSubtitleScan(const std::wstring& path, const std::wstring& sidecarHint) {
    auto& i = *impl_;
    i.subMedia = path;
    i.subSidecarHint = sidecarHint;
    if (!i.subLoader) i.subLoader = std::make_unique<engine::SubtitleLoader>();
    // A file on a server is scanned only while playback has its buffer (#48): a second reader
    // that takes the same share's bandwidth would starve the picture it is meant to subtitle.
    const bool server = !path.empty() && (media::httpMediaInput(path) || engine::subtitleServerFile(path));
    i.subScanGate = server ? std::make_shared<std::atomic<bool>>(false) : nullptr;
    i.subScanOpen = false;
    i.subLoader->setReadGate(i.subScanGate);
    if (server) i.subStatus = tr("字幕将在视频缓冲好后读取");
    i.subGeneration = i.subLoader->request(path, sidecarHint);
}
namespace {
// The blocks a screen text reader found, as the live translation takes them.
template <class T> QStringList passedLines(const T& b) {
    QStringList out;
    for (const auto& t : b.passed) out << QString::fromStdWString(t);
    return out;
}
std::vector<LiveTranslation::ScreenBlockInput> translationBlocks(const engine::ScreenTextStatus& onScreen) {
    std::vector<LiveTranslation::ScreenBlockInput> blocks;
    blocks.reserve(onScreen.blocks.size());
    for (const auto& b : onScreen.blocks)
        blocks.push_back({b.id, QString::fromStdWString(b.text), QRectF(b.u0, b.v0, double(b.u1) - b.u0, double(b.v1) - b.v0),
                          b.lines, double(b.lineH), b.missedReads, b.unseenMs, b.movingLostMs, b.recentlyMoving, b.pictureChanged, b.followLostMs, b.panning, b.hasColor, b.rgb, b.replaced, passedLines(b), b.passedCount, b.swaps});
    return blocks;
}
} // namespace

void QmlPlayerBridge::tickSubtitles() {
    auto& i = *impl_;
    // The capture key: the release event is not trusted alone (it was not seen in the field): the key's real state is looked at too.
    if (liveTranslation_->captureKeyHeld() && i.captureKeyVk > 0 && !(GetAsyncKeyState(i.captureKeyVk) & 0x8000)) {
        veyra::log::info("live-translate", "capture key found up by polling");
        liveTranslation_->setCaptureKeyHeld(false);
    }
    bool changed = false;
    const auto& n = i.snapshot.network;
    // The URL may have no extension. Wait for the playback demuxer to identify the stream.
    if (i.subMedia.empty() && i.liveKind == QLatin1String("url") && i.onlineSourcePageUrl.isEmpty() &&
        i.openingSessionId != 0 && i.snapshot.sessionId == i.openingSessionId &&
        !i.snapshot.failed && n.httpMatroskaSubtitles && n.state != media::NetworkStats::State::Failed) {
        requestSubtitleScan(i.sourceLabel, i.subSidecarHint);
        changed = true;
    }
    if (i.subScanGate) {
        // Opens once playback holds a few seconds ahead (or has read the whole file), closes when
        // it runs short, and never opens for a server too slow for the stream itself.
        const bool ended = n.active && n.state == media::NetworkStats::State::Ended;
        const bool healthy = n.active && !n.bandwidthLow && n.state == media::NetworkStats::State::Playing;
        const bool http = media::httpMediaInput(i.subMedia);
        const double needed = http ? (i.subScanOpen?0.5:1.0) : (i.subScanOpen?1.0:3.0);
        const bool open = ended || (healthy && n.bufferedSeconds >= needed);
        if (open != i.subScanOpen) {
            i.subScanOpen = open;
            i.subScanGate->store(open);
            veyra::log::info("subtitle", std::format("server scan gate {} (buffer {:.1f}s)", open ? "open" : "closed", n.bufferedSeconds));
            if (open && i.subStatus == tr("字幕将在视频缓冲好后读取")) { i.subStatus = tr("正在读取字幕"); changed = true; }
        }
    }
    if (i.subLoader) {
        if (auto result = i.subLoader->poll(); result && result->generation == i.subGeneration) {
            // Replace the loader's tracks, keep user-loaded files and per-track offsets.
            const size_t count = result->tracks.size();
            for (size_t k = 0; k < std::min(i.subLoaded, count); ++k)
                result->tracks[k].offsetMs = i.subTracks[i.subExternal + k].offsetMs;
            i.subTracks.erase(i.subTracks.begin() + std::ptrdiff_t(i.subExternal),
                              i.subTracks.begin() + std::ptrdiff_t(i.subExternal + i.subLoaded));
            i.subTracks.insert(i.subTracks.begin() + std::ptrdiff_t(i.subExternal),
                               std::make_move_iterator(result->tracks.begin()), std::make_move_iterator(result->tracks.end()));
            i.subLoaded = count;
            if(result->complete&&(i.subStatus==tr("正在读取字幕")||i.subStatus==tr("字幕将在视频缓冲好后读取")))i.subStatus.clear();
            int firstUsable = -1, firstChinese = -1;
            for (size_t k = 0; k < i.subTracks.size(); ++k) {
                if (!i.subTracks[k].usable()) continue;
                if (firstUsable < 0) firstUsable = int(k);
                if (firstChinese < 0 && subtitleIsChinese(i.subTracks[k])) firstChinese = int(k);
            }
            if (!i.subPrimaryChosen) i.subPrimary = firstChinese >= 0 ? firstChinese : firstUsable;
            if (!i.subSecondaryChosen && i.prefBool("subtitleSecondLanguage", false)) {
                int candidate = -1;
                for (size_t k = 0; k < i.subTracks.size(); ++k)
                    if (i.subTracks[k].usable() && int(k) != i.subPrimary) { candidate = int(k); break; }
                i.subSecondary = candidate;
            }
            if (result->complete)
                for (const auto& t : i.subTracks)
                    veyra::log::info("subtitle", std::format("track name={} codec={} embedded={} cues={} usable={}",
                        QString::fromStdWString(t.name).toStdString(), QString::fromStdWString(t.codec).toStdString(),
                        t.embedded ? 1 : 0, t.cues.size(), t.usable() ? 1 : 0));
            veyra::log::info("subtitle", std::format("tracks={} primary={} secondary={}", i.subTracks.size(), i.subPrimary, i.subSecondary));
            changed = true;
        }
    }
    if(i.subFileLoader){
        if(auto result=i.subFileLoader->poll();result&&result->generation==i.subFileGeneration&&result->complete&&!i.subFilePath.empty()){
            const auto file=QFileInfo(QString::fromStdWString(i.subFilePath)).fileName();
            i.subFilePath.clear();
            const bool usable=std::any_of(result->tracks.begin(),result->tracks.end(),[](const auto& t){return t.usable();});
            if(!usable){
                const auto detail=result->tracks.empty()?tr("文件格式不支持、数据损坏或没有字幕内容"):uiText(result->tracks.front().note);
                i.subStatus=tr("外部字幕加载失败：%1 · %2").arg(file,detail);
                emit notice(i.subStatus,true);
            }else{
                const int added=int(result->tracks.size());
                int first=0;
                while(!result->tracks[size_t(first)].usable())++first;
                i.subTracks.insert(i.subTracks.begin(),std::make_move_iterator(result->tracks.begin()),std::make_move_iterator(result->tracks.end()));
                i.subExternal+=size_t(added);
                if(i.subSecondary>=0)i.subSecondary+=added;
                if(i.subAlignTrack>=0)i.subAlignTrack+=added;
                i.subPrimary=first;i.subPrimaryChosen=true;
                i.subStatus=tr("已加载外部字幕：%1").arg(file);
                veyra::log::info("subtitle",std::format("external loaded tracks={} file={}",added,file.toStdString()));
            }
            changed=true;
            if (!i.onlinePendingSubFiles.isEmpty()) {
                const QString nextSub = i.onlinePendingSubFiles.takeFirst();
                loadSubtitleFile(nextSub);
            }
        }
    }
    if (i.subAlignReady.exchange(false) && i.subAlignGeneration == i.subGeneration &&
        i.subAlignTrack >= 0 && size_t(i.subAlignTrack) < i.subTracks.size()) {
        const int alignedOffset = std::clamp(i.subAlignOffset.load(), -30000, 30000);
        i.subTracks[size_t(i.subAlignTrack)].offsetMs = alignedOffset;
        std::lock_guard lock(i.subAlignMutex);
        i.subStatus = tr("自动对齐：%1（Z/X 可微调）").arg(uiText(i.subAlignDetail));
        veyra::log::info("subtitle", std::format("auto align applied offsetMs={}", alignedOffset));
        changed = true;
    }
    if (i.subAligning.load() != (i.subStatus.startsWith(tr("正在自动对齐")))) changed = true;
    if (changed) emit subtitlesChanged();

    const auto& s = i.snapshot;
    updateGameSubGpuPriorityCap();
    gameSub_->setPlaybackActive(gameSubEnabled() && gameSubPlaybackAllowed(s.running, s.image, s.failed,
        i.openingSource, s.transport == engine::TransportState::Playing), s.sessionId);
    liveTranslation_->setPlayback(s.sessionId, !gameSubEnabled() && s.running && !s.image &&
        s.transport == engine::TransportState::Playing, false);
    // On-screen text (capture card, PS5/Xbox/PC streaming, video): the engine reads the
    // chosen region of the presented picture only while this source is on.
    // "Overlay on source" (liveSubtitlePosition 2): used with the screen text source, in any Area to read;
    // otherwise LiveTranslation draws the usual caption (Auto) and the preference is left as it is.
    const double overlayHold = i.prefs.contains("liveOverlayHoldSeconds") ? i.prefs.value("liveOverlayHoldSeconds").toDouble() : 0.0;
    liveTranslation_->setCaptureShowMs(int(std::lround((i.prefs.contains("captureShowSeconds") ? i.prefs.value("captureShowSeconds").toDouble() : 2.5) * 1000.0)));
    liveTranslation_->setOverlay(!gameSubEnabled() && i.prefInt("liveSubtitlePosition", 0) == 2, int(std::lround(overlayHold * 1000.0)),
                                i.prefInt("liveOverlayMaxBlocks", 0)); // 0: no limit
    const bool screenText = !gameSubEnabled() && liveTranslation_->screenTextWanted();
    const uint32_t requestBytes = liveTranslation_->provider() == LiveTranslation::MyMemory ? 480u : 900u; // (MyMemory takes 500)
    engine::ScreenTextOptions screenOptions;
    if (screenText) {
        screenOptions.requestBytes = requestBytes;
        const QRectF r = liveTranslation_->screenTextRect();
        screenOptions.x = float(r.x()); screenOptions.y = float(r.y());
        screenOptions.w = float(r.width()); screenOptions.h = float(r.height());
        screenOptions.centeredOnly = liveTranslation_->screenTextCentered();
        screenOptions.language = liveTranslation_->screenTextLanguage().toStdWString();
        screenOptions.intervalMs = uint32_t(liveTranslation_->screenTextIntervalMs());
        screenOptions.blocks = liveTranslation_->overlayActive();
        screenOptions.follow = screenOptions.blocks && i.prefBool("liveOverlayFollow", true);
        // OCR detail (every kind of live translation of the screen): 0 fast (1920 px wide), 1 balanced (2560, default), 2 high (3840: a 4K picture is read as it is)
        {
            const int detail = std::clamp(i.prefInt("liveOverlayOcrDetail", 1), 0, 2);
            // (a caption gains nothing from more than 2560: measured on 4K pictures, the same text at three times the cost)
            screenOptions.maxOcrWidth = detail == 0 ? 1920u : detail == 1 || !screenOptions.blocks ? 2560u : 3840u;
        }
        // The looks of one read run together, so a dialogue that changes fast is read often enough to miss no line (the whole picture only on a
        // processor that has the threads to spare).
        screenOptions.burst = screenOptions.w * screenOptions.h < 0.45f || QThread::idealThreadCount() >= 12;
        screenOptions.maxBlocks = liveTranslation_->overlayMaxBlocks() == 0 ? 256u : uint32_t(liveTranslation_->overlayMaxBlocks());
    }
    if (screenText != i.screenTextOn || (screenText && !(screenOptions == i.screenTextOptions))) {
        i.engine.setScreenText(screenText, screenOptions);
        i.screenTextOn = screenText;
        i.screenTextOptions = screenOptions;
    }
    if (screenText) {
        const auto onScreen = i.engine.screenTextSnapshot();
        liveTranslation_->acceptScreenText(QString::fromStdWString(onScreen.text), onScreen.ready,
                                           onScreen.error.empty() ? QString() : uiText(onScreen.error),
                                           QString::fromStdWString(onScreen.reading), int(onScreen.words), passedLines(onScreen), onScreen.passedCount);
        if (liveTranslation_->overlayActive()) {
            liveTranslation_->acceptScreenBlocks(translationBlocks(onScreen));
        }
    }
    // Capture translation (the C key): a second reader reads the whole picture while it is wanted, beside the live one.
    if (gameSubEnabled() && liveTranslation_->captureActive()) liveTranslation_->cancelCapture();
    const bool captureText = liveTranslation_->captureActive();
    engine::ScreenTextOptions captureOptions;
    if (captureText) {
        captureOptions.requestBytes = requestBytes;
        captureOptions.x = 0.0f; captureOptions.y = 0.0f; captureOptions.w = 1.0f; captureOptions.h = 1.0f;
        captureOptions.centeredOnly = false;
        captureOptions.language = liveTranslation_->screenTextLanguage().toStdWString();
        captureOptions.intervalMs = 100;                  // read after read (one at a time): the picture is translated once two of them agree
        captureOptions.settleMs = 0;
        captureOptions.burst = true;
        captureOptions.blocks = true;
        captureOptions.follow = true;                     // the box keeps up with moving text (like the live one)
        captureOptions.maxOcrWidth = 3840u;               // read as it is, even on a 4K picture: this is one read, not a stream
        captureOptions.maxBlocks = 256u;                  // no limit on the blocks
    }
    if (captureText != i.captureTextOn || (captureText && !(captureOptions == i.captureTextOptions))) {
        i.engine.setCaptureText(captureText, captureOptions);
        i.captureTextOn = captureText;
        i.captureTextOptions = captureOptions;
    }
    if (captureText) {
        const auto onScreen = i.engine.captureTextSnapshot();
        liveTranslation_->acceptCaptureBlocks(translationBlocks(onScreen), onScreen.error.empty() ? QString() : uiText(onScreen.error), onScreen.reads);
    }
    drawSubtitleOverlay();
}

bool QmlPlayerBridge::gameSubEnabled() const { return gameSub_->enabled(); }
QString QmlPlayerBridge::gameSubStatus() const { return gameSub_->statusText(); }
QVariantMap QmlPlayerBridge::gameSubCaption() const {
    const auto& s=impl_->snapshot;
    const bool active=gameSubEnabled() && gameSubPlaybackAllowed(s.running,s.image,s.failed,
        impl_->openingSource,s.transport==engine::TransportState::Playing);
    QString kind;
    switch(gameSub_->captionSource()) {
    case GameSubSource::Radio: kind=QStringLiteral("radio");break;
    case GameSubSource::Podcast: kind=QStringLiteral("podcast");break;
    case GameSubSource::Police: kind=QStringLiteral("police");break;
    case GameSubSource::Npc: kind=QStringLiteral("npc");break;
    default: break;
    }
    return {{"visible",active},{"original",active?gameSub_->sourceText():QString{}},
            {"translation",active?gameSub_->translatedText():QString{}},{"source",kind},
            {"audioId",active?gameSub_->audioId():QString{}},
            {"channels",active?gameSub_->channelCaptions():QVariantList{}}};
}
QVariantMap QmlPlayerBridge::gameSubMusic() const {
    const auto& s=impl_->snapshot;
    const bool active=gameSubEnabled() && gameSubPlaybackAllowed(s.running,s.image,s.failed,
        impl_->openingSource,s.transport==engine::TransportState::Playing);
    return active ? gameSub_->music() : QVariantMap{};
}
QVariantMap QmlPlayerBridge::gameSubPolice() const {
    const auto& s=impl_->snapshot;
    const bool active=gameSubEnabled() && gameSubPlaybackAllowed(s.running,s.image,s.failed,
        impl_->openingSource,s.transport==engine::TransportState::Playing);
    return active ? gameSub_->police() : QVariantMap{};
}
QUrl QmlPlayerBridge::gameSubHudSource() const {
    auto& i = *impl_;
    if (!i.gameSubHudSourceChecked) {
        const auto player = QDir(QCoreApplication::applicationDirPath()).filesystemPath();
        auto file = findGameSubHud(gameSubRoot(player));
        if (file.empty()) file = findGameSubHud(player / L"GameSub");
        i.cachedGameSubHudSource = file.empty() ? QUrl{} : QUrl::fromLocalFile(QString::fromStdWString(file.wstring()));
        i.gameSubHudSourceChecked = true;
    }
    return i.cachedGameSubHudSource;
}

QVariantMap QmlPlayerBridge::videoOverlayLayout(double width,double height,double pixelRatio) const {
    const auto& s=impl_->snapshot;
    const auto projected=makeVideoOverlayLayout(impl_->engine.previewView(),float(width),float(height),
        float(s.metrics.resolution.output.width),float(s.metrics.resolution.output.height),float(pixelRatio),
        float(impl_->subBottomInset),impl_->gameSubAppearance());
    const auto& v=projected.video;
    const auto& b=projected.caption;
    return {{"videoRect",QRectF(v[0],v[1],v[2],v[3])},
            {"captionRect",QRectF(b.left,b.top,std::max(0.f,b.right-b.left),std::max(0.f,b.bottom-b.top))},
            {"fontPx",b.fontPx}};
}

QString QmlPlayerBridge::gameSubDatabaseName() const { return gameSub_->databaseName(); }
QString QmlPlayerBridge::gameSubDirectory() const { return gameSub_->directory(); }
bool QmlPlayerBridge::openGameSubDirectory() const {
    const QString path = gameSub_->directory();
    if (path.isEmpty()) return false;
    QDir().mkpath(path);
    return QDesktopServices::openUrl(QUrl::fromLocalFile(path));
}
int QmlPlayerBridge::gameSubOffsetMs() const { return clampGameSubOffsetMs(impl_->prefInt("gameSubOffsetMs", 0)); }
void QmlPlayerBridge::setGameSubOffsetMs(int offsetMs) { setPreference(QStringLiteral("gameSubOffsetMs"), clampGameSubOffsetMs(offsetMs)); }
int QmlPlayerBridge::gameSubDisplayMode() const {
    return static_cast<int>(validatedGameSubDisplayMode(impl_->prefInt("gameSubDisplayMode", 0)));
}
void QmlPlayerBridge::setGameSubDisplayMode(int mode) {
    setPreference(QStringLiteral("gameSubDisplayMode"), static_cast<int>(validatedGameSubDisplayMode(mode)));
}

int QmlPlayerBridge::gameSubNpcMode() const { return impl_->prefInt("gameSubNpcMode", 1) == 1 ? 1 : 0; }
void QmlPlayerBridge::setGameSubNpcMode(int mode) {
    setPreference(QStringLiteral("gameSubNpcMode"), mode == 1 ? 1 : 0);
}

void QmlPlayerBridge::setGameSubEnabled(bool enabled) {
    if (enabled) impl_->gameSubHudSourceChecked = false;
    if (!setPreference(QStringLiteral("gameSubEnabled"), enabled)) return;
    // A worker failure can disable recognition while the saved choice stays on.
    // Clicking on again must retry even when the preference itself is unchanged.
    if (enabled != gameSubEnabled()) applyPreference(QStringLiteral("gameSubEnabled"));
}

void QmlPlayerBridge::updateDisplayHud(const QVariantMap& state) {
    auto& i = *impl_;
    const bool active = state.value(QStringLiteral("active")).toBool();
    if (!active) {
        if (i.displayHud) i.displayHud->setState(state);
        else if (i.engine.displayOverlays().gameSubHud.serial() != 0)
            i.engine.displayOverlays().gameSubHud.publish({});
        updateGameSubGpuPriorityCap();
        return;
    }
    const QUrl source = gameSubHudSource();
    if (!i.displayHud) {
        i.displayHud = std::make_unique<RecordingHudRenderer>(
            &i.engine.displayOverlays().gameSubHud, source, /*displayMode=*/true);
        connect(i.displayHud.get(), &RecordingHudRenderer::loadFailed,
                this, &QmlPlayerBridge::gameSubHudLoadFailed);
    } else {
        i.displayHud->setSource(source);
    }
    i.displayHud->setState(state);
    updateGameSubGpuPriorityCap();
}

void QmlPlayerBridge::updateCaptureHud(const QVariantMap& state) {
    auto& i = *impl_;
    const bool needRecording = (recording() || replayEnabled() || bool(i.activeRecordingHudMailbox))
        && i.prefBool("recordGameSubHud", true);
    const bool needVirtualCam = virtualCameraEnabled() && i.prefBool("virtualCameraSubtitles", true);
    if (!needRecording && !needVirtualCam) {
        if (i.recordingHud) {
            QVariantMap inactive = state;
            inactive[QStringLiteral("active")] = false;
            i.recordingHud->setState(inactive);
            i.recordingHud->setRecordingMailbox({});
            i.recordingHud.reset();
        }
        if (i.engine.captureOverlays().gameSubHud.serial() != 0)
            i.engine.captureOverlays().gameSubHud.publish({});
        updateGameSubGpuPriorityCap();
        return;
    }
    const bool active = state.value(QStringLiteral("active")).toBool();
    if (!active) {
        if (i.recordingHud) i.recordingHud->setState(state);
        else if (i.engine.captureOverlays().gameSubHud.serial() != 0)
            i.engine.captureOverlays().gameSubHud.publish({});
        updateGameSubGpuPriorityCap();
        return;
    }
    const QUrl source = gameSubHudSource();
    if (!i.recordingHud) {
        i.recordingHud = std::make_unique<RecordingHudRenderer>(
            &i.engine.captureOverlays().gameSubHud, source, /*displayMode=*/false);
    } else {
        i.recordingHud->setSource(source);
    }
    i.recordingHud->setRecordingMailbox(i.activeRecordingHudMailbox);
    i.recordingHud->setState(state);
    updateGameSubGpuPriorityCap();
}

void QmlPlayerBridge::suspendGameSub() {
    if (gameSubEnabled()) gameSub_->setPlaybackActive(false, impl_->snapshot.sessionId);
}

void QmlPlayerBridge::drawSubtitleOverlay() {
    auto& i = *impl_;
    const auto& s = i.snapshot;
    // Subtitles are composited in-swapchain via D3D12 overlays; never create/show legacy layered HWND.
    if (i.subOverlay && IsWindow(i.subOverlay)) ShowWindow(i.subOverlay, SW_HIDE);
    if (!i.videoWindow || !IsWindow(i.videoWindow)) {
        if (i.engine.displayOverlays().subtitles.serial() != 0) {
            i.displaySubtitleRasterizer.clearCache();
            i.engine.displayOverlays().subtitles.publish({});
        }
        if (i.engine.captureOverlays().subtitles.serial() != 0) {
            i.captureSubtitleRasterizer.clearCache();
            i.engine.captureOverlays().subtitles.publish({});
        }
        return;
    }
    ensureGdiplus();
    int dispW = 0, dispH = 0;
    const uint64_t dispExtent = i.engine.displayOverlays().subtitles.extent.load(std::memory_order_relaxed);
    if (dispExtent != 0) {
        dispW = int(dispExtent >> 32);
        dispH = int(uint32_t(dispExtent));
    } else {
        RECT client{}; GetClientRect(i.videoWindow, &client);
        dispW = int(client.right);
        dispH = int(client.bottom);
    }
    const UINT dpi = std::max(96u, GetDpiForWindow(i.videoWindow));
    std::vector<SubtitleLine> draw;
    const bool show = i.prefBool("subtitleEnabled", true) && (s.running && !s.image && !s.capture) && !i.subTracks.empty();
    if (show) {
        auto append = [&](int index, bool secondary) {
            if (index < 0 || size_t(index) >= i.subTracks.size()) return;
            const auto& track = i.subTracks[size_t(index)];
            if (!track.usable()) return;
            // Positive offsetMs delays subtitles (cue shown at cue.begin + offsetMs/1000),
            // so query the unshifted cue timeline at position - offsetMs/1000.
            const double at = s.position - double(track.offsetMs) / 1000.0;
#ifdef VEYRA_HAS_LIBASS
            if (track.ass) {
                // ASS/SSA: libass draws the whole script (effects, karaoke,
                // container fonts). The parsed text only feeds diagnostics.
                SubtitleLine line;
                line.ass = track.ass; line.assTimeMs = at * 1000.0; line.secondary = secondary;
                line.text = engine::textAt(track, at);
                draw.push_back(std::move(line));
                return;
            }
#endif
            for (const auto* cue : engine::cuesAt(track, at, 3)) {
                SubtitleLine line;
                line.text = cue->text; line.bitmap = cue->bitmap;
                line.style = track.styles.empty() ? engine::SubtitleStyle{}
                           : track.styles[size_t(std::clamp(cue->style, 0, int(track.styles.size()) - 1))];
                if (cue->alignOverride) line.style.alignment = cue->alignOverride;
                line.alignOverride = cue->alignOverride;
                line.posX = cue->posX >= 0 ? cue->posX / std::max(1.0, track.scriptWidth) : -1.0;
                line.posY = cue->posY >= 0 ? cue->posY / std::max(1.0, track.scriptHeight) : -1.0;
                line.secondary = secondary;
                // Outline level 0..3: none / thin / normal / thick, over the track's own width.
                const int outline = i.prefInt("subtitleOutline", 2);
                if (outline == 0) line.style.outlineWidth = 0;
                else if (line.style.outlineWidth <= 0) line.style.outlineWidth = outline == 1 ? 1.0 : outline == 2 ? 2.0 : 3.5;
                else line.style.outlineWidth *= outline == 1 ? 0.6 : outline == 3 ? 1.6 : 1.0;
                draw.push_back(std::move(line));
            }
        };
        append(i.subSecondary, true);   // the painter stacks bottom-up
        append(i.subPrimary, false);
    }
    SubtitleView view;
    {
        // Working on a translation: a ring at the top for the capture translation until it has found text; a wave of dots on each text waiting for its
        // translation, in the capture translation and in the live overlay (in every area to read). Not while the translation is hidden (S).
        const bool captureWork = !gameSubEnabled() && liveTranslation_->captureWorking();
        auto boxes = captureWork ? liveTranslation_->captureWorkingBoxes() : std::vector<QRectF>{};
        const bool top = captureWork && boxes.empty();
        if (!gameSubEnabled() && !liveTranslation_->captionsHidden())
            for (const auto& b : liveTranslation_->overlayPendingBoxes()) boxes.push_back(b);
        if (top || !boxes.empty()) {
            // (about 14 steps a second for the ring; with dots on the texts, 10 a second: each picture of them is drawn over the whole canvas)
            view.captureSpinner = int((QDateTime::currentMSecsSinceEpoch() / (top ? 70 : 100)) % 12);
            view.captureSpinnerTop = top;
            for (const auto& b : boxes) {
                if (view.captureSpinnerBoxes.size() >= 48) break; // (never more than a screenful)
                view.captureSpinnerBoxes.push_back({b.left(), b.top(), b.right(), b.bottom()});
            }
        }
    }
    if (QRectF frame; liveTranslation_->regionFrame(frame))
        view.regionFrame = std::array<double, 4>{frame.left(), frame.top(), frame.right(), frame.bottom()};
    view.scale = double(i.prefInt("subtitleSize", 22)) / 22.0;
    const int font = i.prefInt("subtitleFont", 0);
    view.fontOverride = font > 0 ? std::wstring(kSubtitleFonts[std::clamp(font, 0, 5)]) : std::wstring{};
    view.outline = i.prefInt("subtitleOutline", 2) > 0;
    view.background = i.prefBool("subtitleBackground", false);
    view.bottomMargin = i.prefInt("subtitleMargin", 0) + i.subBottomInset;
    view.targetLines = i.prefInt("subtitleLines", 2);
    view.fitToLines = i.prefBool("subtitleFit", false);
    view.preview = i.engine.previewView();
    view.videoWidth = s.metrics.resolution.output.width;
    view.videoHeight = s.metrics.resolution.output.height;
    QString joined;
    for (const auto& line : draw) { if (line.text.empty()) continue; if (!joined.isEmpty()) joined += QStringLiteral(" | "); joined += QString::fromStdWString(line.text); }
    if (joined != i.subText) {
        i.subText = joined;
        if (!joined.isEmpty()) veyra::log::info("subtitle-overlay", "text=" + joined.toStdString());
        emit subtitleTextChanged();
    }
    // Live text is never copied into subtitle diagnostics or the export graph.
    const bool gameSub = gameSubEnabled();
    const bool playing = gameSubPlaybackAllowed(s.running, s.image, s.failed, i.openingSource,
        s.transport == engine::TransportState::Playing);
    const auto gameOriginal = gameSub && playing ? gameSub_->sourceText() : QString{};
    const auto gameTranslated = gameSub && playing ? gameSub_->translatedText() : QString{};
    LiveTranslation::DisplayCaption caption;
    const auto mode = static_cast<GameSubDisplayMode>(gameSubDisplayMode());
    switch (supplementalCaption(gameSub, playing, !gameOriginal.trimmed().isEmpty(), !gameTranslated.trimmed().isEmpty(), mode)) {
    case SupplementalCaption::LiveTranslation: caption = liveTranslation_->displayCaption(); break;
    case SupplementalCaption::GameSubOriginal: caption.translated = gameOriginal; break;
    case SupplementalCaption::GameSubTranslated: caption.translated = gameTranslated; break;
    case SupplementalCaption::GameSubBilingual: caption.original = gameOriginal; caption.translated = gameTranslated; break;
    case SupplementalCaption::None: break;
    }
    const auto& [original, translated, draft] = caption;
    const int liveSize = i.prefInt("liveSubtitleSize", 0);
    const double liveScale = liveSize > 0 ? double(std::clamp(liveSize, 16, 56)) / 22.0 : view.scale;
    const auto liveColor = QColor::fromString(i.prefString("liveSubtitleColor"));
    const uint32_t liveRgb = liveColor.isValid() ? liveColor.rgb() & 0x00ffffffu : 0x00ffffffu;
    const int liveShadow = i.prefInt("liveSubtitleShadow", -1);
    // Overlay on source: the translation can be black or white by the brightness of its source letters (liveSubtitleSourceColor); the border can be black, white or whichever of the two
    // contrasts with the letters (dark letters get a white border, light letters a black one).
    const bool liveSourceColor = i.prefBool("liveSubtitleSourceColor", true);
    // -1 (and never chosen): the usual one of the way of showing. Overlay on source: no shadow, a 1 px border of colour Auto.
    // The caption (Auto, Custom position): the view's shadow and border, black.
    const int liveOutlineColor = std::clamp(i.prefInt("liveSubtitleOutlineColor", -1), -1, 2);
    const auto outlineFor = [&](uint32_t fillRgb, int usual) -> std::optional<uint32_t> {
        const int choice = liveOutlineColor < 0 ? usual : liveOutlineColor;
        if (choice == 0) return std::nullopt; // black, as before
        if (choice == 1) return 0xFFFFFFu;
        return autoOutline(fillRgb);
    };
    const int liveOutline = i.prefInt("liveSubtitleOutline", -1); // -1: the usual one (above); 0..8: an opaque black one of this thickness
    const int liveLines = i.prefInt("liveSubtitleLines", 0);
    // Overlay on source: each translation is drawn over the box its source text was read from
    // (the rasterizer maps it with the current view, so fullscreen, zoom, pan and rotation keep it in place).
    if (!gameSub && liveTranslation_->overlayActive()) {
        view.overlayBackground = std::clamp(i.prefInt("liveOverlayBackground", 3), 0, 3); // smudge
        view.overlayOpacity = std::clamp(i.prefInt("liveOverlayBackgroundOpacity", 85), 0, 100);
        view.overlayFontMode = std::clamp(i.prefInt("liveOverlayFontMode", 1), 0, 1); // match the source text
        view.overlayBlurStrength = std::clamp(i.prefInt("liveOverlayBlurStrength", 50), 10, 100);
        // The compositor says when it cannot blur (no shader, a target it cannot copy from): a dark box takes its place.
        view.overlayBlurAvailable = !i.engine.displayOverlays().subtitles.blurUnavailable.load(std::memory_order_relaxed);
        for (const auto& c : liveTranslation_->overlayCaptions()) {
            SubtitleLine line;
            line.text = c.translated.toStdWString();
            line.liveCaption = true;
            line.style.alignment = 2;
            const uint32_t fill = liveSourceColor ? sourceLetterRgb(c.hasColor, c.rgb, liveRgb) : liveRgb; // black or white only
            line.style.primary = (0xffu << 24) | fill;
            line.scaleOverride = liveScale;
            line.shadowOffset = liveShadow >= 0 ? std::min(liveShadow, 8) : 0;
            line.outlineThickness = liveOutline >= 0 ? std::min(liveOutline, 8) : 1;
            line.outlineRgb = outlineFor(fill, 2);
            line.maximumLines = 0; // the translation covers its whole source: no line limit here
            line.anchor = SubtitleAnchor{c.box.left(), c.box.top(), c.box.right(), c.box.bottom(), c.lines, c.lineHeight};
            draw.push_back(std::move(line));
        }
        if (qEnvironmentVariableIsSet("VEYRA_SCREEN_TEXT_DEBUG")) {
            // Diagnostics only (opt-in): what is drawn where, logged when it changes.
            static std::string lastLogged;
            const auto& pv = view.preview;
            std::string text = std::format("canvas={}x{} video={}x{} view=mode{} zoom{:.3f} c{:.3f},{:.3f} rot{} q{} font{} bg{}",
                dispW, dispH, view.videoWidth, view.videoHeight, pv.mode, pv.zoom, pv.centerX, pv.centerY, pv.rotationDegrees, pv.quarterTurns(),
                view.overlayFontMode, view.overlayBackground);
            for (const auto& c : liveTranslation_->overlayCaptions())
                text += std::format(" [id{} {:.3f},{:.3f},{:.3f},{:.3f} lh{:.4f} \"{}\"]", c.id, c.box.left(), c.box.top(), c.box.right(), c.box.bottom(),
                                    c.lineHeight, c.original.left(24).toStdString());
            if (text != lastLogged) { lastLogged = text; veyra::log::info("overlay-debug", text); }
        }
    }
    // The capture translation (the C key): drawn beside the live one with an appearance of its own that does not follow the live settings:
    // Smudge background at 100% blur, a 1 px shadow, no outline (colour Auto), the Font size as it is, black or white letters by the source's
    // brightness. The hold time is the one of the live overlay.
    if (!gameSub && liveTranslation_->captureActive()) {
        view.overlayBlurAvailable = !i.engine.displayOverlays().subtitles.blurUnavailable.load(std::memory_order_relaxed);
        view.overlayOpacity = std::clamp(i.prefInt("liveOverlayBackgroundOpacity", 85), 0, 100);
        for (const auto& c : liveTranslation_->captureCaptions()) {
            SubtitleLine line;
            line.text = c.translated.toStdWString();
            line.liveCaption = true;
            line.snapshot = true;
            line.overlayBackground = CaptureTranslationStyle::background;
            line.overlayBlurStrength = CaptureTranslationStyle::blurStrength;
            line.overlayFontMode = CaptureTranslationStyle::fontMode;
            line.style.alignment = 2;
            const uint32_t fill = sourceLetterRgb(c.hasColor, c.rgb, 0x00ffffffu); // black or white only
            line.style.primary = (0xffu << 24) | fill;
            line.scaleOverride = liveScale;
            line.shadowOffset = CaptureTranslationStyle::shadowOffset;
            line.outlineThickness = CaptureTranslationStyle::outline;
            line.outlineRgb = autoOutline(fill);
            line.maximumLines = 0;
            line.anchor = SubtitleAnchor{c.box.left(), c.box.top(), c.box.right(), c.box.bottom(), c.lines, c.lineHeight};
            draw.push_back(std::move(line));
        }
    }
    // GameSub captions are drawn by the offscreen Qt Quick HUD renderer;
    // keep embedded/ASS/bitmap tracks here, and append live translation only when GameSub is off.
    if (!gameSub && (!original.isEmpty() || !translated.isEmpty() || !draft.isEmpty())) {
        if (i.prefInt("liveSubtitlePosition", 0) == 1) {
            view.liveX = std::clamp(i.prefInt("liveSubtitleX", 50), 0, 100) / 100.0;
            view.liveY = std::clamp(i.prefInt("liveSubtitleY", 20), 0, 100) / 100.0;
        }
        const int alignment = draw.empty() ? 2 : 8;
        const auto beginLive = draw.size();
        const auto appendLive = [&](const QString& text, double scale, uint32_t alpha, int lines, bool italic = false) {
            SubtitleLine line;
            line.text = text.toStdWString();
            line.liveCaption = true;
            line.style.alignment = alignment;
            line.style.italic = italic;
            line.style.primary = (alpha << 24) | liveRgb;
            line.scaleOverride = liveScale * scale;
            if (liveShadow >= 0) line.shadowOffset = std::min(liveShadow, 8);
            if (liveOutline >= 0) line.outlineThickness = std::min(liveOutline, 8);
            line.outlineRgb = outlineFor(liveRgb, 0);
            line.maximumLines = lines;
            draw.push_back(std::move(line));
        };
        if (liveTranslation_->showOriginal() && !original.isEmpty() && original != translated)
            appendLive(original, 0.8, 0xb3, 1);
        if (!translated.isEmpty())
            appendLive(translated, 1.0, 0xff, std::clamp(liveLines > 0 ? liveLines : view.targetLines, 1, 3));
        if (view.liveX < 0 && alignment == 8 && draw.size() - beginLive == 2)
            std::swap(draw[beginLive], draw[beginLive + 1]);
        if (!draft.isEmpty()) appendLive(draft, 0.75, 0x99, 1, true);
    }

    // Publish display-space tight-cropped BGRA8 overlay to the swapchain compositor.
    {
        std::shared_ptr<const engine::GpuOverlayImage> img;
        bool unchanged = true;
        // Held S: the translated captions are not drawn on the picture (the recording and the virtual camera still get them)
        if (liveTranslation_->captionsHidden()) {
            std::vector<SubtitleLine> shown;
            for (const auto& line : draw) if (!line.liveCaption || line.snapshot) shown.push_back(line);
            i.displaySubtitleRasterizer.rasterize(dispW, dispH, dpi, shown, view, img, unchanged);
        } else {
            i.displaySubtitleRasterizer.rasterize(dispW, dispH, dpi, draw, view, img, unchanged);
        }
        if (!unchanged) i.engine.displayOverlays().subtitles.publish(std::move(img));
    }

    // Keep offscreen HUD renderers aligned with live swapchain / virtual-camera extents.
    if (i.displayHud) i.displayHud->syncOverlayExtent();

    // Publish clean video-space classic subtitles & live translation for Recording, Instant Replay, and VirtualCamera.
    const bool captureOverlaysNeeded = ((recording() || replayEnabled()) && i.prefBool("recordGameSubHud", true))
        || (virtualCameraEnabled() && i.prefBool("virtualCameraSubtitles", true));
    if (captureOverlaysNeeded) {
        if (i.recordingHud) i.recordingHud->syncOverlayExtent();
        const uint64_t capExtent = i.engine.captureOverlays().subtitles.extent.load(std::memory_order_relaxed);
        if (capExtent != 0 && !draw.empty()) {
            const int capW = int(capExtent >> 32);
            const int capH = int(uint32_t(capExtent));
            SubtitleView capView = view;
            capView.bottomMargin = i.prefInt("subtitleMargin", 0);
            capView.preview = engine::PreviewView{};
            capView.captureSpinnerBoxes.clear();
            capView.captureSpinnerTop = false;
            capView.captureSpinner = -1; // the ring is for the person pressing the key, not for a recording
            capView.regionFrame.reset(); // the outline of the read area is for the person setting it up, never in a recording
            capView.overlayBlurAvailable = false; // recordings and the virtual camera get a box, not the on-screen blur
            std::shared_ptr<const engine::GpuOverlayImage> capImg;
            bool capUnchanged = true;
            i.captureSubtitleRasterizer.rasterize(capW, capH, 96u, draw, capView, capImg, capUnchanged);
            if (!capUnchanged) i.engine.captureOverlays().subtitles.publish(std::move(capImg));
        } else if (i.engine.captureOverlays().subtitles.serial() != 0) {
            i.captureSubtitleRasterizer.clearCache();
            i.engine.captureOverlays().subtitles.publish({});
        }
    } else if (i.engine.captureOverlays().subtitles.serial() != 0) {
        i.captureSubtitleRasterizer.clearCache();
        i.engine.captureOverlays().subtitles.publish({});
    }
}
QVariantList QmlPlayerBridge::subtitleTracks() const {
    QVariantList out;
    for (size_t k = 0; k < impl_->subTracks.size(); ++k) {
        const auto& t = impl_->subTracks[k];
        QString label = QString::fromStdWString(t.name);
        if (label.isEmpty()) label = QString::fromStdWString(t.language);
        if (label.isEmpty()) label = tr("字幕 %1").arg(k + 1);
        QString note = t.embedded ? tr("内嵌") : tr("外挂");
        if (!t.codec.empty()) note += QStringLiteral(" · ") + QString::fromStdWString(t.codec).toUpper();
        if (!t.note.empty()) note += QStringLiteral(" · ") + uiText(t.note);
        else if(!t.usable()) note += QStringLiteral(" · ") + tr("未解码出可显示的字幕");
        out << QVariantMap{{"index", int(k)}, {"label", label}, {"note", note}, {"usable", t.usable()},
                           {"embedded", t.embedded}, {"cues", int(t.cues.size())}, {"offsetMs", t.offsetMs}};
    }
    return out;
}
int QmlPlayerBridge::subtitlePrimary() const { return impl_->subPrimary; }
void QmlPlayerBridge::setSubtitlePrimary(int index) {
    if (index < -1 || index >= int(impl_->subTracks.size())) return;
    if (index >= 0 && !impl_->subTracks[size_t(index)].usable()) { emit notice(tr("该字幕轨没有可显示的内容"), true); return; }
    impl_->subPrimaryChosen = true;
    if (impl_->subPrimary == index) return;
    impl_->subPrimary = index;
    if (impl_->subSecondary == index) impl_->subSecondary = -1;
    veyra::log::info("subtitle", std::format("primary={} secondary={}", impl_->subPrimary, impl_->subSecondary));
    emit subtitlesChanged();
}
int QmlPlayerBridge::subtitleSecondary() const { return impl_->subSecondary; }
void QmlPlayerBridge::setSubtitleSecondary(int index) {
    if (index < -1 || index >= int(impl_->subTracks.size())) return;
    if (index >= 0 && (!impl_->subTracks[size_t(index)].usable() || index == impl_->subPrimary)) return;
    impl_->subSecondaryChosen = true;
    if (impl_->subSecondary == index) return;
    impl_->subSecondary = index;
    veyra::log::info("subtitle", std::format("primary={} secondary={}", impl_->subPrimary, impl_->subSecondary));
    emit subtitlesChanged();
}
int QmlPlayerBridge::subtitleOffsetMs() const {
    const int p = impl_->subPrimary;
    return p >= 0 && size_t(p) < impl_->subTracks.size() ? impl_->subTracks[size_t(p)].offsetMs : 0;
}
void QmlPlayerBridge::setSubtitleOffsetMs(int ms) {
    const int p = impl_->subPrimary;
    if (p < 0 || size_t(p) >= impl_->subTracks.size()) return;
    auto& track = impl_->subTracks[size_t(p)];
    ms = std::clamp(ms, -30000, 30000);
    if (track.offsetMs == ms) return;
    track.offsetMs = ms;
    impl_->subStatus = tr("字幕延时 %1 ms").arg(ms);
    veyra::log::info("subtitle", std::format("offset track={} offsetMs={}", p, ms));
    emit subtitlesChanged();
}
QString QmlPlayerBridge::subtitleStatus() const { return impl_->subStatus; }
bool QmlPlayerBridge::subtitleAligning() const { return impl_->subAligning.load(); }
QString QmlPlayerBridge::subtitleText() const { return impl_->subText; }
int QmlPlayerBridge::subtitleBottomInset() const { return impl_->subBottomInset; }
void QmlPlayerBridge::setSubtitleBottomInset(int value) {
    value = std::clamp(value, 0, 400);
    if (impl_->subBottomInset == value) return;
    impl_->subBottomInset = value;
    emit subtitlesChanged();
}
void QmlPlayerBridge::loadSubtitleDialog() {
    const QString start = impl_->subMedia.empty() ? QString() : QFileInfo(QString::fromStdWString(impl_->subMedia)).absolutePath();
    const QString path = QFileDialog::getOpenFileName(nullptr, tr("加载外部字幕"), start,
        tr("字幕文件 (*.srt *.ass *.ssa *.vtt *.sup *.pgs *.idx *.sub *.smi *.sami *.sbv *.mpl *.stl *.txt);;所有文件 (*.*)"));
    if (!path.isEmpty()) loadSubtitleFile(path);
}
bool QmlPlayerBridge::loadSubtitleFile(const QString& path) {
    if(!QFileInfo(path).isFile()){
        emit notice(tr("字幕文件不存在或无法读取"),true);
        return false;
    }
    if(!impl_->subFileLoader)impl_->subFileLoader=std::make_unique<engine::SubtitleLoader>();
    impl_->subFilePath=wideOf(path);
    impl_->subFileGeneration=impl_->subFileLoader->requestFile(impl_->subFilePath);
    impl_->subStatus=tr("正在加载外部字幕：%1").arg(QFileInfo(path).fileName());
    emit subtitlesChanged();
    return true;
}
void QmlPlayerBridge::nudgeSubtitle(int deltaMs) {
    if (impl_->subPrimary < 0) { emit notice(tr("没有正在显示的字幕"), true); return; }
    setSubtitleOffsetMs(subtitleOffsetMs() + deltaMs);
    emit notice(impl_->subStatus, false);
}
void QmlPlayerBridge::cycleSubtitle(bool secondary) {
    auto& i = *impl_;
    if (i.subTracks.empty()) { emit notice(tr("当前片源没有字幕"), true); return; }
    int slot = secondary ? i.subSecondary : i.subPrimary;
    for (size_t n = 0; n <= i.subTracks.size(); ++n) {   // -1 -> 0 -> ... -> -1, skipping unusable
        slot = slot + 1 >= int(i.subTracks.size()) ? -1 : slot + 1;
        if (slot < 0 || (i.subTracks[size_t(slot)].usable() && !(secondary && slot == i.subPrimary))) break;
    }
    if (secondary) setSubtitleSecondary(slot); else setSubtitlePrimary(slot);
    const int now = secondary ? i.subSecondary : i.subPrimary;
    emit notice(now < 0 ? (secondary ? tr("副字幕已关闭") : tr("主字幕已关闭"))
                        : (secondary ? tr("副字幕：%1") : tr("主字幕：%1")).arg(subtitleTracks()[now].toMap().value("label").toString()), false);
}
void QmlPlayerBridge::toggleSubtitles() {
    const bool on = !impl_->prefBool("subtitleEnabled", true);
    setPreference(QStringLiteral("subtitleEnabled"), on);
    emit notice(on ? tr("字幕：开") : tr("字幕：关"), false);
}
void QmlPlayerBridge::autoAlignSubtitle() {
    auto& i = *impl_;
    if (i.subAligning.load()) { emit notice(tr("已有一个自动对齐在进行"), true); return; }
    if (i.subMedia.empty() || i.subPrimary < 0 || !i.subTracks[size_t(i.subPrimary)].usable()) {
        emit notice(tr("没有可用的主字幕，无法自动对齐"), true); return;
    }
    const std::wstring media = i.subMedia;
    const auto track = i.subTracks[size_t(i.subPrimary)];
    i.subAlignGeneration = i.subGeneration; i.subAlignTrack = i.subPrimary;
    i.subAligning = true; i.subAlignReady = false;
    i.subStatus = tr("正在自动对齐：分析音轨（最多前 30 分钟）…");
    emit subtitlesChanged();
    i.subAlignWorker = std::jthread([&i, media, track](std::stop_token stop) {
        const auto result = engine::alignSubtitleToAudio(media, track, 30, stop);
        if (stop.stop_requested()) { i.subAligning = false; return; }
        { std::lock_guard lock(i.subAlignMutex); i.subAlignDetail = result.detail; }
        i.subAlignOffset = result.ok ? result.offsetMs : 0;
        i.subAlignReady = result.ok;
        i.subAligning = false;
    });
}

void QmlPlayerBridge::attachVideoWindow(qulonglong nativeHandle) {
    impl_->videoWindow = reinterpret_cast<HWND>(nativeHandle);
}

void QmlPlayerBridge::setPreOpenHook(std::function<void()> hook) {
    impl_->preOpen = std::move(hook);
}

QString QmlPlayerBridge::appName() const { return QStringLiteral("Veyra"); }
QString QmlPlayerBridge::version() const { return QStringLiteral(VEYRA_DISPLAY_VERSION); }

// --- audio sync (1.4.4 声音补偿, #12) ------------------------------------------
int QmlPlayerBridge::audioSyncMode() const { return int(settings().audioSync); }
void QmlPlayerBridge::setAudioSyncMode(int value) {
    if (value < 0 || value > 2) return;
    auto s = settings();
    if (int(s.audioSync) == value) return;
    s.audioSync = static_cast<engine::AudioSyncMode>(value);
    if (!impl_->commit(std::move(s))) return;
    impl_->prefs[QStringLiteral("audioSync")] = value;
    if (!impl_->savePrefs()) veyra::log::warn("ui-prefs", "sound sync mode not saved");
    emit settingsChanged();
}
bool QmlPlayerBridge::audioSyncLive() const {
    const auto& s = impl_->snapshot;
    return s.running && (s.capture || s.remotePlay);
}
double QmlPlayerBridge::audioCompensationMs() const {
    return audioSyncLive() ? impl_->snapshot.captureAudio.compensationMs : 0.0;
}


} // namespace veyra::ui
