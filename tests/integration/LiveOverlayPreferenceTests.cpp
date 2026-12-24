#include "veyra/Log.h"
#include "veyra/engine/EngineController.h"
#include "veyra/ui/QmlPlayerBridge.h"
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <memory>

namespace {
int failures = 0;
void check(bool condition, const char* message) {
    if (!condition) ++failures;
    std::printf("%s: %s\n", condition ? "PASS" : "FAIL", message);
}
QJsonObject readPrefs(const QString& directory) {
    QFile file(directory + "/qml-preferences.v1.json");
    if (!file.open(QIODevice::ReadOnly)) return {};
    return QJsonDocument::fromJson(file.readAll()).object();
}
}

// Live translation "Overlay on source": the new third value of liveSubtitlePosition and the
// overlay preferences keep their ranges and survive a restart; the old values keep working.
int main(int argc, char** argv) {
    QApplication app(argc, argv);
    if (argc != 2) return 2;
    const QString root = app.arguments().at(1);
    if (!QDir::isAbsolutePath(root) || QFile::exists(root) || !QDir().mkpath(root)) return 2;
    const QString profile = root + "/profile";
    if (!veyra::Logger::instance().openFile((root + "/bridge.log").toStdWString(), false)) return 2;
    auto engine = std::make_unique<veyra::engine::EngineController>();
    auto makeBridge = [&] {
        return std::make_unique<veyra::ui::QmlPlayerBridge>(*engine, std::filesystem::path(profile.toStdWString()));
    };
    const auto key = [](const char* name) { return QString::fromLatin1(name); };
    {
        auto bridge = makeBridge();
        check(bridge->setPreference(key("liveSubtitlePosition"), 0) && bridge->setPreference(key("liveSubtitlePosition"), 1),
              "Auto and Custom position (the old values) are still accepted");
        check(bridge->setPreference(key("liveSubtitlePosition"), 2), "Overlay on source (2) is accepted");
        check(!bridge->setPreference(key("liveSubtitlePosition"), 3) && !bridge->setPreference(key("liveSubtitlePosition"), -1),
              "values outside 0..2 are refused");
        check(bridge->preferences().value(key("liveSubtitlePosition")).toInt() == 2, "a refused value leaves the stored one");
        check(bridge->setPreference(key("liveSubtitleX"), 30) && bridge->setPreference(key("liveSubtitleY"), 70),
              "Custom position coordinates are untouched");
        check(bridge->setPreference(key("liveOverlayBackground"), 0) && bridge->setPreference(key("liveOverlayBackground"), 1) &&
              bridge->setPreference(key("liveOverlayBackground"), 2) && bridge->setPreference(key("liveOverlayBackground"), 3) && !bridge->setPreference(key("liveOverlayBackground"), 4) &&
              !bridge->setPreference(key("liveOverlayBackground"), -1), "background: text only, blur, black box");
        check(bridge->setPreference(key("liveOverlayBackgroundOpacity"), 0) && bridge->setPreference(key("liveOverlayBackgroundOpacity"), 100) &&
              bridge->setPreference(key("liveOverlayBackgroundOpacity"), 85) && !bridge->setPreference(key("liveOverlayBackgroundOpacity"), 101) &&
              !bridge->setPreference(key("liveOverlayBackgroundOpacity"), -5), "opacity 0..100");
        check(bridge->setPreference(key("liveOverlayBlurStrength"), 10) && bridge->setPreference(key("liveOverlayBlurStrength"), 100) &&
              bridge->setPreference(key("liveOverlayBlurStrength"), 50) && !bridge->setPreference(key("liveOverlayBlurStrength"), 9) &&
              !bridge->setPreference(key("liveOverlayBlurStrength"), 101), "blur strength 10..100");
        check(bridge->setPreference(key("liveSubtitleOutline"), -1) && bridge->setPreference(key("liveSubtitleOutline"), 0) && bridge->setPreference(key("liveSubtitleOutline"), 8) &&
              !bridge->setPreference(key("liveSubtitleOutline"), 9) && !bridge->setPreference(key("liveSubtitleOutline"), -2), "text outline -1 (usual), 0..8");
        check(bridge->setPreference(key("liveSubtitleOutlineColor"), 0) && bridge->setPreference(key("liveSubtitleOutlineColor"), 2) && !bridge->setPreference(key("liveSubtitleOutlineColor"), 3) &&
              bridge->setPreference(key("liveSubtitleOutlineColor"), -1) && !bridge->setPreference(key("liveSubtitleOutlineColor"), -2) &&
              bridge->setPreference(key("liveSubtitleSourceColor"), true) && bridge->preferences().value(key("liveSubtitleSourceColor")).toBool() &&
              bridge->setPreference(key("liveSubtitleSourceColor"), false), "outline colour -1 (usual), 0..2 (black, white, auto) and use-source-colour");
        check(bridge->setPreference(key("liveOverlayOcrDetail"), 0) && bridge->setPreference(key("liveOverlayOcrDetail"), 2) &&
              bridge->setPreference(key("liveOverlayOcrDetail"), 1) && !bridge->setPreference(key("liveOverlayOcrDetail"), 3) &&
              !bridge->setPreference(key("liveOverlayOcrDetail"), -1), "OCR detail 0, 1 or 2");
        check(bridge->setPreference(key("liveOverlayFollow"), false) && bridge->preferences().value(key("liveOverlayFollow")).toBool() == false &&
              bridge->setPreference(key("liveOverlayFollow"), true) && bridge->preferences().value(key("liveOverlayFollow")).toBool(), "follow moving text is a switch");
        check(bridge->setPreference(key("liveOverlayFontMode"), 0) && bridge->setPreference(key("liveOverlayFontMode"), 1) &&
              !bridge->setPreference(key("liveOverlayFontMode"), 2), "font mode 0 or 1");
        check(bridge->setPreference(key("liveOverlayMaxBlocks"), 6) && bridge->setPreference(key("liveOverlayMaxBlocks"), 16) &&
              bridge->setPreference(key("liveOverlayMaxBlocks"), 32) && bridge->setPreference(key("liveOverlayMaxBlocks"), 0) &&
              !bridge->setPreference(key("liveOverlayMaxBlocks"), 10) && !bridge->setPreference(key("liveOverlayMaxBlocks"), 33) &&
              !bridge->setPreference(key("liveOverlayMaxBlocks"), -1), "max blocks: 6, 16, 32 or 0 (no limit)");
        check(bridge->setPreference(key("liveOverlayHoldSeconds"), 0.0) && bridge->setPreference(key("liveOverlayHoldSeconds"), 5.0) &&
              bridge->setPreference(key("liveOverlayHoldSeconds"), 0.8), "hold time 0..5 seconds");
        check(!bridge->setPreference(key("liveOverlayHoldSeconds"), 5.1) && !bridge->setPreference(key("liveOverlayHoldSeconds"), -0.1) &&
              !bridge->setPreference(key("liveOverlayHoldSeconds"), std::numeric_limits<double>::quiet_NaN()) &&
              !bridge->setPreference(key("liveOverlayHoldSeconds"), QStringLiteral("long")), "hold time outside 0..5 or not a number is refused");
        check(bridge->setPreference(key("liveOverlayHoldSeconds"), 1.26) &&
              std::abs(bridge->preferences().value(key("liveOverlayHoldSeconds")).toDouble() - 1.3) < 1e-9, "hold time moves in steps of 0.1");
        check(bridge->setPreference(key("liveOverlayHoldSeconds"), 2.5), "a hold time is stored");
        check(bridge->setPreference(key("captureShowSeconds"), 0.5) && bridge->setPreference(key("captureShowSeconds"), 15.0) &&
              !bridge->setPreference(key("captureShowSeconds"), 0.4) && !bridge->setPreference(key("captureShowSeconds"), 15.5) &&
              !bridge->setPreference(key("captureShowSeconds"), std::numeric_limits<double>::quiet_NaN()) &&
              bridge->setPreference(key("captureShowSeconds"), 3.3) && std::abs(bridge->preferences().value(key("captureShowSeconds")).toDouble() - 3.5) < 1e-9,
              "capture translation time 0.5..15 s in steps of 0.5, apart from the live hold time");
        check(bridge->setPreference(key("captureShowSeconds"), 4.0), "a capture translation time is stored");
        check(bridge->setPreference(key("liveOverlayOcrDetail"), 2) && bridge->setPreference(key("liveOverlayFollow"), false), "OCR detail and follow are stored");
        check(bridge->setPreference(key("liveOverlayBackground"), 2) && bridge->setPreference(key("liveOverlayBackgroundOpacity"), 60) &&
              bridge->setPreference(key("liveOverlayFontMode"), 1), "overlay choices are stored");
    }
    {
        auto bridge = makeBridge();
        const auto stored = bridge->preferences();
        check(stored.value(key("liveSubtitlePosition")).toInt() == 2 && stored.value(key("liveOverlayBackground")).toInt() == 2 &&
              stored.value(key("liveOverlayBackgroundOpacity")).toInt() == 60 && stored.value(key("liveOverlayFontMode")).toInt() == 1 &&
              std::abs(stored.value(key("liveOverlayHoldSeconds")).toDouble() - 2.5) < 1e-9 && std::abs(stored.value(key("captureShowSeconds")).toDouble() - 4.0) < 1e-9 &&
              stored.value(key("liveOverlayOcrDetail")).toInt() == 2 && stored.value(key("liveOverlayFollow")).toBool() == false, "the choices survive a restart");
        const auto file = readPrefs(profile);
        check(file.value(key("liveSubtitlePosition")).toInt() == 2 && std::abs(file.value(key("liveOverlayHoldSeconds")).toDouble() - 2.5) < 1e-9,
              "and are in the preference file");
        check(bridge->setPreference(key("liveSubtitlePosition"), 1) && bridge->preferences().value(key("liveSubtitlePosition")).toInt() == 1,
              "going back to Custom position works");
    }
    return failures ? 1 : 0;
}
