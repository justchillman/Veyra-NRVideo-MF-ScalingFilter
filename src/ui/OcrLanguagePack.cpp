#include "OcrLanguagePack.h"
#include "veyra/engine/ScreenTextCapture.h"
#include "veyra/Log.h"

#include <QClipboard>
#include <QDesktopServices>
#include <QGuiApplication>
#include <QLocale>
#include <QUrl>
#include <format>
#include <windows.h>
#include <shellapi.h>

namespace veyra::ui {
namespace {
bool installedInWindows(const QString& language) { return engine::screenTextLanguageInstalled(language.toStdWString()); }
}

OcrLanguagePack::OcrLanguagePack(QObject* parent) : QObject(parent) {
    process_.setEnabled(false);
    connect(&process_, &QWinEventNotifier::activated, this, [this](HANDLE) { finished(); });
}

OcrLanguagePack::~OcrLanguagePack() {
    // An installation that is running goes on by itself; Windows finishes it.
    process_.setEnabled(false);
    if (process_.handle()) CloseHandle(process_.handle());
}

QString OcrLanguagePack::capability(const QString& language) {
    static constexpr std::pair<const char*, const char*> packs[] = {
        {"ja", "ja-JP"}, {"ko", "ko-KR"}, {"zh-CN", "zh-CN"}, {"zh-TW", "zh-TW"}, {"en", "en-US"}, {"fr", "fr-FR"}, {"de", "de-DE"},
        {"es", "es-ES"}, {"pt-BR", "pt-BR"}, {"ru", "ru-RU"}, {"tr", "tr-TR"}, {"it", "it-IT"}, {"ar", "ar-SA"}};
    for (const auto& [code, tag] : packs)
        if (language == QLatin1String(code)) return QStringLiteral("Language.OCR~~~%1~0.0.1.0").arg(QLatin1String(tag));
    return {};
}

OcrLanguagePack::State OcrLanguagePack::outcome(quint32 exitCode, bool installed) {
    if (installed) return Idle;
    // (done, but Windows wants a restart, or does not offer the language to a running program yet)
    return exitCode == ERROR_SUCCESS || exitCode == ERROR_SUCCESS_REBOOT_REQUIRED ? RestartNeeded : Failed;
}

QString OcrLanguagePack::command() const {
    const auto name = capability(language_);
    return name.isEmpty() ? QString{} : QStringLiteral("Add-WindowsCapability -Online -Name \"%1\"").arg(name);
}

void OcrLanguagePack::setLanguage(const QString& language) {
    const auto value = language.isEmpty() ? QStringLiteral("en") : language;
    if (language_ == value) return;
    language_ = value;
    if (state_ != Installing) { state_ = Idle; errorCode_.clear(); }
    missing_ = false; // (not known until refresh(): Windows is not asked while the program starts)
    emit changed();
}

void OcrLanguagePack::refresh() {
    const bool missing = !language_.isEmpty() && !installedInWindows(language_);
    const bool japanese = !installedInWindows(QStringLiteral("ja"));
    const bool settled = !missing && (state_ == Failed || state_ == RestartNeeded);
    if (settled) { state_ = Idle; errorCode_.clear(); }
    if (missing == missing_ && japanese == japaneseMissing_ && !settled) return;
    missing_ = missing;
    japaneseMissing_ = japanese;
    emit changed();
}

void OcrLanguagePack::install() {
    const auto name = capability(language_);
    if (state_ == Installing || name.isEmpty()) return;
    wchar_t system[MAX_PATH]{};
    const UINT length = GetSystemDirectoryW(system, MAX_PATH);
    if (!length || length >= MAX_PATH) return;
    const std::wstring dism = std::wstring(system) + L"\\dism.exe";
    const std::wstring arguments = L"/Online /Add-Capability /NoRestart /Quiet /CapabilityName:" + name.toStdWString();
    SHELLEXECUTEINFOW request{};
    request.cbSize = sizeof(request);
    request.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    request.lpVerb = L"runas"; // Windows asks the user
    request.lpFile = dism.c_str();
    request.lpParameters = arguments.c_str();
    request.nShow = SW_HIDE;
    errorCode_.clear();
    if (!ShellExecuteExW(&request) || !request.hProcess) {
        const DWORD error = GetLastError();
        log::warn("screen-text", std::format("OCR language install not started error={}", error));
        state_ = error == ERROR_CANCELLED ? Idle : Failed; // (the user said no: nothing went wrong)
        if (state_ == Failed) errorCode_ = QString::number(error);
        emit changed();
        return;
    }
    log::info("screen-text", std::format("OCR language install started {}", name.toStdString()));
    installing_ = language_;
    state_ = Installing;
    process_.setHandle(request.hProcess);
    process_.setEnabled(true);
    emit changed();
}

void OcrLanguagePack::finished() {
    process_.setEnabled(false);
    DWORD code = ERROR_GEN_FAILURE;
    GetExitCodeProcess(process_.handle(), &code);
    CloseHandle(process_.handle());
    process_.setHandle(nullptr);
    const bool installed = installedInWindows(installing_);
    log::info("screen-text", std::format("OCR language install finished code=0x{:08X} available={}", uint32_t(code), installed));
    state_ = outcome(code, installed);
    // (another source language was picked meanwhile: what came of the first one is not its state)
    if (installing_ != language_) state_ = Idle;
    errorCode_ = state_ == Failed ? QStringLiteral("0x%1").arg(uint(code), 8, 16, QLatin1Char('0')) : QString{};
    refresh();
    emit changed();
}

void OcrLanguagePack::copyCommand() const {
    if (auto* clipboard = QGuiApplication::clipboard()) clipboard->setText(command());
}

bool OcrLanguagePack::openWindowsSettings() const {
    return QDesktopServices::openUrl(QUrl(QStringLiteral("ms-settings:regionlanguage")));
}
}
