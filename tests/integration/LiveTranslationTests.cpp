#include <winsock2.h>
#include "../../src/ui/LiveTranslation.h"
#include "../../src/ui/AsrProtocol.h"
#include "../../src/ui/AsrWorker.h"
#include <algorithm>
#include <cmath>
#include <cstring>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRectF>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>
#include <QThread>
#include <QTimer>
#include <chrono>
#include <cstdio>

using veyra::ui::LiveTranslation;
using veyra::ui::OcrLanguagePack;

namespace {
int failures = 0;
void check(bool passed, const char* name) {
    std::printf("%s %s\n", passed ? "PASS" : "FAIL", name);
    if (!passed) ++failures;
}

void ocrLanguagePack() {
    check(OcrLanguagePack::capability("ja") == "Language.OCR~~~ja-JP~0.0.1.0", "ocr pack: Japanese");
    check(OcrLanguagePack::capability("th").isEmpty() && OcrLanguagePack::capability("\" & calc").isEmpty(), "ocr pack: only languages Windows has one for");
    check(OcrLanguagePack::outcome(0, true) == OcrLanguagePack::Idle && OcrLanguagePack::outcome(3010, false) == OcrLanguagePack::RestartNeeded &&
          OcrLanguagePack::outcome(0x800f081f, false) == OcrLanguagePack::Failed, "ocr pack: what the installer's exit code means");
    OcrLanguagePack pack;
    pack.setLanguage("th");
    pack.refresh();
    check(!pack.installable() && pack.command().isEmpty(), "ocr pack: nothing to install for Thai");
    pack.setLanguage("ja");
    check(pack.installable() && pack.command().contains("Language.OCR~~~ja-JP") && pack.state() == OcrLanguagePack::Idle, "ocr pack: the command to run by hand");
}

// LiveTranslation launches its own executable for the OS reader. In this test
// only, that entry point supplies a reproducible caption over the same pipe.
int fixtureReader() {
    const auto mode = qgetenv("VEYRA_TEST_CAPTION_SCENARIO");
    for (int i = 0; i < 44; ++i) {
        if (mode == "zh") {
            std::puts(R"({"ready":true,"text":"請選擇簡體中文。"})");
        } else if (mode == "burst" && i >= 7) {
            std::puts(R"({"ready":true,"text":"The bridge is closed. Take the next exit. Drop this queued request. Use the middle road. This is the latest complete sentence. Please wait a little longer."})");
        } else {
            std::puts(R"({"ready":true,"text":"The bridge is closed. Take the next exit."})");
        }
        std::fflush(stdout);
        QThread::msleep(250);
    }
    return 0;
}


void sentenceChecks() {
    using veyra::ui::LiveSentences;
    LiveSentences sentences;
    auto output = sentences.appendFinal(QStringLiteral("Dr. Miller measured 3.14 meters. Move now!"), QStringLiteral("en"), 2000000, 100);
    check(output.size() == 2 && output[0].text == QStringLiteral("Dr. Miller measured 3.14 meters.")
          && output[1].text == QStringLiteral("Move now!"), "sentence boundaries preserve abbreviations and decimals");
    output = sentences.appendFinal(QStringLiteral("So am I. The office is in the U.S. We work with the U.S. Army."), "en", 2100000, 110);
    check(output.size() == 3 && output[0].text == QStringLiteral("So am I.") &&
          output[1].text == QStringLiteral("The office is in the U.S.") &&
          output[2].text == QStringLiteral("We work with the U.S. Army."),
          "terminal pronoun and acronym split without breaking proper names");
    output = sentences.appendFinal(QStringLiteral("Ask Dr. I. Brown to wait."), "en", 2200000, 120);
    check(output.size() == 1 && output[0].text == QStringLiteral("Ask Dr. I. Brown to wait."),
          "a personal initial stays with the name");
    const auto unpunctuated = sentences.appendFinal(QStringLiteral("Get down"), QStringLiteral("en"), 3000000, 200);
    const auto nextSpoken = sentences.appendFinal(QStringLiteral("Cover me"), QStringLiteral("en"), 3480000, 680);
    check(unpunctuated.size() == 1 && unpunctuated.front().text == QStringLiteral("Get down") &&
          nextSpoken.size() == 1 && nextSpoken.front().text == QStringLiteral("Cover me") && sentences.flush(1280).empty(),
          "rapid unpunctuated acoustic finals are submitted immediately and independently");
    sentences.reset();
    const QString first = QStringLiteral("A very long sentence in the live subtitle window. ");
    const QString prefix = first.repeated(8);
    output = sentences.updateSnapshot(prefix + QStringLiteral("The road is clover"), QStringLiteral("en"), 4000000, 1000);
    check(output.size() == 8, "Windows snapshot captures stable sentences beyond 300 characters");
    output = sentences.updateSnapshot(prefix + QStringLiteral("The road is closed."), QStringLiteral("en"), 4250000, 1250);
    check(output.empty() && sentences.flush(1849).empty(), "Windows leaves the revised tail pending");
    output = sentences.flush(1850);
    check(output.size() == 1 && output[0].text == QStringLiteral("The road is closed."), "revised tail finalizes once");
    output = sentences.updateSnapshot(first.repeated(4) + QStringLiteral("The road is closed. Use the exit."),
        QStringLiteral("en"), 5000000, 1900);
    const bool noRepeat = output.empty();
    output = sentences.flush(2500);
    check(noRepeat && output.size() == 1 && output[0].text == QStringLiteral("Use the exit."),
          "rolling window drop keeps committed sentence offsets");
    sentences.reset(QStringLiteral("Old sentence."));
    output = sentences.updateSnapshot(QStringLiteral("Old sentence. New sentence."), "en", 6000000, 2700);
    check(output.empty() && sentences.flush(3300).size() == 1,
          "seek baseline skips text retained by Windows");

    const auto packet = veyra::ui::asr::frame(veyra::ui::asr::FrameType::Audio, 41, 1234000, QByteArrayView("xyz", 3));
    veyra::ui::asr::FrameHeader header;
    std::memcpy(&header, packet.constData(), sizeof(header));
    check(header.magic == veyra::ui::asr::frameMagic && header.bytes == 3 && header.epoch == 41 &&
          header.playoutUs == 1234000 && packet.size() == 35, "worker audio protocol metadata round trips");
}


void speechHypothesisChecks() {
    using veyra::ui::LiveSpeechText;
    LiveSpeechText speech;
    auto result = speech.update(1, 1000000, 2000000, QStringLiteral("The bridge is closed."), false);
    check(result.committed.isEmpty() && result.draft == QStringLiteral("The bridge is closed."),
          "first interim hypothesis stays on the draft line");
    result = speech.update(1, 1000000, 3000000, QStringLiteral("The bridge is closed. Take the next"), false);
    check(result.committed == QStringLiteral("The bridge is closed.") && result.draft == QStringLiteral("Take the next"),
          "confirmed punctuation submits the first sentence before the final result");
    result = speech.update(1, 1000000, 3750000, QStringLiteral("The bridges are closed. Take the next exit."), true);
    check(result.committed == QStringLiteral("Take the next exit.") && result.draft.isEmpty(),
          "a final revision does not resend the early translation and replaces the draft");
    result = speech.update(2, 3450000, 6000000, QStringLiteral("next exit, then keep left."), true);
    check(result.committed == QStringLiteral("then keep left."), "audio replay at a cut drops matched duplicate words");
    result = speech.update(3, 6100000, 7000000, QStringLiteral("Keep left."), true);
    check(result.committed == QStringLiteral("Keep left."), "a repeat spoken outside the overlap is retained");

    speech.reset();
    speech.update(1, 1000000, 2000000, QStringLiteral("沿着这条路走到出口"), true);
    result = speech.update(2, 1800000, 3000000, QStringLiteral("到出口，然后左转。"), true);
    check(result.committed == QStringLiteral("然后左转。"), "overlap can align text without spaces");

    speech.reset();
    speech.update(1, 1000000, 2000000, QStringLiteral("Hold."), false);
    result = speech.update(1, 1000000, 3000000, QStringLiteral("Hold on. Try that door."), false);
    check(result.committed.isEmpty(), "interim punctuation that changes is not published");
    speech.reset();
    result = speech.update(2, 5000000, 6500000, QStringLiteral("Try that door."), true);
    check(result.committed == QStringLiteral("Try that door."), "stream reset clears interim history");

    veyra::ui::LiveSentences sentences;
    const auto timed = sentences.appendFinal(QStringLiteral("Go now. Wait here."), QStringLiteral("en"), 4500000, 100,
        {{6, 2300000}, {17, 3550000}});
    check(timed.size() == 2 && timed[0].wordEndUs == 2300000 && timed[1].wordEndUs == 3550000,
          "sentence end time follows its own final token within a recognition result");
}

void fallbackDownloadChecks(const QString& root, bool domestic, int model) {
    using namespace veyra::ui;
    QTcpServer unavailable;
    if (!unavailable.listen(QHostAddress::LocalHost)) { check(false, "test fallback endpoint listens"); return; }
    QObject::connect(&unavailable, &QTcpServer::newConnection, &unavailable, [&] {
        auto* socket = unavailable.nextPendingConnection();
        QObject::connect(socket, &QTcpSocket::readyRead, socket, [socket] {
            socket->readAll();
            socket->write("HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
            socket->disconnectFromHost();
        });
        QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
    });
    const QByteArray rejected = "http://127.0.0.1:" + QByteArray::number(unavailable.serverPort()) + "/asset";
    const auto selected = asr::assets(model);
    std::vector<ModelAsset> manifest(selected.begin(), selected.end());
    for (auto& asset : manifest) {
        asset.url = rejected.constData();
        if (domestic) asset.fallbacks = asset.fallbacks.last(1);
    }
    const auto destination = asr::root(root);
    ModelAssets loader(destination, manifest);
    QStringList origins;
    QObject::connect(&loader, &ModelAssets::changed, &loader, [&] {
        if (!loader.downloading()) return;
        const auto status = loader.status();
        if (!origins.contains(status)) origins << status;
    });
    loader.download();
    const bool finished = QTest::qWaitFor([&] { return !loader.downloading(); }, std::chrono::seconds(238));
    check(finished && loader.installed() && asr::verify(destination, model, true),
          "failed primary falls back and installs only SHA-verified pinned assets");
    const auto labels = origins.join(QStringLiteral(" | "));
    const auto weightHost = domestic ? QStringLiteral("hf-mirror.com") : QStringLiteral("gh-proxy.com");
    const auto weightRoute = QString::fromLatin1(selected.back().destination) + QStringLiteral(" · ") + weightHost;
    check(labels.contains(QStringLiteral("gh-proxy.com")) &&
          labels.contains(domestic ? QStringLiteral("cdn.jsdelivr.net") : QStringLiteral("raw.githubusercontent.com")) &&
          labels.contains(weightRoute),
          "worker exposes active download hosts for runtime, VAD and weights");
    std::printf("model fallback origins %s | status %s\n", qPrintable(labels), qPrintable(loader.status()));
}

void recognitionDownloadChecks(const QString& root, bool whisper) {
    LiveTranslation asr(root);
    check(asr.recognitionSource() == LiveTranslation::VeyraAudio && !asr.enabled(), "Veyra audio is the default source and remains opt-in");
    if (whisper) asr.setRecognitionModel(1);
    if (asr.recognitionInstalled()) { check(true, "pinned recognition model already installed"); return; }
    asr.downloadRecognitionModel();
    check(asr.recognitionDownloading(), "on-demand recognition download starts");
    const int selected = asr.recognitionModel();
    asr.setRecognitionModel(selected ? 0 : 1);
    check(asr.recognitionModel() == selected, "active download keeps the model selection unchanged");
    asr.cancelRecognitionDownload();
    check(!asr.recognitionDownloading() && !asr.recognitionInstalled(), "cancel discards partial recognition download");
    asr.downloadRecognitionModel();
    const bool finished = QTest::qWaitFor([&] { return !asr.recognitionDownloading(); }, std::chrono::seconds(235));
    check(finished && asr.recognitionInstalled(), "download verifies and installs pinned recognition runtime and model");
    std::printf("Download state %s\n", qPrintable(asr.recognitionStatus()));
}

void pinnedArchiveChecks(const QString& root, const QUrl& fixtureBase, int model) {
    using namespace veyra::ui;
    if (fixtureBase.scheme() != QStringLiteral("http") || !QHostAddress(fixtureBase.host()).isLoopback()) {
        check(false, "pinned archive fixture uses a loopback HTTP server");
        return;
    }
    const auto pinned = asr::assets(model);
    std::vector<ModelAsset> manifest(pinned.begin(), pinned.end());
    std::vector<QByteArray> urls;
    urls.reserve(manifest.size());
    for (auto& asset : manifest) {
        const QUrl upstream(QString::fromLatin1(asset.url));
        urls.push_back(fixtureBase.resolved(QUrl(upstream.fileName())).toEncoded());
        asset.url = urls.back().constData();
        asset.fallbacks = {};
    }
    const QString destination = asr::root(root);
    ModelAssets loader(destination, manifest);
    check(!loader.installed(), "pinned archive fixture has no current runtime");
    const bool legacyInstalled = asr::verify(destination, model, false);
    {
        LiveTranslation beforeUpgrade(root);
        beforeUpgrade.setRecognitionModel(model);
        check(beforeUpgrade.recognitionInstalled() == legacyInstalled &&
                  beforeUpgrade.recognitionRuntimeUpdateAvailable() == legacyInstalled,
              "a complete legacy bundle stays usable and offers the runtime upgrade");
    }
    loader.download();
    check(QTest::qWaitFor([&] { return !loader.downloading(); }, std::chrono::seconds(220)) &&
          loader.installed() && asr::verify(destination, model, true),
          "actual archive and every installed member match the pinned ASR manifest");
    LiveTranslation afterUpgrade(root);
    afterUpgrade.setRecognitionModel(model);
    check(afterUpgrade.recognitionInstalled() && !afterUpgrade.recognitionRuntimeUpdateAvailable(),
          "the new installation is ready without another runtime upgrade");
    std::printf("Pinned archive state %s\n", qPrintable(loader.status()));
}

void audioTapChecks() {
    using namespace veyra::ui::asr;
    AudioTap::Block block;
    auto tap = std::make_shared<AudioTap>();
    const int stream = 0;
    const int secondary = 1;
    std::array<float, 480 * 6> input{};
    auto format = veyra::sink::AudioFormat{6, SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT | SPEAKER_FRONT_CENTER |
        SPEAKER_LOW_FREQUENCY | SPEAKER_BACK_LEFT | SPEAKER_BACK_RIGHT};
    for (size_t frame = 0; frame < 480; ++frame) input[frame * 6 + 2] = 1.0f;
    tap->renderedPcm(input.data(), 480, format, 1000000, &stream);
    tap->renderedPcm(input.data(), 480, format, 1000000, &secondary);
    check(tap->pop(block) && block.frames == 480 && block.renderer == &stream
          && block.playoutUs == 1000000, "primary audio is copied with its playout timestamp");
    Resampler resampler;
    std::vector<float> output;
    check(resampler.convert(block, output) && output.size() >= 140 && output.size() <= 160 &&
          std::abs(output.at(output.size()/2) - 0.625f) < 0.01f,
          "48 kHz multichannel PCM resamples to 16 kHz with the centre weighted");
    check(!tap->pop(block), "simultaneous secondary renderer ignored");
    tap->renderedPcm(input.data(), 480, format, 1500000, &secondary);
    check(tap->pop(block) && block.renderer == &secondary, "new renderer recognized after a gap");
    for (int i = 0; i < 140; ++i) tap->renderedPcm(input.data(), 480, format, 2000000 + i * 10000, &secondary);
    check(tap->takeDrops() == 12, "audio tap queue is bounded under backpressure");
}


void stressChecks(const QString& root, const QString& file, int seconds, int extraMs) {
    using namespace veyra;
    QFile pcmFile(file);
    if (!pcmFile.open(QIODevice::ReadOnly)) { check(false, "stress PCM opens"); return; }
    const auto data = pcmFile.readAll();
    constexpr int frames = 480; // 10 ms at the real renderer input rate.
    if (data.isEmpty() || data.size() % (frames * sizeof(float))) {
        check(false, "stress PCM has complete float blocks");
        return;
    }
    std::vector<float> samples(size_t(data.size()) / sizeof(float));
    std::memcpy(samples.data(), data.constData(), size_t(data.size()));
    qputenv("VEYRA_TEST_ASR_DECODE_DELAY_MS", QByteArray::number(extraMs));
    ui::LiveAsr asr(root);
    asr.configure(ui::asr::Whisper, QStringLiteral("en"), 4);
    if (!asr.installed()) { check(false, "Whisper stress model installed"); return; }
    std::vector<qint64> arrivals;
    qint64 highestAge = 0;
    QElapsedTimer realtime;
    QObject::connect(&asr, &ui::LiveAsr::finalText, &asr, [&](const QString&, const QString&, qint64 endUs) {
        const auto age = (sink::recordingClockUs() - endUs) / 1000;
        highestAge = std::max(highestAge, age);
        arrivals.push_back(realtime.elapsed());
        std::printf("ASR_STRESS_RESULT wallMs=%lld ageMs=%lld\n", realtime.elapsed(), age);
        std::fflush(stdout);
    });
    asr.setPlayback(true, true);
    asr.setEnabled(true);
    if (!QTest::qWaitFor([]{ return sink::recordingAudioActive(); }, 18000)) {
        check(false, "Whisper stress worker starts");
        return;
    }
    const auto startUs = sink::recordingClockUs();
    const sink::AudioFormat mono{1, SPEAKER_FRONT_CENTER};
    int64_t blocks = 0;
    realtime.start();
    while (realtime.elapsed() < seconds * 1000) {
        const auto due = realtime.elapsed() / 10;
        auto tap = sink::recordingAudioSink();
        while (tap && blocks <= due) {
            const size_t offset = size_t(blocks) * frames % samples.size();
            tap->renderedPcm(samples.data() + offset, frames, mono, startUs + blocks * 10000, &mono);
            ++blocks;
        }
        QTest::qWait(4);
    }
    asr.setPlayback(false, true);
    asr.setEnabled(false);
    qint64 longestGap = 0, last = 0;
    for (const auto arrival : arrivals) {
        longestGap = std::max(longestGap, arrival - last);
        last = arrival;
    }
    longestGap = std::max(longestGap, qint64(seconds) * 1000 - last);
    std::printf("ASR_STRESS_SUMMARY duration=%d delay=%d results=%zu maxGapMs=%lld maxAgeMs=%lld\n",
        seconds, extraMs, arrivals.size(), longestGap, highestAge);
    check(arrivals.size() >= size_t(seconds / 7) && highestAge <= 4000 && longestGap <= 8200,
          "Whisper keeps producing fresh subtitles through sustained decode lag");
}

void apiChecks(const QString& root, const QByteArray& mode = {}) {
    LiveTranslation translation(root);
    check(!translation.enabled() && !translation.downloading(), "default startup has no live reader or download");
    translation.setRecognitionSource(LiveTranslation::WindowsCaptions);
    translation.setProvider(LiveTranslation::OpenAi);
    translation.setApiBase(QStringLiteral("http://example.com/v1"));
    translation.setApiModel(QStringLiteral("fixture-model"));
    translation.setEnabled(true);
    check(!translation.enabled(), "unencrypted remote API rejected");

    QTcpServer service;
    if (!service.listen(QHostAddress::LocalHost)) { check(false, "loopback service listens"); return; }
    bool requestCorrect = false;
    int requests = 0;
    bool waitingOnSecond = false, secondCancelled = false;
    QStringList received;

    QObject::connect(&service, &QTcpServer::newConnection, &service, [&] {
        auto* socket = service.nextPendingConnection();
        QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket, data = QByteArray{}]() mutable {
            data += socket->readAll();
            const auto end = data.indexOf("\r\n\r\n");
            if (end < 0) return;
            const auto lines = data.first(end).split('\n');
            int n = 0;
            for (const auto& line : lines)
                if (line.toLower().startsWith("content-length:")) n = line.mid(15).trimmed().toInt();
            if (data.size() < end + 4 + n) return;
            const auto msg = QJsonDocument::fromJson(data.mid(end + 4, n)).object();
            ++requests;
            const auto text = msg.value(QStringLiteral("messages")).toArray().last().toObject().value(QStringLiteral("content")).toString().section(QStringLiteral("\n\n"), -1); // (after the task's line)
            received << text;
            if (mode == "burst" && text == QLatin1String("Take the next exit.")) {
                waitingOnSecond = true;
                QObject::connect(socket, &QTcpSocket::disconnected, &service, [&]{ secondCancelled = true; });
                return;
            }
            requestCorrect = data.startsWith("POST /v1/chat/completions HTTP/1.1")
                && data.toLower().contains("authorization: bearer fixture-secret")
                && msg.value(QStringLiteral("model")).toString() == QStringLiteral("fixture-model")
                && (data.contains("The bridge is closed.") || data.contains("Take the next exit."));
            const QByteArray json = requests == 1
                ? R"({"choices":[{"message":{"content":"桥已关闭。"}}]})"
                : R"({"choices":[{"message":{"content":"请走下一个出口。"}}]})";
            socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "
                + QByteArray::number(json.size()) + "\r\n\r\n" + json);
            socket->disconnectFromHost();
        });
        QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
    });
    translation.setApiBase(QStringLiteral("http://localhost:%1/v1").arg(service.serverPort()));
    translation.setApiKey(QStringLiteral("fixture-secret"));
    translation.setTargetLanguage(QStringLiteral("zh-CN"));
    if (!mode.isEmpty()) {
        if (mode == "zh") translation.setSourceLanguage(QStringLiteral("zh"));
        qputenv("VEYRA_TEST_CAPTION_SCENARIO", mode);
        translation.setPlayback(12, true, false);
        translation.setEnabled(true);
        if (mode == "burst") {
            check(QTest::qWaitFor([&]{ return waitingOnSecond; }, 2500), "second sentence is awaiting translation");
            const auto pair = translation.displayCaption();
            check(pair.original == QLatin1String("The bridge is closed.") && pair.translated == QStringLiteral("桥已关闭。"),
                  "pending new speech keeps the displayed translation paired with its original");
            check(QTest::qWaitFor([&]{ return secondCancelled && received.contains(QStringLiteral("This is the latest complete sentence.")); }, 4800),
                  "an evicted in-flight translation is cancelled and visible work advances");
            check(!received.contains(QStringLiteral("Drop this queued request.")),
                  "evicted queued sentences never reach the network");
        } else {
            check(QTest::qWaitFor([&]{ return !translation.translated().isEmpty(); }, 3500)
                  && translation.translated() == QStringLiteral("请选择简体中文。") && requests == 0,
                  "zh recognition maps to Simplified Chinese locally without a translation request");
        }
        translation.setEnabled(false);
        qunsetenv("VEYRA_TEST_CAPTION_SCENARIO");
        return;
    }
    translation.setEnabled(true);
    QTest::qWait(350);
    check(!requestCorrect && translation.translated().isEmpty(), "no text sent without active playback");
    translation.setPlayback(44, true, false);
    // Reopen the reader to simulate the first new sentence after playback starts.
    translation.setEnabled(false);
    translation.setEnabled(true);
    check(QTest::qWaitFor([&] { return translation.translated() == QStringLiteral("请走下一个出口。"); }, 9000)
          && requestCorrect, "real Qt request sends caption and returns a translated line");
    check(requests == 2 && translation.translated() == QStringLiteral("请走下一个出口。"),
          "two sentence IDs receive distinct Unicode replies");
    translation.setPlayback(45, true, true);
    check(translation.caption().isEmpty() && translation.translated().isEmpty(), "source/seek reset clears live captions");
    translation.setPlayback(45, false, false);
    QTest::qWait(350);
    check(translation.caption().isEmpty(), "paused playback keeps live caption hidden");
    translation.setEnabled(false);
    translation.setPlayback(46, true, true);
    translation.setEnabled(true);
    check(QTest::qWaitFor([&] { return translation.translated() == QStringLiteral("请走下一个出口。"); }, 3500)
          && requests == 2, "repeated sentences use the provider-language cache");
    translation.setEnabled(false);
}

// On-screen text (capture card / PS5 subtitles): the bridge hands over the engine's
// settled line. Needs no Live Captions and no OCR language: the line is supplied here.
void screenChecks(const QString& root) {
    LiveTranslation translation(root);
    translation.setRecognitionSource(LiveTranslation::ScreenText);
    check(translation.recognitionSource() == LiveTranslation::ScreenText && translation.sourceSupported(),
          "on-screen text source selectable");
    check(!translation.screenTextWanted(), "picture not read while translation is off");
    QTcpServer service;
    if (!service.listen(QHostAddress::LocalHost)) { check(false, "loopback service listens"); return; }
    int requests = 0;
    bool requestCorrect = false;
    const QByteArray json = R"({"choices":[{"message":{"content":"الجسر مغلق."}}]})";
    QObject::connect(&service, &QTcpServer::newConnection, &service, [&] {
        auto* socket = service.nextPendingConnection();
        QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket, data = QByteArray{}]() mutable {
            data += socket->readAll();
            const auto end = data.indexOf("\r\n\r\n");
            if (end < 0) return;
            int n = 0;
            for (const auto& line : data.first(end).split('\n'))
                if (line.toLower().startsWith("content-length:")) n = line.mid(15).trimmed().toInt();
            if (data.size() < end + 4 + n) return;
            ++requests;
            requestCorrect = data.mid(end + 4, n).contains("The bridge is closed.");
            socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "
                + QByteArray::number(json.size()) + "\r\n\r\n" + json);
            socket->disconnectFromHost();
        });
        QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
    });
    translation.setProvider(LiveTranslation::OpenAi);
    translation.setApiBase(QStringLiteral("http://localhost:%1/v1").arg(service.serverPort()));
    translation.setApiModel(QStringLiteral("fixture-model"));
    translation.setApiKey(QStringLiteral("fixture-secret"));
    translation.setTargetLanguage(QStringLiteral("ar"));
    translation.setEnabled(true);
    check(translation.enabled() && translation.screenTextWanted(), "enabled source asks the engine to read the picture");
    translation.setSourceLanguage(QStringLiteral("ko"));
    check(translation.screenTextLanguage() == QStringLiteral("en") && translation.sourceLanguage().isEmpty(), "a language the picture is not read in counts as auto");
    translation.setRecognitionSource(LiveTranslation::VeyraAudio);
    translation.setRecognitionModel(1);
    check(translation.sourceLanguage() == QStringLiteral("ko"), "and is kept for speech");
    translation.setRecognitionModel(0);
    translation.setRecognitionSource(LiveTranslation::ScreenText);
    translation.setSourceLanguage(QStringLiteral("ja"));
    check(translation.screenTextLanguage() == QStringLiteral("ja") && translation.sourceLanguage() == QStringLiteral("ja"), "Japanese is read");
    translation.setSourceLanguage({});
    check(translation.screenTextLanguage() == QStringLiteral("en") && translation.screenTextCentered()
          && translation.screenTextRect().bottom() > 0.9, "auto source reads English in the centred bottom band");
    translation.setPlayback(7, true, false);
    translation.acceptScreenText(QString(), true, QString());
    translation.acceptScreenText(QStringLiteral("The bridge is closed."), true, QString());
    check(QTest::qWaitFor([&] { return !translation.translated().isEmpty(); }, 6000) && requests == 1 && requestCorrect,
          "on-screen line translated through the selected service");
    check(translation.translated() == QString::fromUtf8("الجسر مغلق."), "right-to-left reply decoded");
    check(translation.caption() == QStringLiteral("The bridge is closed."), "the line is shown with its translation");
    translation.acceptScreenText(QString(), true, QString());
    check(!translation.translated().isEmpty(), "a line gone from the picture keeps its translation a moment (time to read it)");
    check(QTest::qWaitFor([&] { return translation.caption().isEmpty() && translation.translated().isEmpty(); }, 5000),
          "then its translation is taken down");
    translation.acceptScreenText(QStringLiteral("The bridge is closed."), true, QString());
    check(!translation.translated().isEmpty() && requests == 1,
          "a repeated line is shown at once from the recent translations without a new request");
    translation.acceptScreenText(QString(), false, QStringLiteral("fixture OCR error"));
    check(translation.caption().isEmpty() && translation.status() == QStringLiteral("fixture OCR error"),
          "an OCR error clears the line and shows as the status");
    translation.setScreenRegion(LiveTranslation::CustomRegion);
    translation.setCustomRegion(QRectF(0.9, -1.0, 0.5, 2.0));
    const auto r = translation.screenTextRect();
    check(r.left() >= 0.0 && r.top() >= 0.0 && r.right() <= 1.0001 && r.bottom() <= 1.0001 && r.width() >= 0.05,
          "custom region kept inside the picture");
    translation.setEnabled(false);
    check(!translation.screenTextWanted(), "disabling stops reading the picture");
}

// The reported cases: a translator slower than the dialogue (a CPU model). A line leaves
// while its translation is still on the way and the next line comes. Before, the late
// translation was never shown and lines went untranslated; now each one is shown, for
// about as long as its line was up, and the request on its way is never aborted.
void secondLineChecks(const QString& root) {
    LiveTranslation translation(root);
    translation.setRecognitionSource(LiveTranslation::ScreenText);
    QTcpServer service;
    if (!service.listen(QHostAddress::LocalHost)) { check(false, "loopback service listens"); return; }
    QStringList order;
    QObject::connect(&service, &QTcpServer::newConnection, &service, [&] {
        auto* socket = service.nextPendingConnection();
        QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket, data = QByteArray{}]() mutable {
            data += socket->readAll();
            const auto end = data.indexOf("\r\n\r\n");
            if (end < 0) return;
            int n = 0;
            for (const auto& line : data.first(end).split('\n'))
                if (line.toLower().startsWith("content-length:")) n = line.mid(15).trimmed().toInt();
            if (data.size() < end + 4 + n) return;
            const auto body = data.mid(end + 4, n);
            const QString which = body.contains("Line one") ? QStringLiteral("one")
                : body.contains("Line two") ? QStringLiteral("two") : QStringLiteral("three");
            order << which;
            const QByteArray json = which == QStringLiteral("one") ? QByteArray(R"({"choices":[{"message":{"content":"السطر الأول"}}]})")
                : which == QStringLiteral("two") ? QByteArray(R"({"choices":[{"message":{"content":"السطر الثاني"}}]})")
                                                 : QByteArray(R"({"choices":[{"message":{"content":"السطر الثالث"}}]})");
            QTimer::singleShot(which == QStringLiteral("one") ? 1500 : 100, socket, [socket, json] {
                socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "
                    + QByteArray::number(json.size()) + "\r\n\r\n" + json);
                socket->disconnectFromHost();
            });
        });
        QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
    });
    translation.setProvider(LiveTranslation::OpenAi);
    translation.setApiBase(QStringLiteral("http://localhost:%1/v1").arg(service.serverPort()));
    translation.setApiModel(QStringLiteral("fixture-model"));
    translation.setTargetLanguage(QStringLiteral("ar"));
    translation.setEnabled(true);
    translation.setPlayback(9, true, false);
    translation.acceptScreenText(QString(), true, QString());
    translation.acceptScreenText(QStringLiteral("Line one is on screen."), true, QString(),
                                 QStringLiteral("Line one is on screen."), 5);
    check(translation.screenReading() == QStringLiteral("Line one is on screen.") && translation.screenWords() == 5,
          "the last read is offered as a preview");
    QTest::qWait(600);                                         // its translation is still on the way
    translation.acceptScreenText(QString(), true, QString());  // the line leaves first
    translation.acceptScreenText(QStringLiteral("Line two follows it."), true, QString());
    check(QTest::qWaitFor([&] { return translation.translated() == QString::fromUtf8("السطر الأول"); }, 4000)
          && translation.caption() == QStringLiteral("Line one is on screen."),
          "the first line's translation is shown although it came after the line left");
    check(QTest::qWaitFor([&] { return translation.translated() == QString::fromUtf8("السطر الثاني"); }, 8000),
          "then the second line's translation follows");
    check(order == QStringList({QStringLiteral("one"), QStringLiteral("two")}),
          "the first request was not aborted and the second waited for it");
    translation.acceptScreenText(QString(), true, QString());
    translation.acceptScreenText(QStringLiteral("Line one is on screen."), true, QString());
    check(QTest::qWaitFor([&] { return translation.translated() == QString::fromUtf8("السطر الأول"); }, 5000)
          && order.size() == 2, "a line that comes back is shown from the recent translations");

    // a line that was on screen for one read only comes with the count of such lines; the reader still reports the line before it meanwhile
    {
        translation.setEnabled(false);
        translation.setEnabled(true);
        translation.setPlayback(11, true, false);
        order.clear();
        const auto old = QStringLiteral("Line three was here."), quick = QStringLiteral("Line two, one read.");
        QStringList seen;
        const auto look = [&] { const auto t = translation.translated(); if (!t.isEmpty() && (seen.isEmpty() || seen.last() != t)) seen << t; };
        for (int i = 0; i < 25; ++i) { translation.acceptScreenText(old, true, QString()); QTest::qWait(100); look(); }
        for (int i = 0; i < 60; ++i) { translation.acceptScreenText(old, true, QString(), {}, 0, {quick}, 1); QTest::qWait(100); look(); }
        check(seen == QStringList({QString::fromUtf8("السطر الثالث"), QString::fromUtf8("السطر الثاني")}) && translation.translated().isEmpty(),
              "a line read once has its turn, and the one before it does not come back");
    }

    // Lines that change faster than they are translated: every one is translated and shown, in order.
    translation.setEnabled(false);
    translation.setEnabled(true);
    translation.setPlayback(10, true, false);
    order.clear();
    translation.acceptScreenText(QString(), true, QString());
    translation.acceptScreenText(QStringLiteral("Line one again, slowly."), true, QString());
    QTest::qWait(300);
    translation.acceptScreenText(QStringLiteral("Line two, briefly."), true, QString());
    QTest::qWait(300);
    translation.acceptScreenText(QStringLiteral("Line three stays."), true, QString());
    QStringList shownLines;
    check(QTest::qWaitFor([&] {
              translation.acceptScreenText(QStringLiteral("Line three stays."), true, QString()); // (the reader goes on)
              const auto t = translation.translated();
              if (!t.isEmpty() && (shownLines.isEmpty() || shownLines.last() != t)) shownLines << t;
              return t == QString::fromUtf8("السطر الثالث");
          }, 12000)
          && order == QStringList({QStringLiteral("one"), QStringLiteral("two"), QStringLiteral("three")})
          && shownLines == QStringList({QString::fromUtf8("السطر الأول"), QString::fromUtf8("السطر الثاني"), QString::fromUtf8("السطر الثالث")}),
          "a translator behind the dialogue: no line is left out, and they come in order");
    translation.setEnabled(false);
}

// Overlay on source: the screen text reader hands over positioned blocks; each is translated
// (one request at a time, at most six), shown over its box, kept after its source left for the
// time the user set, and a translation that comes after its block left is dropped.
// "Show live translation on video" is as the user left it when the program is opened again, and holding the hide key/button only
// hides the captions while it is held (never saved).
void enabledAndHideChecks(const QString& root) {
    {
        LiveTranslation first(root);
        first.setRecognitionSource(LiveTranslation::ScreenText);
        check(!first.enabled(), "a new profile starts with the switch off");
        first.setEnabled(true);
        check(first.enabled(), "the switch can be turned on");
        int hiddenSignals = 0;
        QObject::connect(&first, &LiveTranslation::hiddenChanged, [&] { ++hiddenSignals; });
        check(!first.captionsHidden(), "captions are shown");
        first.toggleCaptionsHidden();
        check(first.captionsHidden() && hiddenSignals == 1, "toggled: the captions are hidden");
        first.setCaptionsHidden(true);
        check(hiddenSignals == 1, "setting the same state changes nothing");
        first.toggleCaptionsHidden();
        check(!first.captionsHidden() && hiddenSignals == 2, "toggled again: the captions come back");
        first.setCaptionsHidden(true);
        first.setEnabled(false);
        check(!first.captionsHidden(), "turning the live translation off leaves nothing hidden");
        first.setEnabled(true);
        first.setCaptionsHidden(true); // left hidden when the program closes
    }
    {
        LiveTranslation second(root);
        QCoreApplication::processEvents();
        QTest::qWait(20);
        check(second.enabled(), "opened again: the switch is on as it was left");
        check(!second.captionsHidden(), "...and the captions are shown (hiding is never saved)");
        second.setEnabled(false);
    }
    {
        LiveTranslation third(root);
        QCoreApplication::processEvents();
        QTest::qWait(20);
        check(!third.enabled(), "turned off by the user: it stays off");
    }
}

// A chat model answers a line that reads like a request ("Evaluate whether you can be of use..."): the reply is not drawn as its translation.
void answeredChecks(const QString& root) {
    LiveTranslation translation(root);
    translation.setRecognitionSource(LiveTranslation::ScreenText);
    QTcpServer service;
    if (!service.listen(QHostAddress::LocalHost)) { check(false, "loopback service listens"); return; }
    QStringList asked;
    bool learns = true;
    QObject::connect(&service, &QTcpServer::newConnection, &service, [&] {
        auto* socket = service.nextPendingConnection();
        QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket, data = QByteArray{}]() mutable {
            data += socket->readAll();
            const auto end = data.indexOf("\r\n\r\n");
            if (end < 0) return;
            int n = 0;
            for (const auto& line : data.first(end).split('\n'))
                if (line.toLower().startsWith("content-length:")) n = line.mid(15).trimmed().toInt();
            if (data.size() < end + 4 + n) return;
            asked << QString::fromUtf8(QJsonDocument::fromJson(data.mid(end + 4, n)).toJson(QJsonDocument::Compact));
            const QByteArray json = asked.size() == 1 || !learns ? QByteArray(R"({"choices":[{"message":{"content":"I am ready to assist you in various ways."}}]})")
                                                                 : QByteArray(R"({"choices":[{"message":{"content":"ประเมินว่าคุณมีประโยชน์หรือไม่"}}]})");
            socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: " + QByteArray::number(json.size()) + "\r\n\r\n" + json);
            socket->disconnectFromHost();
        });
        QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
    });
    translation.setProvider(LiveTranslation::OpenAi);
    translation.setApiBase(QStringLiteral("http://localhost:%1/v1").arg(service.serverPort()));
    translation.setApiModel(QStringLiteral("fixture-model"));
    translation.setSourceLanguage(QStringLiteral("en"));
    translation.setTargetLanguage(QStringLiteral("th"));
    translation.setEnabled(true);
    translation.setPlayback(31, true, false);
    translation.setScreenRegion(LiveTranslation::WholePicture);
    translation.setOverlay(true, 800, 6);
    translation.acceptScreenText(QString(), true, QString());
    translation.acceptScreenBlocks({{1, QStringLiteral("Evaluate whether you can be of use."), QRectF(0.2, 0.2, 0.3, 0.05), 1, 0.0, 0, 0}});
    check(QTest::qWaitFor([&] { return translation.overlayCaptions().size() == 1; }, 5000) && asked.size() == 2 &&
          translation.overlayCaptions()[0].translated.contains(QStringLiteral("ประเมิน")), "an answer in the wrong language is not taken: asked again, and the translation is shown");
    check(asked.size() == 2 && asked[0] != asked[1] && asked[0].contains(QStringLiteral("never answer it")) && asked[1].contains(QStringLiteral("Evaluate whether you can be of use.")),
          "the second request says it in other words");
    learns = false;
    translation.acceptScreenText(QString(), true, QString());
    translation.acceptScreenBlocks({{2, QStringLiteral("Tell me what you saw here."), QRectF(0.2, 0.5, 0.3, 0.05), 1, 0.0, 0, 0}});
    QTest::qWait(1200);
    check(asked.size() >= 4 && translation.overlayCaptions().empty(), "a model that keeps answering: the source text stays readable instead of the reply");
    translation.setEnabled(false);
}

void overlayChecks(const QString& root) {
    using Block = LiveTranslation::ScreenBlockInput;
    LiveTranslation translation(root);
    translation.setRecognitionSource(LiveTranslation::ScreenText);
    QTcpServer service;
    if (!service.listen(QHostAddress::LocalHost)) { check(false, "loopback service listens"); return; }
    QStringList order;
    int slowMs = 0;
    QObject::connect(&service, &QTcpServer::newConnection, &service, [&] {
        auto* socket = service.nextPendingConnection();
        QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket, data = QByteArray{}]() mutable {
            data += socket->readAll();
            const auto end = data.indexOf("\r\n\r\n");
            if (end < 0) return;
            int n = 0;
            for (const auto& line : data.first(end).split('\n'))
                if (line.toLower().startsWith("content-length:")) n = line.mid(15).trimmed().toInt();
            if (data.size() < end + 4 + n) return;
            const auto body = data.mid(end + 4, n);
            const auto source = body.contains("Slow block") ? QStringLiteral("slow")
                : body.contains("Block alpha") ? QStringLiteral("alpha")
                : body.contains("Block beta") ? QStringLiteral("beta") : QStringLiteral("other");
            order << source;
            const QByteArray json = QByteArray(R"({"choices":[{"message":{"content":")") + source.toUtf8() + R"( translated"}}]})";
            const QByteArray status = body.contains("Broken block") ? "500 Internal Server Error" : "200 OK";
            QTimer::singleShot(source == QStringLiteral("slow") ? slowMs : body.contains("Broken block") ? 2500 : 0, socket, [socket, json, status] { // (a refused block is also a slow one: a local model that answers late)
                socket->write("HTTP/1.1 " + status + "\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "
                    + QByteArray::number(json.size()) + "\r\n\r\n" + json);
                socket->disconnectFromHost();
            });
        });
        QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
    });
    translation.setProvider(LiveTranslation::OpenAi);
    translation.setApiBase(QStringLiteral("http://localhost:%1/v1").arg(service.serverPort()));
    translation.setApiModel(QStringLiteral("fixture-model"));
    translation.setTargetLanguage(QStringLiteral("fr"));
    translation.setEnabled(true);
    translation.setPlayback(21, true, false);
    translation.setScreenRegion(LiveTranslation::WholePicture);
    check(!translation.overlayActive(), "overlay is off until the user chose it");
    translation.setOverlay(true, 800, 6);
    check(translation.overlayActive() && translation.screenTextWanted() && !translation.screenTextCentered(),
          "overlay with the whole picture read is active");
    translation.acceptScreenText(QString(), true, QString());
    const QRectF alphaBox(0.2, 0.2, 0.3, 0.05), betaBox(0.4, 0.7, 0.3, 0.05);
    auto blocks = [&](QRectF a, QRectF b, unsigned missed = 0, qint64 unseen = 0) {
        return std::vector<Block>{{1, QStringLiteral("Block alpha text"), a, 1, 0.0, missed, unseen},
                                  {2, QStringLiteral("Block beta text"), b, 2, 0.0, missed, unseen}};
    };
    translation.acceptScreenBlocks(blocks(alphaBox, betaBox));
    check(QTest::qWaitFor([&] { return translation.overlayCaptions().size() == 2; }, 6000) && order.size() == 2,
          "each block is translated with its own request");
    auto captions = translation.overlayCaptions();
    check(captions.size() == 2 && captions[0].translated == QStringLiteral("alpha translated") &&
          captions[1].translated == QStringLiteral("beta translated") && captions[0].original == QStringLiteral("Block alpha text") &&
          captions[1].lines == 2, "translations are kept with their own block");
    check(std::abs(captions[0].box.left() - 0.2) < 1e-5 && std::abs(captions[1].box.top() - 0.7) < 1e-5,
          "the box is the one the source was read from (fractions of the picture)");
    check(translation.displayCaption().translated.isEmpty() && translation.caption().isEmpty(),
          "the bottom caption stays empty while the overlay is on");

    // moved: same blocks, new place: no new request, the translation follows
    translation.acceptScreenBlocks(blocks(QRectF(0.25, 0.3, 0.3, 0.05), betaBox));
    captions = translation.overlayCaptions();
    check(order.size() == 2 && captions.size() == 2 && std::abs(captions[0].box.left() - 0.25) < 1e-5 &&
          captions[0].translated == QStringLiteral("alpha translated"), "a block that moved keeps its translation without a request");

    // one missed read never hides; hold time; then gone
    translation.acceptScreenBlocks(blocks(alphaBox, betaBox, 1, 600));
    check(translation.overlayCaptions().size() == 2, "one missed OCR read does not hide a translation");
    translation.acceptScreenBlocks(blocks(alphaBox, betaBox, 2, 700));
    check(translation.overlayCaptions().size() == 2, "kept while the hold time has not passed");
    translation.acceptScreenBlocks(blocks(alphaBox, betaBox, 2, 800));
    check(translation.overlayCaptions().empty(), "hidden once the hold time has passed");
    // a block that was taken down stays down while it is missing, even when new blocks are read (a new scene)
    translation.acceptScreenBlocks({{1, QStringLiteral("Block alpha text"), alphaBox, 1, 0.0, 3, 1900}, {2, QStringLiteral("Block beta text"), betaBox, 2, 0.0, 3, 1900},
                                    {50, QStringLiteral("Brand new scene text."), QRectF(0.3, 0.3, 0.3, 0.05), 1, 0.0, 0, 0}});
    check(translation.overlayCaptions().empty() || translation.overlayCaptions()[0].id == 50, "new blocks being read do not bring the old translations back");
    translation.acceptScreenBlocks(blocks(alphaBox, betaBox));   // they are read again
    translation.setOverlay(true, 2000, 6);
    translation.acceptScreenBlocks(blocks(alphaBox, betaBox, 2, 1500));
    check(translation.overlayCaptions().size() == 2 && order.size() == 2,
          "a longer hold time keeps them, and a block that comes back is not translated again");
    check(translation.overlayPendingBoxes().empty(), "overlay: translated blocks have no dots");
    translation.setOverlay(true, 800, 6);

    // the same text elsewhere comes from the recent translations
    translation.acceptScreenBlocks({{7, QStringLiteral("Block alpha text"), QRectF(0.1, 0.5, 0.3, 0.05), 1, 0.0, 0, 0}});
    check(translation.overlayCaptions().size() == 1 && translation.overlayCaptions()[0].id == 7 && order.size() == 2,
          "a block read before is translated from the recent translations");

    // a translation that comes after its block is gone is dropped
    slowMs = 700;
    translation.acceptScreenBlocks({{9, QStringLiteral("Slow block text"), QRectF(0.3, 0.3, 0.3, 0.05), 1, 0.0, 0, 0}});
    {
        const auto waiting = translation.overlayPendingBoxes();
        check(waiting.size() == 1 && std::abs(waiting[0].left() - 0.3) < 1e-5 && std::abs(waiting[0].top() - 0.3) < 1e-5,
              "overlay: a block waiting for its translation is reported (the dots are drawn there)");
    }
    QTest::qWaitFor([&] { return order.size() == 3; }, 3000);
    translation.acceptScreenBlocks({{9, QStringLiteral("Slow block text"), QRectF(0.3, 0.3, 0.3, 0.05), 1, 0.0, 2, 5000}});
    QTest::qWait(1200);
    check(order.size() == 3 && translation.overlayCaptions().empty(), "a translation that arrives after its block left is dropped");

    // at most six blocks
    std::vector<Block> many;
    for (unsigned i = 0; i < 9; ++i)
        many.push_back({100 + i, QStringLiteral("Block beta number %1.").arg(i), QRectF(0.1, 0.05 + 0.1 * i, 0.1 + 0.05 * i, 0.04), 1, 0.0, 0, 0});
    translation.acceptScreenBlocks(many);
    QTest::qWaitFor([&] { return translation.overlayCaptions().size() >= 6; }, 5000);
    QTest::qWait(600);
    check(translation.overlayCaptions().size() == 6, "at most six blocks are translated and shown");

    // Overlay works in every area to read (the blocks are the ones found inside it)
    for (const int area : {int(LiveTranslation::BottomSubtitles), int(LiveTranslation::BottomWide), int(LiveTranslation::TopSubtitles),
                           int(LiveTranslation::CustomRegion), int(LiveTranslation::WholePicture)}) {
        translation.setScreenRegion(area);
        check(translation.overlayActive() && translation.screenTextWanted(), "overlay stays active in every area to read");
    }
    translation.setScreenRegion(LiveTranslation::BottomSubtitles);
    check(translation.screenTextCentered() && translation.screenTextRect().top() > 0.5, "a subtitle area still reads only its own band");
    translation.setScreenRegion(LiveTranslation::WholePicture);
    check(translation.overlayMaxBlocks() == 6, "the block limit is the one given");
    LiveTranslation fresh(root + QStringLiteral("-fresh"));
    check(fresh.overlayMaxBlocks() == 32, "the default block limit is 32");
    // Capture translation (the C key): not while the live translation reads the whole picture
    check(!translation.captureAvailable() && !translation.startCapture() && translation.captureState() == 0 && !translation.captureStatus().isEmpty(),
          "capture: refused while the live translation reads the whole picture");
    // pressing the key while the live translation has a block out for translation does not take that request away
    translation.setScreenRegion(LiveTranslation::BottomSubtitles);
    translation.setOverlay(true, 800, 0);
    slowMs = 700;
    const auto beforeSlow = order.size();
    translation.acceptScreenBlocks({{77, QStringLiteral("Slow block text again."), QRectF(0.3, 0.3, 0.3, 0.05), 1, 0.0, 0, 0}});
    QTest::qWaitFor([&] { return order.size() == beforeSlow + 1; }, 3000);
    check(translation.startCapture() && translation.captureState() == 1, "capture: starts while a live request is out");
    translation.cancelCapture();
    check(QTest::qWaitFor([&] {
              for (const auto& c : translation.overlayCaptions()) if (c.id == 77) return true;
              return false;
          }, 4000) && order.size() == beforeSlow + 1, "capture: the live translation's request in flight is not cancelled (and asked for again) by the key");
    slowMs = 0;
    translation.setScreenRegion(LiveTranslation::WholePicture);
    translation.setOverlay(false, 800);
    check(!translation.overlayActive() && translation.overlayCaptions().empty(), "turned off by the user");
    translation.setEnabled(false);
    check(!translation.overlayActive(), "disabling stops the overlay");

    // ...but with the live translation off (and the usual source being the audio) one key press translates the picture
    translation.setRecognitionSource(LiveTranslation::VeyraAudio);
    check(translation.captureAvailable(), "capture: available with the live translation off");
    const auto requestsBefore = order.size();
    check(translation.startCapture() && translation.captureState() == 1, "capture: starts reading");
    translation.setOverlay(false, 800);
    translation.setCaptureShowMs(2000); // its own time: the live hold time (800 ms) has nothing to do with it
    const QRectF boxA(0.1, 0.1, 0.3, 0.05), boxB(0.5, 0.6, 0.3, 0.05), boxC(0.2, 0.8, 0.3, 0.05);
    const std::vector<Block> found{{300, QStringLiteral("Capture text one here."), boxA, 1, 0.0, 0, 0, -1, false, false, -1, false, true, 0x202020},
                                   {301, QStringLiteral("Capture text two here."), boxB, 2, 0.0, 0, 0}};
    translation.acceptCaptureBlocks(found, QString());
    check(QTest::qWaitFor([&] { return order.size() == requestsBefore + 2; }, 8000), "capture: every block found is translated (live translation off)");
    check(translation.captureCaptions().empty(), "capture: nothing is drawn while the picture is still being read: it all appears together");
    // the blocks are kept coming (as the reader reports them every tick); text that appears after the picture was taken is not translated
    auto later = found;
    later.push_back({999, QStringLiteral("Capture text three later."), boxC, 1, 0.0, 0, 0});
    QElapsedTimer sinceStart; sinceStart.start();
    while (sinceStart.elapsed() < 1700 && translation.captureState() == 1) { translation.acceptCaptureBlocks(found, QString()); QTest::qWait(50); }
    check(QTest::qWaitFor([&] { translation.acceptCaptureBlocks(later, QString()); return translation.captureCaptions().size() == 2; }, 3000),
          "capture: everything is drawn at once when the picture is translated");
    QElapsedTimer shownFor; shownFor.start();
    auto shown = translation.captureCaptions();
    check(order.size() == requestsBefore + 2 && shown.size() == 2 && shown[0].translated == QStringLiteral("other translated") &&
          shown[0].hasColor && shown[0].rgb == 0x202020 && std::abs(shown[1].box.top() - 0.6) < 1e-5,
          "capture: translated with its own requests, over the box the text was read from, with the source colour; text from later is not translated");
    check(translation.overlayCaptions().empty() && !translation.enabled(), "capture: the live overlay is not used and stays off");
    // it is shown for its own time (2 s here, the live hold time is 800 ms), counted from when it is drawn: it goes then, although its source is still on screen
    QTest::qWait(1500);
    translation.acceptCaptureBlocks(later, QString());
    check(translation.captureState() == 2 && translation.captureCaptions().size() == 2, "capture: still shown after 1.5 s (its own time is 2 s)");
    bool ended = false;
    while (shownFor.elapsed() < 5000 && !ended) { translation.acceptCaptureBlocks(later, QString()); ended = translation.captureState() == 0; QTest::qWait(30); }
    qInfo().noquote() << "  capture shown for" << shownFor.elapsed() << "ms (own time 2000 ms, live hold 800 ms, the source stayed on screen)";
    check(ended && translation.captureCaptions().empty() && shownFor.elapsed() >= 1900 && shownFor.elapsed() < 2900,
          "capture: it goes after its own time although the source text is still there");
    // a block the translation service always refuses does not keep the picture waiting or on screen: what was translated is drawn, and it goes on time
    translation.setCaptureShowMs(1000);
    check(translation.startCapture(), "capture with a broken block: starts");
    const std::vector<Block> withBroken{found[0], found[1], {600, QStringLiteral("Broken block text here."), QRectF(0.2, 0.4, 0.3, 0.05), 1, 0.0, 0, 0}};
    QElapsedTimer brokenFor; brokenFor.start();
    bool brokenShown = false, brokenEnded = false;
    qint64 shownAtMs = 0;
    while (brokenFor.elapsed() < 45000 && !brokenEnded) {
        translation.acceptCaptureBlocks(withBroken, QString());
        if (translation.captureState() == 2 && !translation.captureCaptions().empty() && !brokenShown) { brokenShown = true; shownAtMs = brokenFor.elapsed(); }
        brokenEnded = brokenShown && translation.captureState() == 0;
        QTest::qWait(40);
    }
    check(brokenShown && brokenEnded && brokenFor.elapsed() - shownAtMs < 2000, "capture with a broken block: it is drawn and goes after its display time (the broken block is not retried for ever)");
    translation.setCaptureShowMs(2000);
    // key held down: the translation stays until the key is let go (then it goes at once), however long that takes
    translation.setCaptureKeyHeld(true);
    check(translation.startCapture() && translation.captureState() == 1, "capture held: starts reading");
    QElapsedTimer heldFor; heldFor.start();
    bool heldShown = false;
    while (heldFor.elapsed() < 8000 && !heldShown) { translation.acceptCaptureBlocks(found, QString()); heldShown = translation.captureState() == 2 && translation.captureCaptions().size() == 2; QTest::qWait(50); }
    check(heldShown, "capture held: drawn as usual");
    QElapsedTimer heldShownFor; heldShownFor.start();
    while (heldShownFor.elapsed() < 3500) { translation.acceptCaptureBlocks(found, QString()); QTest::qWait(50); }
    check(translation.captureState() == 2 && translation.captureCaptions().size() == 2, "capture held: still there after more than its display time (2 s) while the key is down");
    translation.acceptCaptureBlocks({}, QString()); // even when its source text is gone meanwhile
    check(translation.captureState() == 2, "capture held: not ended by its source leaving while the key is down");
    translation.acceptCaptureBlocks(found, QString()); // (its source is back)
    translation.setCaptureKeyHeld(false);
    QElapsedTimer afterRelease; afterRelease.start();
    check(translation.captureState() == 2 && translation.captureCaptions().size() == 2, "capture held: still there the moment the key is let go");
    bool releasedEnded = false;
    while (afterRelease.elapsed() < 5000 && !releasedEnded) { translation.acceptCaptureBlocks(found, QString()); releasedEnded = translation.captureState() == 0; QTest::qWait(30); }
    check(releasedEnded && afterRelease.elapsed() >= 1900 && afterRelease.elapsed() < 2900 && translation.captureCaptions().empty(),
          "capture held: it goes its display time (2 s) after the key was let go, counted from the release");
    // let go before it is drawn (a tap that was a little long): shown for the display time as usual
    translation.setCaptureKeyHeld(true);
    check(translation.startCapture(), "capture tap: starts");
    translation.setCaptureKeyHeld(false);
    QElapsedTimer tapFor; tapFor.start();
    bool tapShown = false, tapEnded = false;
    while (tapFor.elapsed() < 9000 && !tapEnded) {
        translation.acceptCaptureBlocks(found, QString());
        if (translation.captureState() == 2 && !tapShown) { tapShown = true; shownFor.restart(); }
        tapEnded = tapShown && translation.captureState() == 0;
        QTest::qWait(30);
    }
    check(tapShown && tapEnded && shownFor.elapsed() >= 1900, "capture tap: released before it was drawn, it is shown for its display time");
    // pressed again while showing: the picture is taken again
    // drawn: a read that sees one text in other words, loses one, or finds pieces changes nothing on screen; another page does
    {
        translation.setCaptureShowMs(5000);
        std::vector<Block> page;
        for (int i = 0; i < 5; ++i) page.push_back({quint64(400 + i), QStringLiteral("Page text number %1 here.").arg(i), QRectF(0.1, 0.1 + 0.15 * i, 0.3, 0.05), 1, 0.0, 0, 0});
        translation.setCaptureKeyHeld(true);
        check(translation.startCapture(), "capture steady: starts");
        QElapsedTimer t; t.start();
        while (t.elapsed() < 8000 && translation.captureCaptions().size() != 5) { translation.acceptCaptureBlocks(page, QString()); QTest::qWait(40); }
        check(translation.captureCaptions().size() == 5, "capture steady: drawn");
        const auto asked = order.size();
        auto shaky = page;
        shaky[1].text = QStringLiteral("Page text number one here. And the next line too, which was not there.");
        shaky[2].missedReads = 3; shaky[2].unseenMs = 2000;
        shaky.erase(shaky.begin() + 4);
        shaky.push_back({499, QStringLiteral("Text here."), QRectF(0.1, 0.7, 0.1, 0.05), 1, 0.0, 0, 0});
        int changes = 0;
        const auto connection = QObject::connect(&translation, &LiveTranslation::captionChanged, [&] { ++changes; });
        for (int i = 0; i < 20; ++i) { translation.acceptCaptureBlocks(i % 2 ? page : shaky, QString()); QTest::qWait(20); }
        QObject::disconnect(connection);
        check(translation.captureCaptions().size() == 5 && changes == 0 && order.size() == asked, "capture steady: reads that differ do not make it flicker, vanish or ask again");
        auto next = page;
        for (auto& b : next) { b.id += 100; b.text = QStringLiteral("Something else entirely now."); }
        translation.acceptCaptureBlocks(next, QString());
        check(translation.captureCaptions().empty() && translation.captureState() == 2, "capture steady: another page while the key is held: the old translation is not left on it");
        translation.acceptCaptureBlocks(page, QString());
        check(translation.captureCaptions().size() == 5, "capture steady: the page is back, and so is its translation");
        translation.setCaptureKeyHeld(false);
        translation.cancelCapture();
        translation.setCaptureShowMs(2000);
    }
    // three reads that found the same: the picture is taken without waiting out the gathering time; until then the wait goes on
    check(translation.startCapture() && translation.captureState() == 1, "capture early: starts");
    {
        QElapsedTimer early; early.start();
        quint64 read = 1;
        auto changing = found;
        while (early.elapsed() < 700) { changing[0].text = QStringLiteral("Capture text one here %1.").arg(read); translation.acceptCaptureBlocks(changing, QString(), read++); QTest::qWait(60); }
        check(translation.captureState() == 1, "capture early: texts that still change are waited for");
        for (int i = 0; i < 3; ++i) translation.acceptCaptureBlocks(found, QString(), read++);
        check(translation.captureState() == 2 && early.elapsed() < 1300, "capture early: three reads alike end the gathering");
        translation.cancelCapture();
    }
    check(translation.startCapture() && translation.captureState() == 1, "capture: pressed again, it reads again");
    translation.acceptCaptureBlocks({}, QStringLiteral("reader failed"));
    check(translation.captureState() == 0 && translation.captureStatus() == QStringLiteral("reader failed"), "capture: a reader error ends it and says why");
    check(translation.startCapture(), "capture: starts again");
    translation.setPlayback(22, true, false);
    check(translation.captureState() == 0, "capture: a new source ends it");
    check(translation.startCapture() && translation.captureState() == 1, "capture: starts on the new source");
    translation.setPlayback(22, false, false);
    check(translation.captureState() == 0 && !translation.captureAvailable() && !translation.startCapture() && !translation.captureStatus().isEmpty(),
          "capture: paused or stopped playback ends it and it is not offered");
    translation.setPlayback(22, true, false);
    check(translation.captureAvailable(), "capture: offered again when playback is back");
    // beside the live translation: the text inside its Area to read is left to it (no second box over the same text), the rest is translated
    translation.setRecognitionSource(LiveTranslation::ScreenText);
    translation.setScreenRegion(LiveTranslation::BottomSubtitles);
    translation.setEnabled(true);
    translation.setPlayback(23, true, false);
    translation.acceptScreenText(QString(), true, QString());
    check(translation.captureAvailable() && translation.startCapture(), "capture: starts beside the live translation (bottom subtitles area)");
    const auto beforeBeside = order.size();
    const std::vector<Block> mixed{{500, QStringLiteral("Top banner text here."), QRectF(0.2, 0.1, 0.3, 0.05), 1, 0.0, 0, 0},
                                   {501, QStringLiteral("Bottom subtitle text here."), QRectF(0.2, 0.8, 0.5, 0.05), 1, 0.0, 0, 0},
                                   {502, QStringLiteral("Just above the band text."), QRectF(0.2, 0.65, 0.3, 0.06), 1, 0.0, 0, 0}};
    QElapsedTimer beside; beside.start();
    bool besideShown = false;
    while (beside.elapsed() < 6000 && !besideShown) {
        translation.acceptCaptureBlocks(mixed, QString());
        besideShown = translation.captureState() == 2 && translation.captureCaptions().size() >= 1;
        QTest::qWait(50);
    }
    const auto drawn = translation.captureCaptions();
    check(besideShown && drawn.size() == 2 && order.size() == beforeBeside + 2 && std::abs(drawn[0].box.top() - 0.1) < 1e-5 && std::abs(drawn[1].box.top() - 0.65) < 1e-5,
          "capture: text inside the live translation's area is skipped (not translated, not drawn), the rest is");
    translation.cancelCapture();
    translation.setScreenRegion(LiveTranslation::WholePicture);
}

// Local model choice: other GGUF files the user put in the model folder are offered (never the audited default twice,
// never anything that is not a GGUF file), the choice is kept by file name, and a name that walks out of the folder is refused.
void localModelChecks(const QString& root) {
    const QString folder = QDir(root).filePath(QStringLiteral("live-translation"));
    QDir().mkpath(folder);
    auto makeFile = [&](const QString& name, qint64 size, const QByteArray& magic) {
        QFile file(QDir(folder).filePath(name));
        if (!file.open(QIODevice::WriteOnly)) { check(false, "a test model file can be written"); return; }
        file.write(magic);
        file.resize(size);
    };
    makeFile(QStringLiteral("Chinda-Test.Q4_K_M.gguf"), 2 * 1024 * 1024, "GGUF");
    makeFile(QStringLiteral("another.GGUF"), 2 * 1024 * 1024, "GGUF");
    makeFile(QStringLiteral("Weird..name.gguf"), 2 * 1024 * 1024, "GGUF");
    makeFile(QStringLiteral("tiny.gguf"), 1000, "GGUF");
    makeFile(QStringLiteral("not-a-model.gguf"), 2 * 1024 * 1024, "RIFF");
    makeFile(QStringLiteral("notes.txt"), 2 * 1024 * 1024, "GGUF");
    makeFile(QStringLiteral("qwen2.5-1.5b-instruct-q4_k_m.gguf"), 2 * 1024 * 1024, "GGUF"); // the default's own name
    {
        LiveTranslation translation(root);
        check(translation.localModel().isEmpty(), "the audited default is the local model until another is chosen");
        check(translation.localModels() == QStringList({QStringLiteral("another.GGUF"), QStringLiteral("Chinda-Test.Q4_K_M.gguf"), QStringLiteral("Weird..name.gguf")}),
              "other GGUF files are offered (not tiny or non-GGUF files, not the default again; a name with two dots is fine)");
        translation.setLocalModel(QStringLiteral("tiny.gguf"));
        translation.setLocalModel(QStringLiteral("not-a-model.gguf"));
        translation.setLocalModel(QStringLiteral("../live-translation/Chinda-Test.Q4_K_M.gguf"));
        translation.setLocalModel(QStringLiteral("C:/Windows/notepad.exe"));
        translation.setLocalModel(QStringLiteral("missing.gguf"));
        check(translation.localModel().isEmpty(), "a file that is not offered, or is not a plain name, is refused");
        translation.setLocalModel(QStringLiteral("Chinda-Test.Q4_K_M.gguf"));
        check(translation.localModel() == QStringLiteral("Chinda-Test.Q4_K_M.gguf"), "a model from the folder can be chosen");
        check(!translation.modelInstalled(), "the runtime is still needed: without it the model is not ready");
        translation.setLocalModel(QString());
        check(translation.localModel().isEmpty(), "the default can be chosen again");
        translation.setLocalModel(QStringLiteral("another.GGUF"));
    }
    {
        LiveTranslation again(root);
        check(again.localModel() == QStringLiteral("another.GGUF"), "the choice is kept");
        makeFile(QStringLiteral("added-later.gguf"), 2 * 1024 * 1024, "GGUF");
        check(!again.localModels().contains(QStringLiteral("added-later.gguf")), "a file added later is not seen until the list is refreshed");
        again.refreshLocalModels();
        check(again.localModels().contains(QStringLiteral("added-later.gguf")), "refreshing finds it");
    }
    QFile::remove(QDir(folder).filePath(QStringLiteral("another.GGUF")));
    {
        LiveTranslation gone(root);
        check(gone.localModel().isEmpty(), "a chosen file that was removed falls back to the default");
    }
}

// With the real runtime and a real model file in `root`/live-translation (run by hand: --local-model-e2e <root> <file name>):
// the chosen model is started and translates an on-screen line into Thai. Not part of the automatic run.
void localModelRealChecks(const QString& root, const QString& file) {
    LiveTranslation translation(root);
    translation.setRecognitionSource(LiveTranslation::ScreenText);
    translation.setProvider(LiveTranslation::Local);
    translation.setTargetLanguage(QStringLiteral("th"));
    translation.setLocalModel(file);
    check(translation.localModel() == file && translation.modelInstalled(), "the chosen model file and the runtime are found");
    translation.setPlayback(1, true, false);
    translation.setEnabled(true);
    translation.acceptScreenText(QString(), true, QString());
    translation.acceptScreenText(QStringLiteral("Switch to Auto Playback"), true, QString());
    const bool done = QTest::qWaitFor([&] { return !translation.translated().isEmpty(); }, 90000);
    const QString text = translation.translated();
    std::printf("Translated by %s: %s\n", qPrintable(file), text.toUtf8().constData());
    bool thai = false;
    for (const QChar c : text) thai = thai || (c.unicode() >= 0x0E00 && c.unicode() <= 0x0E7F);
    check(done && thai, "the chosen local model answers in the content field with Thai text");
    translation.setEnabled(false);
}

void localChecks(const QString& root, bool download) {
    LiveTranslation translation(root);
    translation.setRecognitionSource(LiveTranslation::WindowsCaptions);
    translation.setTargetLanguage(QStringLiteral("zh-CN"));
    if (download) {
        translation.downloadModel();
        check(translation.downloading(), "download starts on request");
        translation.cancelModelDownload();
        check(!translation.downloading() && !translation.modelInstalled(), "cancel atomically discards unfinished download");
        const auto begin = std::chrono::steady_clock::now();
        translation.downloadModel();
        check(QTest::qWaitFor([&] { return !translation.downloading(); }, std::chrono::seconds(220))
              && translation.modelInstalled(), "pinned runtime and GGUF downloaded and verified");
        std::printf("Download seconds %.2f (%s)\n",
                    std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count(),
                    qPrintable(translation.status()));
    }
    if (!translation.modelInstalled()) {
        if (!download) check(false, "local model present in isolated fixture directory");
        return;
    }
    translation.setPlayback(1, true, false);
    const auto begin = std::chrono::steady_clock::now();
    translation.setEnabled(true);
    check(QTest::qWaitFor([&] { return !translation.translated().isEmpty(); }, 10000),
          "verified local server translates through the production request path");
    std::printf("Local caption %.2f s (%s) %s\n",
                std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count(),
                qPrintable(translation.status()), qPrintable(translation.translated()));
    translation.setEnabled(false);
    check(translation.caption().isEmpty() && translation.translated().isEmpty(), "disabling clears local captions");
}
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    const auto args = app.arguments();
    if (args.size() == 2 && args.at(1) == QStringLiteral("--read-live-captions")) return fixtureReader();
    if (args.size() == 2 && args.at(1) == QStringLiteral("--asr-worker"))
        return veyra::ui::asr::runWorker(unsigned(std::clamp(qEnvironmentVariableIntValue("VEYRA_TEST_ASR_DECODE_DELAY_MS"), 0, 3000)));
    if (args.size() < 2 || !QDir().mkpath(args.at(1))) return 2;
    if (args.size() == 5 && args[2] == QStringLiteral("--asr-pinned-archive")) {
        const int model = args[4] == QStringLiteral("parakeet") ? veyra::ui::asr::Parakeet : veyra::ui::asr::Whisper;
        pinnedArchiveChecks(args[1], QUrl(args[3]), model);
        return failures ? 1 : 0;
    }
    if (args.size() == 6 && args[2] == QStringLiteral("--asr-stress")) {
        stressChecks(args[1], args[3], std::clamp(args[4].toInt(), 15, 270), std::clamp(args[5].toInt(), 0, 3000));
        return failures ? 1 : 0;
    }
    ocrLanguagePack();
    sentenceChecks();
    speechHypothesisChecks();
    audioTapChecks();
    if (args.contains(QStringLiteral("--asr-fallback"))) {
        fallbackDownloadChecks(args.at(1), args.contains(QStringLiteral("--domestic")),
            args.contains(QStringLiteral("--whisper")) ? veyra::ui::asr::Whisper : veyra::ui::asr::Parakeet);
        return failures ? 1 : 0;
    }
    if (args.contains(QStringLiteral("--asr-download"))) {
        recognitionDownloadChecks(args.at(1), args.contains(QStringLiteral("--whisper")));
        return failures ? 1 : 0;
    }
    if (args.size() == 4 && args[2] == QStringLiteral("--local-model-e2e")) {
        localModelRealChecks(args.at(1), args.at(3));
        return failures ? 1 : 0;
    }
    const auto root = args.at(1);
    screenChecks(QDir(root).filePath(QStringLiteral("screen")));
    secondLineChecks(QDir(root).filePath(QStringLiteral("second-line")));
    enabledAndHideChecks(QDir(root).filePath(QStringLiteral("enabled")));
    answeredChecks(QDir(root).filePath(QStringLiteral("answered")));
    overlayChecks(QDir(root).filePath(QStringLiteral("overlay")));
    localModelChecks(QDir(root).filePath(QStringLiteral("local-model")));
    if (!LiveTranslation::windowsCaptionsSupported()) {
        std::puts("SKIP Live Captions unavailable on this Windows build");
        return failures ? 1 : 0;
    }
    apiChecks(QDir(root).filePath(QStringLiteral("api")));
    apiChecks(QDir(root).filePath(QStringLiteral("api-burst")), "burst");
    apiChecks(QDir(root).filePath(QStringLiteral("api-zh")), "zh");
    QFile settings(QDir(root).filePath(QStringLiteral("api/live-translation.ini")));
    check(settings.open(QIODevice::ReadOnly) && !settings.readAll().contains("fixture-secret"),
          "API key absent from saved preferences");
    if (args.size() == 3) localChecks(QDir(root).filePath(QStringLiteral("local")), args.at(2) == QStringLiteral("--download"));
    return failures ? 1 : 0;
}
