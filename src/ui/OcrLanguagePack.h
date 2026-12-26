#pragma once

#include <QObject>
#include <QString>
#include <QWinEventNotifier>

namespace veyra::ui {
// The Windows text recognition (OCR) language the on-screen text reader needs for the source language: whether this PC has it, and
// installing it (DISM, with Windows' own administrator prompt; Windows downloads it from Microsoft).
class OcrLanguagePack final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool missing READ missing NOTIFY changed)         // Windows cannot read the source language
    Q_PROPERTY(bool installable READ installable NOTIFY changed) // Windows offers a pack for it
    Q_PROPERTY(bool japaneseMissing READ japaneseMissing NOTIFY changed)
    Q_PROPERTY(int state READ state NOTIFY changed)
    Q_PROPERTY(QString errorCode READ errorCode NOTIFY changed)
    Q_PROPERTY(QString command READ command NOTIFY changed)      // the same by hand, for an administrator PowerShell
public:
    enum State { Idle, Installing, Failed, RestartNeeded };
    Q_ENUM(State)
    explicit OcrLanguagePack(QObject* parent = nullptr);
    ~OcrLanguagePack() override;

    bool missing() const { return missing_; }
    bool installable() const { return !capability(language_).isEmpty(); }
    bool japaneseMissing() const { return japaneseMissing_; }
    int state() const { return state_; }
    QString errorCode() const { return errorCode_; }
    QString command() const;
    void setLanguage(const QString& language);
    // Asks Windows again (the user may have added the language in Settings meanwhile).
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void install();
    Q_INVOKABLE void copyCommand() const;
    Q_INVOKABLE bool openWindowsSettings() const;

    // "Language.OCR~~~ja-JP~0.0.1.0"; empty when Windows has no such pack (Thai, Vietnamese).
    static QString capability(const QString& language);
    // What the installer's exit code means.
    static State outcome(quint32 exitCode, bool installed);
signals:
    void changed();
private:
    void finished();
    QString language_, installing_, errorCode_;
    bool missing_ = false, japaneseMissing_ = false;
    State state_ = Idle;
    QWinEventNotifier process_;
};
}
