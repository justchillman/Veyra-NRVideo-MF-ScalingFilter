#include "veyra/ui/UpdateChecker.h"
#include <QCoreApplication>
#include <QDesktopServices>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QVersionNumber>
#include <QDebug>

namespace veyra::ui {
namespace {
constexpr qsizetype maxBody = 128 * 1024;
// Releases of this fork are tagged vX.Y.Z-mf.N: N is compared as a fourth number, so mf.10 is newer than mf.9.
// A tag must match exactly; the installed version may carry a test suffix (2.2.6-mf.4-test) or no mf part (mf.0).
QVersionNumber versionNumber(const QString& text, bool local) {
    static const QRegularExpression released(QStringLiteral("\\Av([0-9]+\\.[0-9]+\\.[0-9]+)-mf\\.([0-9]{1,6})\\z"));
    static const QRegularExpression installed(QStringLiteral(
        "\\Av?([0-9]+\\.[0-9]+\\.[0-9]+)(?:\\.0)?(?:-mf\\.([0-9]{1,6}))?(?:-[A-Za-z0-9.-]+)?\\z"));
    const auto match = (local ? installed : released).match(text);
    const auto base = match.hasMatch() ? QVersionNumber::fromString(match.captured(1)) : QVersionNumber{};
    if (base.segmentCount() != 3) return {};
    return {base.majorVersion(), base.minorVersion(), base.microVersion(), match.captured(2).toInt()};
}
}
UpdateChecker::UpdateChecker(QString currentVersion, QObject* parent, QUrl endpoint, int timeoutMs, bool portableInstall)
    : QObject(parent), currentVersion_(std::move(currentVersion)), endpoint_(std::move(endpoint)), timeoutMs_(timeoutMs),
      portable_(currentVersion_, nullptr, portableInstall) {
    connect(this, &UpdateChecker::releaseChanged, &portable_, [this] { portable_.selectRelease(latestVersion_); });
    connect(&portable_, &PortableUpdate::notice, this, &UpdateChecker::notice);
    deadline_.setSingleShot(true);
    connect(&deadline_, &QTimer::timeout, this, [this] {
        if (reply_) { failure_ = QStringLiteral("timeout"); reply_->abort(); }
    });
}
UpdateChecker::~UpdateChecker() {
    deadline_.stop();
    if (reply_) {
        reply_->disconnect(this);
        reply_->abort();
    }
}
void UpdateChecker::startAutomaticCheck() {
    if (currentVersion_.endsWith(QLatin1String("-RadioSub")) || currentVersion_.contains(QLatin1String("-GameSub-"))) return;
    if (automaticScheduled_ || QCoreApplication::arguments().contains(QStringLiteral("--portable-update-probe"))) return;
    automaticScheduled_ = true;
    QTimer::singleShot(2500, this, [this] {
        // A manual check made during startup already fulfils this run's check.
        if (!checking() && !manual_) check(false);
    });
}
void UpdateChecker::check(bool manual) {
    // A private player must not be replaced by an official update without GameSub.
    if (currentVersion_.endsWith(QLatin1String("-RadioSub")) || currentVersion_.contains(QLatin1String("-GameSub-"))) return;
    if (checking()) { manual_ = manual_ || manual; return; }
    manual_ = manual;
    request();
    emit checkingChanged();
}
void UpdateChecker::request() {
    body_.clear(); failure_.clear();
    QNetworkRequest request(endpoint_);
    request.setRawHeader("Accept", "application/vnd.github+json");
    request.setRawHeader("User-Agent", "Veyra-Update-Check");
    request.setRawHeader("X-GitHub-Api-Version", "2022-11-28");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setMaximumRedirectsAllowed(3);
    request.setTransferTimeout(timeoutMs_);
    reply_ = network_.get(request);
    qInfo().noquote() << "[update-check-start]" << (manual_ ? "manual" : "automatic") << endpoint_.host();
    reply_->setReadBufferSize(maxBody + 1);
    connect(reply_, &QIODevice::readyRead, this, [this] {
        body_ += reply_->read(maxBody + 1 - body_.size());
        if (body_.size() > maxBody) { failure_ = QStringLiteral("response-too-large"); reply_->abort(); }
    });
    connect(reply_, &QNetworkReply::finished, this, &UpdateChecker::finish);
    deadline_.start(timeoutMs_);
}
void UpdateChecker::finish() {
    deadline_.stop();
    auto* reply = reply_;
    if (reply->isOpen()) body_ += reply->read(maxBody + 1 - body_.size());
    if (body_.size() > maxBody) failure_ = QStringLiteral("response-too-large");
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (failure_.isEmpty() && (reply->error() != QNetworkReply::NoError || status != 200))
        failure_ = QStringLiteral("http-%1-network-%2").arg(status).arg(int(reply->error()));
    reply_ = nullptr;
    reply->deleteLater();
    QString result;
    if (failure_.isEmpty()) {
        QJsonParseError error;
        const auto document = QJsonDocument::fromJson(body_, &error);
        const auto obj = document.object();
        const auto tag = obj.value(QStringLiteral("tag_name")).toString();
        const auto remote = versionNumber(tag, false), local = versionNumber(currentVersion_, true);
        const QUrl url(obj.value(QStringLiteral("html_url")).toString());
        const bool validUrl = url.scheme() == QStringLiteral("https") && url.host() == QStringLiteral("github.com")
            && url.userInfo().isEmpty() && url.port(-1) == -1 && !url.hasQuery() && !url.hasFragment()
            && url.path() == QStringLiteral("/justchillman/Veyra-NRVideo-MF-ScalingFilter/releases/tag/") + tag;
        if (error.error != QJsonParseError::NoError || !document.isObject()
            || !obj.value(QStringLiteral("draft")).isBool() || obj.value(QStringLiteral("draft")).toBool()
            || !obj.value(QStringLiteral("prerelease")).isBool() || obj.value(QStringLiteral("prerelease")).toBool()
            || local.isNull() || remote.isNull() || !validUrl) {
            failure_ = QStringLiteral("invalid-release");
        } else if (QVersionNumber::compare(remote, local) > 0) {
            latestVersion_ = tag.sliced(1); releaseUrl_ = url;
            emit releaseChanged();
            emit updateAvailable(latestVersion_);
            result = QStringLiteral("available");
        } else {
            latestVersion_.clear(); releaseUrl_.clear(); emit releaseChanged();
            if (manual_) emit notice(tr("当前已是最新版本"), false);
            result = QStringLiteral("current");
        }
    }
    if (!failure_.isEmpty()) {
        if (manual_) emit notice(tr("检查更新失败，请检查网络后重试"), true);
        result = failure_;
    }
    body_.clear();
    qInfo().noquote() << "[update-check]" << result;
    emit checkingChanged();
    emit completed(result);
}
void UpdateChecker::openRelease() {
    if (!releaseUrl_.isEmpty()) QDesktopServices::openUrl(releaseUrl_);
}
}
