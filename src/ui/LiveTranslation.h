// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "CaptionPresenter.h"
#include "LiveAsr.h"
#include "OcrLanguagePack.h"
#include "LiveSentences.h"
#include "OverlayPresenter.h"
#include <QCache>
#include <QElapsedTimer>
#include <QQueue>
#include <QRectF>
#include <QSettings>
#include <QStringList>
#include <QTimer>
#include <algorithm>
#include <deque>
#include <optional>
#include <set>

namespace veyra::ui {
class LiveTranslation final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool supported READ sourceSupported NOTIFY changed)
    Q_PROPERTY(bool screenTextSupported READ screenTextSupported CONSTANT)
    Q_PROPERTY(int screenRegion READ screenRegion WRITE setScreenRegion NOTIFY changed)
    Q_PROPERTY(QRectF customRegion READ customRegion WRITE setCustomRegion NOTIFY changed)
    Q_PROPERTY(QString screenReading READ screenReading NOTIFY previewChanged)
    Q_PROPERTY(int screenWords READ screenWords NOTIFY previewChanged)
    Q_PROPERTY(bool useGpu READ useGpu WRITE setUseGpu NOTIFY changed)
    Q_PROPERTY(bool windowsCaptionsSupported READ windowsCaptionsSupported CONSTANT)
    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY changed)
    // While the settings dialog is open, the part of the picture that is read (Area to read) is outlined on the video. Never saved.
    Q_PROPERTY(bool regionPreview READ regionPreview WRITE setRegionPreview NOTIFY changed)
    // The capture key (C): one translation of everything on the picture now, drawn over its source. 0 none, 1 reading the picture, 2 showing.
    // Works with the live translation on or off (not while the live one reads the Whole picture).
    Q_PROPERTY(int captureState READ captureState NOTIFY changed)
    Q_PROPERTY(bool captureAvailable READ captureAvailable NOTIFY changed)
    Q_PROPERTY(QString captureStatus READ captureStatus NOTIFY changed)
    // While on, the translated captions are not drawn on the picture (the source text is all there is to see). Toggled by the S key
    // (the "liveSubtitleHide" shortcut) or the switch in the Live translation settings; never saved: a restart shows them, and so does turning the live translation off.
    Q_PROPERTY(bool captionsHidden READ captionsHidden NOTIFY hiddenChanged)
    Q_PROPERTY(int provider READ provider WRITE setProvider NOTIFY changed)
    Q_PROPERTY(int recognitionSource READ recognitionSource WRITE setRecognitionSource NOTIFY changed)
    Q_PROPERTY(int recognitionModel READ recognitionModel WRITE setRecognitionModel NOTIFY changed)
    Q_PROPERTY(int recognitionThreads READ recognitionThreads WRITE setRecognitionThreads NOTIFY changed)
    Q_PROPERTY(int recognitionEffectiveThreads READ recognitionEffectiveThreads NOTIFY changed)
    Q_PROPERTY(QString recognitionStatus READ recognitionStatus NOTIFY changed)
    Q_PROPERTY(QString recognitionDirectory READ recognitionDirectory CONSTANT)
    Q_PROPERTY(QString recognitionInstallLayout READ recognitionInstallLayout NOTIFY changed)
    Q_PROPERTY(bool recognitionInstalled READ recognitionInstalled NOTIFY changed)
    Q_PROPERTY(bool recognitionRuntimeUpdateAvailable READ recognitionRuntimeUpdateAvailable NOTIFY changed)
    Q_PROPERTY(bool recognitionDownloading READ recognitionDownloading NOTIFY changed)
    Q_PROPERTY(double recognitionProgress READ recognitionProgress NOTIFY changed)
    Q_PROPERTY(qint64 recognitionBytes READ recognitionBytes NOTIFY changed)
    Q_PROPERTY(double recognitionRtf READ recognitionRtf NOTIFY changed)
    Q_PROPERTY(double averageTranslationMs READ averageTranslationMs NOTIFY changed)
    Q_PROPERTY(int skippedSentences READ skippedSentences NOTIFY changed)
    Q_PROPERTY(QString sourceLanguage READ sourceLanguage WRITE setSourceLanguage NOTIFY changed)
    Q_PROPERTY(QString targetLanguage READ targetLanguage WRITE setTargetLanguage NOTIFY changed)
    Q_PROPERTY(QObject* ocrPack READ ocrPack CONSTANT) // OcrLanguagePack: the Windows language the screen text source needs
    Q_PROPERTY(bool showOriginal READ showOriginal WRITE setShowOriginal NOTIFY changed)
    Q_PROPERTY(QString apiBase READ apiBase WRITE setApiBase NOTIFY changed)
    Q_PROPERTY(QString apiModel READ apiModel WRITE setApiModel NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QString caption READ caption NOTIFY captionChanged)
    Q_PROPERTY(QString translated READ translated NOTIFY captionChanged)
    Q_PROPERTY(bool modelInstalled READ modelInstalled NOTIFY changed)
    Q_PROPERTY(QString localModel READ localModel WRITE setLocalModel NOTIFY changed)
    Q_PROPERTY(QStringList localModels READ localModels NOTIFY changed)
    Q_PROPERTY(bool downloading READ downloading NOTIFY changed)
    Q_PROPERTY(double downloadProgress READ downloadProgress NOTIFY changed)
    Q_PROPERTY(qint64 downloadBytes READ downloadBytes CONSTANT)
public:
    enum Provider { Local, OpenAi, MyMemory };
    enum Source { VeyraAudio, WindowsCaptions, ScreenText };
    enum ScreenRegion { BottomSubtitles, BottomWide, TopSubtitles, WholePicture, CustomRegion };
    explicit LiveTranslation(const QString& directory, QObject* parent = nullptr);
    ~LiveTranslation() override;
    bool sourceSupported() const;
    static bool screenTextSupported();
    bool screenTextWanted() const { return enabled_ && recognitionSource_ == ScreenText; }
    int screenRegion() const { return screenRegion_; }
    QRectF customRegion() const { return customRegion_; }
    QRectF screenTextRect() const;
    bool regionPreview() const { return regionPreview_; }
    void setRegionPreview(bool value) { if (regionPreview_ == value) return; regionPreview_ = value; emit changed(); }
    // The outline to draw on the picture: valid only while the preview is on, the source is the screen text and a part of the picture is read.
    bool regionFrame(QRectF& out) const {
        if (!regionPreview_ || recognitionSource_ != ScreenText || screenRegion_ == WholePicture) return false;
        out = screenTextRect();
        return true;
    }
    bool screenTextCentered() const;
    QString screenTextLanguage() const;
    int screenTextIntervalMs() const;
    QString screenReading() const { return screenReading_; }
    int screenWords() const { return screenWords_; }
    bool useGpu() const { return useGpu_; }
    static bool windowsCaptionsSupported();
    bool enabled() const { return enabled_; }
    int provider() const { return provider_; }
    int recognitionSource() const { return recognitionSource_; }
    int recognitionModel() const { return recognitionModel_; }
    int recognitionThreads() const { return recognitionThreads_; }
    int recognitionEffectiveThreads() const { return asr_.threads(); }
    QString recognitionStatus() const { return asr_.status(); }
    QString recognitionDirectory() const { return asr_.directory(); }
    QString recognitionInstallLayout() const { return asr_.installLayout(); }
    bool recognitionInstalled() const { return asr_.installed(); }
    bool recognitionRuntimeUpdateAvailable() const { return asr_.runtimeUpdateAvailable(); }
    bool recognitionDownloading() const { return asr_.downloading(); }
    double recognitionProgress() const { return asr_.progress(); }
    qint64 recognitionBytes() const { return asr_.downloadBytes(); }
    double recognitionRtf() const { return asr_.realTimeFactor(); }
    double averageTranslationMs() const { return averageTranslationMs_; }
    int skippedSentences() const { return skippedSentences_; }
    QString sourceLanguage() const;
    QObject* ocrPack() { return &ocrPack_; }
    QString targetLanguage() const { return targetLanguage_; }
    bool showOriginal() const { return showOriginal_; }
    QString apiBase() const { return apiBase_; }
    QString apiModel() const { return apiModel_; }
    QString status() const;
    struct DisplayCaption {
        QString original;
        QString translated;
        QString draft;
    };
    DisplayCaption displayCaption() const;
    // Overlay on source: the translations to draw over their source text on the picture.
    struct OverlayCaption {
        quint64 id = 0;
        QString original;
        QString translated;
        QRectF box;          // fractions (u, v) of the picture the text was read from
        unsigned lines = 1;  // lines of the source text
        double lineHeight = 0; // one line's height, fraction of the picture's height
        bool hasColor = false; // the colour of the source letters, estimated from the picture
        quint32 rgb = 0;       // 0xRRGGBB
    };
    struct ScreenBlockInput {
        quint64 id = 0;
        QString text;
        QRectF box;
        unsigned lines = 1;
        double lineHeight = 0;
        unsigned missedReads = 0;
        qint64 unseenMs = 0;
        qint64 movingLostMs = -1; // a block that was moving and is not found now: ms missing; -1 otherwise
        bool recentlyMoving = false;
        bool pictureChanged = false;
        qint64 followLostMs = -1;
        bool panning = false;
        bool hasColor = false;
        quint32 rgb = 0;
        bool replaced = false;    // another text is where it was
        QStringList passed;       // lines that were there too short to settle, before `text`
        quint64 passedCount = 0;
        quint32 swaps = 0;        // goes up when another text with much the same words took its place
    };
    // The on-screen blocks are translated and drawn over their source only when the user chose
    // that and the source is the screen text (inside whatever Area to read is set); otherwise the
    // caption is the usual one (the preference is not changed).
    bool captionsHidden() const { return captionsHeldHidden_; }
    Q_INVOKABLE void setCaptionsHidden(bool hidden);
    Q_INVOKABLE void toggleCaptionsHidden() { setCaptionsHidden(!captionsHeldHidden_); }
    bool overlayActive() const;
    // Capture translation (the C key): see captureState above.
    int captureState() const { return captureState_; }
    bool captureActive() const { return captureState_ != 0; }
    // Being read or translated, not drawn yet: a turning ring is shown on the picture meanwhile.
    // Where the text the capture translation is working on is (fractions of the picture); empty before the first block was found.
    std::vector<QRectF> captureWorkingBoxes() const;
    // Overlay on source: where the text is that waits for its translation (a wave of dots is drawn there); empty when the overlay is not active.
    std::vector<QRectF> overlayPendingBoxes() const;
    bool captureWorking() const { return captureState_ == 1 || (captureState_ == 2 && !captureShownAt_); }
    // How long the capture translation stays on the picture once it is drawn (its own setting, apart from the live overlay's hold time).
    // The capture key is down: the translation stays on the picture for as long as it is, and goes its display time after the key is let go
    // (a tap: its display time after it is drawn). Set before startCapture() on the press, cleared on the release.
    void setCaptureKeyHeld(bool held);
    bool captureKeyHeld() const { return captureKeyDown_; }
    void setCaptureShowMs(int ms) { captureShowMs_ = std::clamp(ms, 500, 15000); }
    int captureShowMs() const { return captureShowMs_; }
    QString captureStatus() const { return captureStatus_; }
    bool captureAvailable() const;
    // Starts reading and translating the picture now (again, when one is showing); false: not possible now (captureStatus says why).
    Q_INVOKABLE bool startCapture();
    Q_INVOKABLE void cancelCapture();
    // The blocks the second reader found on the whole picture (call while captureActive()); error: the reader failed.
    // `reads`: how many times the reader has read the picture (0: not known): three reads that found the same end the gathering early.
    void acceptCaptureBlocks(const std::vector<ScreenBlockInput>& blocks, const QString& error, quint64 reads = 0);
    std::vector<OverlayCaption> captureCaptions() const;
    // maxBlocks: blocks translated at once (0: no limit)
    // A moving block (a bubble over a running character) that is no longer found goes at once; holdMs only applies to blocks that stood still.
    void setOverlay(bool requested, int holdMs, int maxBlocks = 32);
    int overlayMaxBlocks() const { return overlayMaxBlocks_; }
    void acceptScreenBlocks(const std::vector<ScreenBlockInput>& blocks);
    std::vector<OverlayCaption> overlayCaptions() const;
    QString caption() const { return displayCaption().original; }
    QString translated() const { return displayCaption().translated; }
    bool modelInstalled() const;
    // The local model: "" the audited default (Qwen2.5 1.5B), otherwise the file name of one the user put in the folder.
    QString localModel() const { return localModel_; }
    QStringList localModels() const { return localModels_; }
    void setLocalModel(QString value);
    Q_INVOKABLE void refreshLocalModels();
    Q_INVOKABLE bool openModelDirectory() const;
    bool downloading() const { return assets_.downloads.downloading(); }
    double downloadProgress() const { return double(assets_.downloads.received()) / double(downloadBytes()); }
    qint64 downloadBytes() const { return assets_.downloads.totalBytes(); }

    void setEnabled(bool value);
    void setProvider(int value);
    void setRecognitionSource(int value);
    void setScreenRegion(int value);
    void setCustomRegion(QRectF value);
    void setUseGpu(bool value);
    void acceptScreenText(const QString& text, bool ready, const QString& error,
                          const QString& reading = {}, int words = 0, const QStringList& passed = {}, quint64 passedCount = 0);
    void setRecognitionModel(int value);
    void setRecognitionThreads(int value);
    void setSourceLanguage(QString value);
    void setTargetLanguage(QString value);
    void setShowOriginal(bool value);
    void setApiBase(QString value);
    void setApiModel(QString value);
    Q_INVOKABLE void setApiKey(const QString& value);
    Q_INVOKABLE void openWindowsCaptions();
    Q_INVOKABLE void downloadModel();
    Q_INVOKABLE void cancelModelDownload();
    Q_INVOKABLE void downloadRecognitionModel();
    Q_INVOKABLE bool openRecognitionDirectory() const;
    Q_INVOKABLE void cancelRecognitionDownload() { asr_.cancel(); }
    Q_INVOKABLE void deleteRecognitionModel();
    void setPlayback(quint64 session, bool active, bool discontinuity);
signals:
    void changed();
    void captionChanged();
    void previewChanged();
    void hiddenChanged();
private:
    struct Work {
        quint64 id = 0;
        LiveSentence sentence;
        QStringList context;
        QString cacheKey;
        qint64 screenStart = -1;
        bool overlay = false;
        bool plain = false;     // asked again in other words: the first answer was not a translation
        bool capture = false;   // a block of the capture translation (the C key)
        int phrases = 1;
        std::vector<qint64> wordEnds;
    };
    struct Row {
        quint64 id = 0;
        qint64 until = 0;
        qint64 originalUntil = 0;
        QString original;
        QString translated;
    };

    struct SpeechRow {
        Work work;
        QString translated;
        qint64 readyAt = 0;
    };

    void setStatus(QString status);
    void configureAsr();
    void tick();
    void readCaptions();
    void acceptCaption(const QString& text);
    void acceptScreenLine(const QString& text);
    void stepScreenPresenter();
    void tickOverlay(qint64 now);
    bool resolveOverlayLocally();
    bool resolveLocally(OverlayPresenter<QString>& presenter);
    void dropScreenLine(quint64 id); // its translation will not come
    void followDrawnCapture(const std::vector<ScreenBlockInput>& blocks);
    void tickCapture(qint64 now);
    bool inLiveArea(const QRectF& box) const;
    void finishCapture(const QString& status);
    void tickScreen(qint64 now);
    void serverNotListening(qint64 now);
    bool usingGpu() const { return useGpu_ && !gpuFailed_ && assets_.vulkanRuntimeInstalled(); }
    QString cacheKey(const QString& language, const QString& text) const;
    void addSentences(std::vector<LiveSentence> sentences);
    void displayTranslation(const Work& work, QString translation);
    void resetCaption();
    void cancelRequest();
    void discardHiddenWork();
    void addSpeech(std::vector<LiveSentence> sentences);
    bool resolveSpeech(const Work& work);
    void queueSpeechResult(const Work& work, QString translation);
    void skipSpeech(const Work& work, bool stale);
    void pruneSpeech(qint64 now);
    void advanceSpeech(qint64 now);
    void startLocal();
    void stopLocal();
    void requestTranslation(Work work);
    void receiveTranslation(QNetworkReply* reply, const Work& work);
    void summarize(qint64 now);
    void prune(qint64 now);

    TranslationAssets assets_;
    OcrLanguagePack ocrPack_;
    LiveAsr asr_;
    QSettings settings_;
    QNetworkAccessManager remoteNetwork_, localNetwork_;
    QProcess reader_, server_;
    QTimer timer_;
    QElapsedTimer clock_;
    QNetworkReply* request_ = nullptr;
    HANDLE serverJob_ = nullptr;
    bool enabled_ = false, active_ = false, captionsOpen_ = false, serverFailed_ = false, readerStarted_ = false;
    bool showOriginal_ = true, useGpu_ = true, gpuFailed_ = false;
    QString localModel_;
    QStringList localModels_;
    int screenRegion_ = BottomSubtitles, screenWords_ = 0, screenRetries_ = 0;
    QRectF customRegion_{0.08, 0.70, 0.84, 0.27};
    QString screenPast_; // the reader still reports this line, but later ones were passed on already: it is over
    QString screenCurrent_, screenReading_, screenError_;
    quint64 screenLine_ = 0, screenSequence_ = 0, screenPassed_ = 0;
    std::deque<Work> screenWaiting_; // caption lines to be translated, in the order they were on screen; the first one's request may be out
    qint64 screenStart_ = 0, screenRetryAt_ = 0;
    CaptionPresenter<DisplayCaption> screenPresenter_;
    OverlayPresenter<QString> overlay_;
    bool overlayRequested_ = false;
    OverlayPresenter<QString> capture_;      // the capture translation: its own blocks, apart from the live ones
    int captureState_ = 0;
    QString captureStatus_;
    std::set<quint64> captureIds_;           // the blocks of the picture as it was when the key was pressed (later ones are not translated)
    quint64 captureReads_ = 0;
    int captureSameReads_ = 0; // reads in a row that found the same texts
    QString captureFound_;
    std::vector<OverlayCaption> captureDrawn_; // what is on screen: it does not change with later reads
    bool captureAway_ = false;                 // the picture it was made of is gone (another page) while the key is held
    qint64 captureStartedAt_ = 0, captureGatherAt_ = 0, captureServerUntil_ = 0, captureFailureResetAt_ = 0, captureRetryAt_ = 0, captureStatusClearAt_ = 0, captureShownAt_ = 0, captureStage2At_ = 0;
    int captureShowMs_ = 2500;
    bool captureKeyDown_ = false;
    qint64 captureReleasedAt_ = 0;           // when the key was let go (0: it is down, or was never pressed)
    bool requestIsCapture_ = false;          // the request in flight (request_) is a capture's, not the live translation's
    bool regionPreview_ = false;
    bool captionsHeldHidden_ = false, restoring_ = false;
    int overlayHoldMs_ = 800, overlayMaxBlocks_ = 32;
    qint64 overlayRetryAt_ = 0, overlayFailureResetAt_ = 0;
    int provider_ = Local;
    int recognitionSource_ = VeyraAudio, recognitionModel_ = asr::Parakeet, recognitionThreads_ = 0;
    quint16 serverPort_ = 0;
    quint64 session_ = 0, nextSentence_ = 0, requestSentence_ = 0;
    qint64 requestedAt_ = 0, serverStartedAt_ = 0, lastCaptionReadAt_ = 0, lastSummaryAt_ = 0;
    QByteArray captionBuffer_, serverKey_;
    QString raw_, status_;
    QString sourceLanguage_, targetLanguage_, apiBase_, apiModel_;
    QByteArray apiKey_;
    LiveSentences sentences_;
    QQueue<Work> queue_;
    std::deque<Row> rows_;
    std::deque<SpeechRow> speechReady_;
    std::optional<SpeechRow> speechShown_;
    std::optional<Work> speechRequest_;
    QString speechDraft_;
    qint64 speechSwapAt_ = 0, speechBurstSwapAt_ = 0, speechHideAt_ = 0, draftHideAt_ = 0;
    QStringList context_;
    QCache<QString, QString> cache_{200};
    std::vector<qint64> requestTimes_, displayDelays_, spokenDelays_;
    int sentenceCount_ = 0, requestedCount_ = 0, cacheHits_ = 0, stale_ = 0, hidden_ = 0, failures_ = 0;
    int skippedSentences_ = 0;
    int earlySentences_ = 0, displayedSentences_ = 0;
    double averageTranslationMs_ = 0.0;
};
}
