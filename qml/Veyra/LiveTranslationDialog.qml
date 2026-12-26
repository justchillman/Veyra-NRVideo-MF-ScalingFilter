import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

DialogLayer {
    movable: true // dragged by its title bar: the picture can be looked at while the area to read is set
    id: root
    objectName: "live-translation-dialog"
    key: "translation"
    title: qsTr("实时翻译")
    glyph: "type"
    dialogWidth: 580
    actions: root.supported
        ? [{ label: qsTr("字幕样式") }, { label: qsTr("完成"), primary: true }]
        : [{ label: qsTr("完成"), primary: true }]
    onActionTriggered: label => {
        if (label !== qsTr("字幕样式")) {
            dialogHost.close()
            return
        }
        bodyViewport.contentY = Math.min(styleSection.y,
            Math.max(0, bodyViewport.contentHeight - bodyViewport.height))
    }

    readonly property var translation: veyra.liveTranslation || null
    readonly property bool supported: translation !== null && translation.supported
    readonly property int provider: translation ? translation.provider : 0
    readonly property int source: translation ? translation.recognitionSource : 0
    readonly property bool screenSource: source === 2
    readonly property int region: translation ? translation.screenRegion : 0
    // The area to read is outlined on the picture while this dialog is open (Area to read other than Whole picture).
    // Set by hand, not with a Binding: the dialog is created and destroyed by a Loader, and a destroyed Binding left the outline on the picture.
    function syncRegionPreview(on) { if (root.translation) root.translation.regionPreview = on }
    onShownChanged: { syncRegionPreview(shown); if (shown && ocrPack) ocrPack.refresh() }
    Component.onCompleted: { syncRegionPreview(shown); if (ocrPack) ocrPack.refresh() }
    Component.onDestruction: syncRegionPreview(false)
    readonly property rect customRegion: translation ? translation.customRegion : Qt.rect(0.08, 0.70, 0.84, 0.27)

    // Text on the picture is read by Windows, which needs the OCR language of the source text (state: 0 idle, 1 installing, 2 failed, 3 restart).
    readonly property var ocrPack: translation && translation.ocrPack ? translation.ocrPack : null
    readonly property bool packNeeded: screenSource && ocrPack !== null && ocrPack.missing && ocrPack.installable
    readonly property int packState: ocrPack ? ocrPack.state : 0
    readonly property string sourceLanguageName: languageLabel(languages, translation && translation.sourceLanguage ? translation.sourceLanguage : "en")
    function askForPack() {
        if (!ocrPack) return
        ocrPack.refresh()
        if (packNeeded && packState !== 1) packPopup.offer()
    }
    onPackStateChanged: if (packNeeded && packState === 2) packPopup.explain()
    // (the user may be adding the language in Windows Settings)
    Timer { interval: 3000; repeat: true; running: root.shown && root.packNeeded; onTriggered: root.ocrPack.refresh() }
    property VConfirm packPopup: VConfirm {
        parent: root.dialogHost
        objectName: "ocr-pack-popup"
        cardWidth: 600
        property bool manual: false
        function offer() { manual = false; open() }
        function explain() { manual = true; open() }
        title: manual ? qsTr("手动安装%1文字识别包").arg(root.sourceLanguageName) : qsTr("需要安装%1文字识别包").arg(root.sourceLanguageName)
        text: manual
            ? (root.packState === 2 && root.ocrPack.errorCode.length ? qsTr("自动安装没有成功（错误 %1）。").arg(root.ocrPack.errorCode) + "\n\n" : "")
              + qsTr("方法一：打开 Windows 设置 → 时间和语言 → 语言和区域 → 添加语言，选择%1并安装。").arg(root.sourceLanguageName) + "\n\n"
              + qsTr("方法二：以管理员身份打开 PowerShell，运行下面的命令：") + "\n" + (root.ocrPack ? root.ocrPack.command : "") + "\n\n"
              + qsTr("如果提示找不到源文件（0x800f081f），请重启电脑后再试一次；仍然失败时，先运行 DISM /Online /Cleanup-Image /RestoreHealth。")
            : qsTr("Veyra 用 Windows 文字识别读取画面上的文字，这台电脑还没有%1的识别包。").arg(root.sourceLanguageName) + "\n\n"
              + qsTr("点击“安装”后 Windows 会请求管理员权限，并从 Microsoft 下载安装，通常需要几分钟。安装期间可以继续使用 Veyra。")
        rejectText: manual ? qsTr("关闭") : qsTr("稍后")
        acceptText: manual ? qsTr("打开 Windows 设置") : qsTr("安装")
        onAccepted: { if (manual) root.ocrPack.openWindowsSettings(); else root.ocrPack.install() }
        VButton {
            objectName: "ocr-pack-copy"
            visible: root.packPopup.manual
            text: qsTr("复制命令")
            onClicked: root.ocrPack.copyCommand()
        }
    }

    readonly property bool useVeyraAudio: translation !== null && translation.recognitionSource === 0
    readonly property bool englishOnly: useVeyraAudio && translation.recognitionModel === 0
    property bool showRecognitionFiles: false
    property bool recognitionDirectoryOpenFailed: false
    readonly property var recognitionSources: [
        {id: "0", label: qsTr("Veyra 音频")},
        {id: "1", label: qsTr("Windows 实时字幕（旧方式）"), disabled: !translation || !translation.windowsCaptionsSupported},
        {id: "2", label: qsTr("画面文字（采集卡 / PS5 字幕）"), disabled: !translation || !translation.screenTextSupported}
    ]
    readonly property var recognitionModels: [
        {id: "0", label: qsTr("Parakeet TDT · 英语")},
        {id: "1", label: qsTr("Whisper Turbo · 多语言")}
    ]
    readonly property var recognitionThreadOptions: [
        {id: "0", label: qsTr("自动")}, {id: "1", label: "1"}, {id: "2", label: "2"}, {id: "3", label: "3"},
        {id: "4", label: "4"}, {id: "5", label: "5"}, {id: "6", label: "6"}, {id: "7", label: "7"}, {id: "8", label: "8"}
    ]
    readonly property var subtitleLineOptions: [{id: "1", label: "1"}, {id: "2", label: "2"}, {id: "3", label: "3"}]
    readonly property int subtitleSize: veyra.preferences.liveSubtitleSize || veyra.preferences.subtitleSize || 22
    readonly property color subtitleColor: veyra.preferences.liveSubtitleColor || "#ffffff"
    // -1 (or never chosen): the usual one of the chosen way of showing (Overlay on source: no shadow, outline colour Auto)
    readonly property real subtitleShadow: (veyra.preferences.liveSubtitleShadow ?? -1) >= 0
        ? veyra.preferences.liveSubtitleShadow : overlayChosen ? 0 : ((veyra.preferences.subtitleOutline ?? 2) > 0 ? 1.8 : 0)
    readonly property real subtitleOutline: (veyra.preferences.liveSubtitleOutline ?? -1) >= 0 ? veyra.preferences.liveSubtitleOutline : 1
    readonly property int outlineColor: (veyra.preferences.liveSubtitleOutlineColor ?? -1) >= 0
        ? veyra.preferences.liveSubtitleOutlineColor : overlayChosen ? 2 : 0
    readonly property int subtitleLines: Math.min(3, Math.max(1,
        veyra.preferences.liveSubtitleLines || (veyra.preferences.subtitleLines ?? 2)))
    property bool editingColor: false
    readonly property int positionMode: veyra.preferences.liveSubtitlePosition ?? 0
    readonly property int positionX: veyra.preferences.liveSubtitleX ?? 50
    readonly property int positionY: veyra.preferences.liveSubtitleY ?? 20
    // "Overlay on source" needs the on-screen text source (it works inside any Area to read); it is never forced
    // into the saved choice: when the source is another one the caption is drawn as Auto and the dialog says so.
    readonly property bool overlayAvailable: screenSource
    readonly property bool overlayChosen: positionMode === 2
    readonly property bool overlayOn: overlayChosen && overlayAvailable
    readonly property int overlayBackground: veyra.preferences.liveOverlayBackground ?? 3
    readonly property int overlayOpacity: veyra.preferences.liveOverlayBackgroundOpacity ?? 85
    readonly property int overlayFontMode: veyra.preferences.liveOverlayFontMode ?? 1
    readonly property int overlayMaxBlocks: veyra.preferences.liveOverlayMaxBlocks ?? 0
    readonly property real captureShow: veyra.preferences.captureShowSeconds ?? 2.5
    readonly property real overlayHold: veyra.preferences.liveOverlayHoldSeconds ?? 0
    readonly property var positionOptions: [{id:"0",label:qsTr("自动")},{id:"1",label:qsTr("自定义位置")},
        {id:"2",label:qsTr("覆盖在原文上"),disabled:!overlayAvailable}]
    readonly property var localModelOptions: [{id: "", label: qsTr("Qwen2.5 1.5B（内置）")}].concat(
        (translation && translation.localModels ? translation.localModels : []).map(name => ({id: name, label: name.replace(/\.gguf$/i, "")})))
    readonly property var overlayBlockOptions: [{id:"6",label:"6"},{id:"16",label:"16"},{id:"32",label:"32"},{id:"0",label:qsTr("不限")}]
    readonly property var overlayOcrOptions: [{id:"0",label:qsTr("快速")},{id:"1",label:qsTr("均衡")},{id:"2",label:qsTr("高精度")}]
    readonly property var outlineColorOptions: [{id:"0",label:qsTr("黑色")},{id:"1",label:qsTr("白色")},{id:"2",label:qsTr("自动（与文字反差）")}]
    readonly property var overlayFontOptions: [{id:"0",label:qsTr("与字号设置相同")},{id:"1",label:qsTr("跟随原文大小")}]
    readonly property int overlayBlurStrength: veyra.preferences.liveOverlayBlurStrength ?? 50
    readonly property var overlayBackgroundOptions: [{id:"0",label:qsTr("仅文字")},{id:"1",label:qsTr("模糊")},{id:"3",label:qsTr("涂抹")},{id:"2",label:qsTr("黑色底框")}]
    function setChannel(channel, value) {
        const rgb = [subtitleColor.r, subtitleColor.g, subtitleColor.b]
        rgb[channel] = Math.round(value) / 255
        veyra.setPreference("liveSubtitleColor", Qt.rgba(rgb[0], rgb[1], rgb[2], 1).toString())
    }
    readonly property var regions: [
        {id: "0", label: qsTr("底部字幕")},
        {id: "1", label: qsTr("底部整行")},
        {id: "2", label: qsTr("顶部字幕")},
        {id: "3", label: qsTr("整个画面")},
        {id: "4", label: qsTr("自定义区域")}
    ]
    function setRegion(x, y, w, h) {
        if (root.translation) root.translation.customRegion = Qt.rect(x, y, w, h)
    }
    readonly property var providers: [
        {id: "0", label: qsTr("本地模型")},
        {id: "1", label: qsTr("自定义 API（OpenAI 兼容）")},
        {id: "2", label: "MyMemory"}
    ]
    readonly property var languages: [
        {id: "zh-CN", label: qsTr("简体中文")}, {id: "zh-TW", label: qsTr("繁體中文")},
        {id: "en", label: "English"}, {id: "ja", label: "日本語 (Japan)"}, {id: "ko", label: "한국어"},
        {id: "fr", label: "Français"}, {id: "de", label: "Deutsch"}, {id: "es", label: "Español"},
        {id: "pt-BR", label: "Português (Brasil)"}, {id: "ru", label: "Русский"}, {id: "tr", label: "Türkçe"},
        {id: "it", label: "Italiano"}, {id: "ar", label: "العربية"},
        {id: "th", label: "ไทย"}, {id: "vi", label: "Tiếng Việt"}
    ]
    // Text on the picture: only the languages its reader is made for (LiveTranslation::screenTextLanguage). Speech has them all.
    readonly property var readableLanguages: screenSource ? languages.filter(l => l.id === "en" || l.id === "ja") : languages
    readonly property var sourceLanguages: provider === 2 ? readableLanguages :
        [{id: "", label: qsTr("自动识别原文") }].concat(readableLanguages)
    function languageLabel(options, value) {
        return options.find(option => option.id === value)?.label || value
    }

    DialogGroup {
        VRow {
            visible: root.translation !== null
            label: qsTr("字幕来源")
            hintBelow: true
            hint: root.screenSource
                ? qsTr("用 Windows 文字识别（OCR）读取画面上的字幕：采集卡、PS5 远程游玩、Xbox/电脑串流或视频。")
                : root.useVeyraAudio ? qsTr("识别播放中的声音，翻译后的字幕显示在 Veyra 预览画面内。")
                                     : qsTr("识别系统播放的声音。")
            VSelect {
                objectName: "live-translation-source"
                implicitWidth: 248
                options: root.recognitionSources
                value: root.languageLabel(options, String(root.source))
                onPicked: id => { root.translation.recognitionSource = Number(id); root.askForPack() }
            }
        }
        VRow {
            label: qsTr("在画面上显示实时翻译")
            hintBelow: true
            hint: root.useVeyraAudio
                ? qsTr("识别播放中的声音，翻译后的字幕显示在 Veyra 预览画面内。")
                : root.supported
                ? (root.screenSource
                    ? qsTr("读取画面上的英文字幕等文字并翻译，译文显示在 Veyra 预览画面内。")
                    : qsTr("使用 Windows 实时字幕识别系统播放的声音，译文显示在 Veyra 预览画面内。"))
                : (root.screenSource ? qsTr("画面文字识别需要 Windows 10 或更新版本")
                                     : qsTr("实时翻译需要 Windows 11 22H2 或更新版本"))
            VSwitch {
                objectName: "live-translation-enabled"
                enabled: root.supported
                checked: root.translation ? root.translation.enabled : false
                onToggled: value => { root.translation.enabled = value }
            }
        }
        VRow {
            objectName: "live-translation-hide-row"
            visible: root.supported && root.translation !== null && root.translation.enabled
            label: qsTr("隐藏译文")
            hintBelow: true
            hint: qsTr("按一下键盘上的 %1 键（或用右侧开关）隐藏画面上的译文，只看原文；再按一下恢复。录制和虚拟摄像头不受影响；重新打开程序或关闭实时翻译后会恢复显示。可在「设置 → 快捷键」里改键。")
                .arg(((veyra.shortcuts && veyra.shortcuts.liveSubtitleHide) || "S").toUpperCase())
            VSwitch {
                objectName: "live-translation-hide"
                checked: root.translation ? root.translation.captionsHidden : false
                onToggled: value => { if (root.translation) root.translation.setCaptionsHidden(value) }
            }
        }
        VRow {
            objectName: "live-translation-capture-row"
            visible: root.translation !== null
            label: qsTr("翻译当前画面")
            hintBelow: true
            hint: root.translation && root.translation.captureStatus.length > 0 ? root.translation.captureStatus
                : qsTr("按一下键盘上的 %1 键，把此刻画面上的所有文字翻译一次并盖在原文上，保留时间按「原文消失后保留译文」设置；不需要打开实时翻译，也可以和实时翻译同时使用（此时识别区域不能是整个画面）。外观是固定的，不跟随实时翻译的设置。可在「设置 → 快捷键」里改键。")
                    .arg(((veyra.shortcuts && veyra.shortcuts.captureTranslate) || "C").toUpperCase())
            VButton {
                objectName: "live-translation-capture"
                text: qsTr("翻译画面")
                enabled: root.translation !== null && root.translation.captureAvailable && root.translation.captureState !== 1
                onClicked: root.translation.startCapture()
            }
        }
        VRow {
            objectName: "live-translation-capture-time-row"
            visible: root.translation !== null
            label: qsTr("翻译画面的显示时长")
            hintBelow: true
            hint: qsTr("按键翻译整个画面后，译文显示多久就消失（从译文出现算起，与实时翻译的「原文消失后保留译文」无关）。")
            value: Number(root.captureShow).toFixed(1) + " s"
            VSlider {
                objectName: "live-translation-capture-time"
                from: 0.5; to: 15; stepSize: 0.5
                valueFromModel: true
                value: root.captureShow
                onMoved: n => veyra.setPreference("captureShowSeconds", Math.round(n * 2) / 2)
            }
        }
        VRow {
            visible: root.supported && root.source === 1
            label: qsTr("语音识别")
            hintBelow: true
            hint: qsTr("首次使用请在 Windows 下载语音包，并保持实时字幕窗口打开。")
            VButton {
                objectName: "live-translation-windows"
                text: qsTr("打开系统字幕")
                onClicked: root.translation.openWindowsCaptions()
            }
        }
        VRow {
            visible: root.supported && root.screenSource
            label: qsTr("识别区域")
            hintBelow: true
            hint: root.region === 0 || root.region === 2
                ? qsTr("只读取这一部分画面，并只保留居中的字幕，忽略两侧的界面文字。")
                : qsTr("只读取这一部分画面。区域越小，识别越快、越准确。")
            VSelect {
                objectName: "live-translation-region"
                implicitWidth: 224
                options: root.regions
                value: root.regions[Math.max(0, Math.min(root.regions.length - 1, root.region))].label
                onPicked: id => { root.translation.screenRegion = Number(id) }
            }
        }
        // What the last read found, so it is visible whether the area holds the subtitles.
        Text {
            objectName: "live-translation-reading"
            Layout.fillWidth: true
            visible: root.supported && root.screenSource && root.translation !== null && root.translation.enabled
            readonly property string reading: root.translation && root.translation.screenReading ? root.translation.screenReading : ""
            readonly property int words: root.translation && root.translation.screenWords ? root.translation.screenWords : 0
            text: reading.length ? qsTr("画面上读到：%1").arg(reading)
                : words > 0 ? qsTr("读到 %1 个词，但不像居中的字幕").arg(words)
                : qsTr("识别区域内暂时没有文字")
            color: reading.length ? Theme.t2 : Theme.t3
            font.family: Theme.fontUi
            font.pixelSize: 12
            wrapMode: Text.Wrap
            maximumLineCount: 3
            elide: Text.ElideRight
        }
        VRow {
            visible: root.supported && root.screenSource && root.region === 4
            label: qsTr("区域左边")
            VSlider {
                objectName: "live-translation-region-left"
                implicitWidth: 170
                from: 0; to: 0.95; inputScale: 100
                valueFromModel: true // the model clamps the region; the knob follows it
                value: root.customRegion.x
                onMoved: value => root.setRegion(value, root.customRegion.y, root.customRegion.width, root.customRegion.height)
            }
        }
        VRow {
            visible: root.supported && root.screenSource && root.region === 4
            label: qsTr("区域宽度")
            VSlider {
                implicitWidth: 170
                from: 0.05; to: 1; inputScale: 100
                valueFromModel: true
                value: root.customRegion.width
                onMoved: value => root.setRegion(root.customRegion.x, root.customRegion.y, value, root.customRegion.height)
            }
        }
        VRow {
            visible: root.supported && root.screenSource && root.region === 4
            label: qsTr("区域上边")
            VSlider {
                implicitWidth: 170
                from: 0; to: 0.95; inputScale: 100
                valueFromModel: true // the model clamps the region; the knob follows it
                value: root.customRegion.y
                onMoved: value => root.setRegion(root.customRegion.x, value, root.customRegion.width, root.customRegion.height)
            }
        }
        VRow {
            visible: root.supported && root.screenSource && root.region === 4
            label: qsTr("区域高度")
            VSlider {
                implicitWidth: 170
                from: 0.05; to: 1; inputScale: 100
                valueFromModel: true
                value: root.customRegion.height
                onMoved: value => root.setRegion(root.customRegion.x, root.customRegion.y, root.customRegion.width, value)
            }
        }
        VRow {
            visible: root.supported
            label: qsTr("翻译引擎")
            hintBelow: true
            hint: root.provider === 0
                ? qsTr("在本机运行，字幕文本留在本机。")
                : qsTr("启用后会把识别出的字幕文本发送给所选服务。")
            VSelect {
                objectName: "live-translation-provider"
                implicitWidth: 224
                options: root.providers
                value: root.providers[root.provider].label
                onPicked: id => { root.translation.provider = Number(id) }
            }
        }
        VRow {
            visible: root.supported
            label: qsTr("原文语言")
            hintBelow: root.screenSource
            hint: root.screenSource ? qsTr("画面文字按此语言识别，“自动识别原文”按英语识别；其他语言需在 Windows 中安装对应语言。") : ""
            VSelect {
                objectName: "live-translation-source-language"
                enabled: !root.englishOnly
                options: root.sourceLanguages
                value: root.translation ? root.languageLabel(options, root.translation.sourceLanguage) : ""
                onPicked: id => { root.translation.sourceLanguage = id; root.askForPack() }
            }
        }
        DialogNote {
            objectName: "ocr-pack-auto-note"
            visible: root.supported && root.screenSource && root.translation.sourceLanguage === ""
            text: qsTr("“自动识别原文”只读英文。要翻译日文，请把原文语言选为“日本語”。")
                + (root.ocrPack && root.ocrPack.japaneseMissing ? qsTr("这台电脑还需要安装日语文字识别包，选择后可以一键安装。") : "")
        }
        VRow {
            objectName: "ocr-pack-row"
            visible: root.supported && root.packNeeded
            label: qsTr("%1文字识别包").arg(root.sourceLanguageName)
            hintBelow: true
            hint: root.packState === 1 ? qsTr("正在安装，通常需要几分钟，可以继续使用 Veyra。")
                : root.packState === 2 ? qsTr("自动安装没有成功。可以重试，或查看手动安装的方法。")
                : root.packState === 3 ? qsTr("已安装。请重新打开 Veyra；如果仍不可用，请重启电脑。")
                : qsTr("这台电脑还没有安装，画面上的文字无法识别。")
            RowLayout {
                spacing: 8
                VButton {
                    objectName: "ocr-pack-help"
                    text: qsTr("手动安装")
                    ghost: true
                    visible: root.packState !== 1
                    onClicked: root.packPopup.explain()
                }
                VButton {
                    objectName: "ocr-pack-install"
                    text: root.packState === 1 ? qsTr("正在安装…") : root.packState === 2 ? qsTr("重试") : qsTr("安装")
                    enabled: root.packState !== 1
                    onClicked: root.ocrPack.install()
                }
            }
        }
        VRow {
            visible: root.supported
            label: qsTr("翻译成")
            VSelect {
                objectName: "live-translation-target"
                options: root.languages
                value: root.translation ? root.languageLabel(options, root.translation.targetLanguage) : ""
                onPicked: id => { root.translation.targetLanguage = id }
            }
        }
        VRow {
            objectName: "live-translation-show-original"
            visible: root.supported && !root.overlayOn
            label: qsTr("同时显示原文")
            VSwitch {
                checked: root.translation ? root.translation.showOriginal : true
                onToggled: value => { root.translation.showOriginal = value }
            }
        }
    }

    DialogGroup {
        visible: root.useVeyraAudio
        VRow {
            label: qsTr("语音识别模型")
            VSelect {
                objectName: "live-translation-recognition-model"
                implicitWidth: 248
                options: root.recognitionModels
                value: root.translation ? root.languageLabel(options, String(root.translation.recognitionModel)) : ""
                enabled: root.translation && !root.translation.recognitionDownloading
                onPicked: id => { root.translation.recognitionModel = Number(id) }
            }
        }
        VRow {
            label: root.translation && root.translation.recognitionInstalled ? qsTr("识别模型已就绪") : qsTr("识别模型按需下载")
            hintBelow: true
            hint: (root.englishOnly
                ? qsTr("NVIDIA Parakeet · 仅识别英语 · CC BY 4.0")
                : qsTr("OpenAI Whisper · MIT · 建议性能较强的 CPU"))
                + qsTr(" · 首次下载 %1 MB").arg(root.translation ? Math.ceil(root.translation.recognitionBytes / 1000000) : 0)
            RowLayout {
                VButton {
                    objectName: "live-translation-recognition-download"
                    text: root.translation && root.translation.recognitionDownloading ? qsTr("取消下载")
                          : root.translation && root.translation.recognitionRuntimeUpdateAvailable ? qsTr("更新组件") : qsTr("下载模型")
                    enabled: root.translation && (root.translation.recognitionDownloading
                        || !root.translation.recognitionInstalled
                        || (root.translation.recognitionRuntimeUpdateAvailable && !root.translation.enabled))
                    onClicked: {
                        if (root.translation.recognitionDownloading) root.translation.cancelRecognitionDownload()
                        else root.translation.downloadRecognitionModel()
                    }
                }
                VButton {
                    objectName: "live-translation-recognition-delete"
                    visible: root.translation && root.translation.recognitionInstalled
                    enabled: root.translation && !root.translation.enabled && !root.translation.recognitionDownloading
                    text: qsTr("删除模型")
                    onClicked: root.translation.deleteRecognitionModel()
                }
            }
        }
        VRow {
            objectName: "live-translation-recognition-install"
            label: qsTr("手动安装")
            hintBelow: true
            hint: root.showRecognitionFiles && root.translation
                ? qsTr("按下列结构放入文件，再点「下载模型」检查。") + "\n"
                    + root.translation.recognitionDirectory + "\n" + root.translation.recognitionInstallLayout
                : ""
            RowLayout {
                VButton {
                    objectName: "live-translation-recognition-install-toggle"
                    text: root.showRecognitionFiles ? qsTr("收起") : qsTr("显示")
                    onClicked: root.showRecognitionFiles = !root.showRecognitionFiles
                }
                VButton {
                    objectName: "live-translation-recognition-install-open"
                    visible: root.showRecognitionFiles
                    text: qsTr("打开目录")
                    onClicked: root.recognitionDirectoryOpenFailed = !root.translation.openRecognitionDirectory()
                }
            }
        }
        Text {
            visible: root.showRecognitionFiles && root.recognitionDirectoryOpenFailed
            Layout.fillWidth: true
            color: Theme.t2
            wrapMode: Text.Wrap
            text: root.translation ? qsTr("无法打开目录：%1").arg(root.translation.recognitionDirectory) : ""
        }
        ProgressBar {
            objectName: "live-translation-recognition-progress"
            Layout.fillWidth: true
            visible: root.translation !== null && root.translation.recognitionDownloading
            value: root.translation ? root.translation.recognitionProgress : 0
        }
        VRow {
            objectName: "live-translation-recognition-threads"
            label: qsTr("识别线程")
            hintBelow: true
            hint: root.translation && root.translation.recognitionEffectiveThreads > 0
                && root.translation.recognitionEffectiveThreads !== root.translation.recognitionThreads
                ? qsTr("实际使用 %1 个线程").arg(root.translation.recognitionEffectiveThreads) : ""
            VSelect {
                options: root.recognitionThreadOptions
                value: root.translation ? root.languageLabel(options, String(root.translation.recognitionThreads)) : ""
                onPicked: id => { root.translation.recognitionThreads = Number(id) }
            }
        }
        Text {
            objectName: "live-translation-recognition-status"
            Layout.fillWidth: true
            text: root.translation ? root.translation.recognitionStatus : ""
            visible: text.length > 0
            color: Theme.t2
            font.family: Theme.fontUi
            font.pixelSize: Theme.fsBody
            wrapMode: Text.Wrap
        }
    }

    DialogGroup {
        visible: root.supported && root.provider === 0
        VRow {
            label: root.translation && root.translation.modelInstalled ? qsTr("本地模型已就绪") : qsTr("本地模型")
            hintBelow: true
            hint: qsTr("Qwen2.5 1.5B Q4 与显卡/CPU 运行库 · 按需下载 %1 GB")
                .arg(root.translation ? (root.translation.downloadBytes / 1000000000).toFixed(2) : "")
            RowLayout {
                VButton {
                    objectName: "live-translation-download"
                    text: root.translation && root.translation.downloading ? qsTr("取消下载")
                        : root.translation && root.translation.modelInstalled ? qsTr("验证运行库") : qsTr("下载模型")
                    enabled: root.translation !== null && (!root.translation.enabled || root.translation.downloading
                        || !root.translation.modelInstalled)
                    onClicked: {
                        if (root.translation.downloading) root.translation.cancelModelDownload()
                        else root.translation.downloadModel()
                    }
                }
            }
        }
        VRow {
            objectName: "live-translation-local-model-row"
            label: qsTr("本地翻译模型")
            hintBelow: true
            hint: root.translation && root.translation.localModel !== ""
                ? qsTr("自选模型未经校验，请只使用你信任的来源。支持英语/泰语等 GGUF 对话或翻译模型。")
                : qsTr("把其他 GGUF 模型文件放进模型文件夹，点“刷新”后即可选择。")
            RowLayout {
                VSelect {
                    objectName: "live-translation-local-model"
                    implicitWidth: 248
                    options: root.localModelOptions
                    value: (options.find(o => o.id === (root.translation ? root.translation.localModel : "")) ?? options[0]).label
                    onPicked: id => { root.translation.localModel = id }
                }
                VButton {
                    objectName: "live-translation-local-model-refresh"
                    text: qsTr("刷新")
                    ghost: true
                    onClicked: root.translation.refreshLocalModels()
                }
                VButton {
                    objectName: "live-translation-local-model-folder"
                    text: qsTr("打开模型文件夹")
                    ghost: true
                    onClicked: root.translation.openModelDirectory()
                }
            }
        }
        VRow {
            label: qsTr("用显卡运行本地模型")
            hintBelow: true
            hint: qsTr("用显卡（Vulkan）翻译，每句只需不到一秒；没有可用显卡时自动改用 CPU。")
            VSwitch {
                objectName: "live-translation-gpu"
                checked: root.translation && root.translation.useGpu !== undefined ? root.translation.useGpu : true
                onToggled: value => { root.translation.useGpu = value }
            }
        }
        ProgressBar {
            objectName: "live-translation-progress"
            Layout.fillWidth: true
            visible: root.translation !== null && root.translation.downloading
            value: root.translation ? root.translation.downloadProgress : 0
        }
    }

    DialogGroup {
        visible: root.supported && root.provider === 1
        VRow {
            label: qsTr("接口地址")
            DialogTextField {
                objectName: "live-translation-api-base"
                implicitWidth: 248
                placeholder: "https://example.com/v1"
                text: root.translation ? root.translation.apiBase : ""
                onTyped: value => { root.translation.apiBase = value }
            }
        }
        VRow {
            label: qsTr("接口模型名")
            DialogTextField {
                implicitWidth: 248
                text: root.translation ? root.translation.apiModel : ""
                onTyped: value => { root.translation.apiModel = value }
            }
        }
        VRow {
            label: "API Key"
            hint: qsTr("仅本次运行有效")
            DialogTextField {
                implicitWidth: 248
                echoMode: TextInput.Password
                onTyped: value => { if (root.translation) root.translation.setApiKey(value) }
            }
        }
    }
    Text {
        objectName: "live-translation-status"
        Layout.fillWidth: true
        visible: text.length > 0
        text: root.translation ? root.translation.status : ""
        color: Theme.t2
        font.family: Theme.fontUi
        font.pixelSize: Theme.fsBody
        wrapMode: Text.Wrap
    }
    Text {
        Layout.fillWidth: true
        visible: root.translation && root.translation.enabled &&
            (root.translation.recognitionRtf > 0 || root.translation.averageTranslationMs > 0 || root.translation.skippedSentences > 0)
        text: !root.translation ? "" : qsTr("识别实时倍率 %1 · 翻译平均 %2 ms · 跳过 %3 句")
            .arg(Number(root.translation.recognitionRtf ?? 0).toFixed(2))
            .arg(Math.round(root.translation.averageTranslationMs ?? 0))
            .arg(root.translation.skippedSentences ?? 0)
        color: Theme.t2
        font.family: Theme.fontUi
        font.pixelSize: Theme.fsBody
        wrapMode: Text.Wrap
    }

    DialogSection { id: styleSection; visible: root.supported; text: qsTr("字幕样式") }
    DialogGroup {
        visible: root.supported
        Rectangle {
            objectName: "live-subtitle-preview"
            Layout.fillWidth: true
            implicitHeight: Math.max(92, sample.contentHeight + 22)
            radius: 10
            color: Theme.videoBlack
            border.width: 1
            border.color: Theme.stroke
            clip: true
            Text {
                anchors.centerIn: parent
                anchors.horizontalCenterOffset: root.subtitleShadow
                anchors.verticalCenterOffset: root.subtitleShadow
                visible: root.subtitleShadow > 0
                width: sample.width
                text: sample.text
                font: sample.font
                color: Qt.rgba(0, 0, 0, 0.59)
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
            }
            // A lighter sample background makes both the dark shadow and the
            // foreground colour visible while editing.
            gradient: Gradient {
                GradientStop { position: 0; color: "#6c7685" }
                GradientStop { position: 1; color: "#404b60" }
            }
            Text {
                id: sample
                objectName: "live-subtitle-sample"
                anchors.centerIn: parent
                width: parent.width - 32
                text: qsTr("字幕预览")
                color: root.subtitleColor
                font.family: "Microsoft YaHei UI"
                font.pixelSize: Math.round(root.subtitleSize * 24 / 22)
                style: (veyra.preferences.subtitleOutline ?? 2) > 0 ? Text.Outline : Text.Normal
                styleColor: "#c0000000"
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
            }
        }
        VRow {
            label: qsTr("字号")
            value: root.subtitleSize + " px"
            VSlider {
                objectName: "live-subtitle-size"
                from: 16; to: 56; stepSize: 1
                value: root.subtitleSize
                valueFromModel: true
                onMoved: value => veyra.setPreference("liveSubtitleSize", Math.round(value))
            }
        }
        VRow {
            label: qsTr("文字颜色")
            RowLayout {
                Rectangle {
                    width: 18; height: 18; radius: 4
                    color: root.subtitleColor
                    border.width: 1
                    border.color: Theme.stroke2
                }
                VButton {
                    objectName: "live-subtitle-color"
                    text: root.subtitleColor.toString().toUpperCase()
                    onClicked: root.editingColor = !root.editingColor
                }
            }
        }
        ColumnLayout {
            Layout.fillWidth: true
            visible: root.editingColor
            Flow {
                Layout.fillWidth: true
                spacing: 6
                Repeater {
                    model: ["#ffffff", "#ffe05c", "#8cf798", "#6edfff", "#ff9bcb", "#ff866e", "#000000"]
                    delegate: Rectangle {
                        required property string modelData
                        width: 28; height: 28; radius: 4
                        color: modelData
                        border.color: Theme.t2
                        TapHandler { onTapped: veyra.setPreference("liveSubtitleColor", modelData) }
                    }
                }
            }
            Repeater {
                model: [qsTr("红"), qsTr("绿"), qsTr("蓝")]
                delegate: VRow {
                    required property int index
                    required property string modelData
                    id: channelRow
                    label: modelData
                    readonly property int level: Math.round([root.subtitleColor.r, root.subtitleColor.g, root.subtitleColor.b][index] * 255)
                    value: String(level)
                    VSlider {
                        objectName: "live-subtitle-rgb-" + channelRow.index
                        from: 0; to: 255; stepSize: 1
                        value: channelRow.level
                        valueFromModel: true
                        onMoved: n => root.setChannel(channelRow.index, n)
                    }
                }
            }
        }
        VRow {
            label: qsTr("译文显示位置")
            hintBelow: true
            hint: root.overlayChosen && !root.overlayAvailable
                ? qsTr("“覆盖在原文上”只适用于“画面文字”来源，目前按“自动”显示。")
                : root.overlayOn ? qsTr("译文显示在画面上原文的位置（在所选识别区域内）；原文消失后会保留一小段时间。") : ""
            VSelect {
                objectName: "live-subtitle-position"
                options: root.positionOptions
                value: options[Math.max(0, Math.min(options.length - 1, root.positionMode))].label
                onPicked: id => {
                    veyra.setPreference("liveSubtitlePosition", Number(id))
                    // Overlay on source draws the translation on the picture: it only means something with the switch on
                    if (Number(id) === 2 && root.supported && root.translation && !root.translation.enabled) root.translation.enabled = true
                }
            }
        }
        VRow {
            objectName: "live-overlay-font-row"
            visible: root.overlayChosen
            label: qsTr("译文字号")
            VSelect {
                objectName: "live-overlay-font-mode"
                options: root.overlayFontOptions
                value: options[Math.max(0, Math.min(options.length - 1, root.overlayFontMode))].label
                onPicked: id => veyra.setPreference("liveOverlayFontMode", Number(id))
            }
        }
        VRow {
            objectName: "live-overlay-blocks-row"
            visible: root.overlayChosen
            label: qsTr("同时翻译的文字块上限")
            hintBelow: true
            hint: qsTr("画面文字很多时调高可翻译更多处，但本地模型一次翻译一处，数量越多越慢。")
            VSelect {
                objectName: "live-overlay-blocks"
                options: root.overlayBlockOptions
                value: (options.find(o => Number(o.id) === root.overlayMaxBlocks) ?? options[0]).label
                onPicked: id => veyra.setPreference("liveOverlayMaxBlocks", Number(id))
            }
        }
        VRow {
            objectName: "live-overlay-ocr-row"
            visible: root.overlayChosen
            label: qsTr("文字识别精度")
            hintBelow: true
            hint: qsTr("越高越能读清小字、减少读错，但每次识别更慢、占用更多 CPU。均衡：2560 宽画面按原样识别；高精度：4K 画面按原样识别。")
            VSelect {
                objectName: "live-overlay-ocr"
                options: root.overlayOcrOptions
                value: (options.find(o => Number(o.id) === (veyra.preferences.liveOverlayOcrDetail ?? 1)) ?? options[1]).label
                onPicked: id => veyra.setPreference("liveOverlayOcrDetail", Number(id))
            }
        }
        VRow {
            objectName: "live-overlay-hold-row"
            visible: root.overlayChosen
            label: qsTr("原文消失后保留译文")
            value: Number(root.overlayHold).toFixed(1) + " s"
            VSlider {
                objectName: "live-overlay-hold"
                from: 0; to: 5; stepSize: 0.1
                valueFromModel: true
                value: root.overlayHold
                onMoved: n => veyra.setPreference("liveOverlayHoldSeconds", Math.round(n * 10) / 10)
            }
        }
        VRow {
            objectName: "live-overlay-source-color-row"
            visible: root.overlayChosen
            label: qsTr("按原文明暗自动选黑/白字")
            hintBelow: true
            hint: qsTr("原文文字偏亮时译文用白色，偏暗时用黑色（只用黑白，其他颜色更难读）；判断不出时用上面设置的文字颜色。配合“描边颜色：自动”效果最好。")
            VSwitch {
                objectName: "live-overlay-source-color"
                checked: veyra.preferences.liveSubtitleSourceColor ?? true
                onToggled: value => veyra.setPreference("liveSubtitleSourceColor", value)
            }
        }
        VRow {
            objectName: "live-overlay-follow-row"
            visible: root.overlayChosen
            label: qsTr("跟随移动的文字")
            hintBelow: true
            hint: qsTr("原文随角色移动（如头顶的对话气泡）时，译文每帧跟着移动，而不必等下一次识别。关闭可略省 CPU。")
            VSwitch {
                objectName: "live-overlay-follow"
                checked: veyra.preferences.liveOverlayFollow ?? true
                onToggled: value => veyra.setPreference("liveOverlayFollow", value)
            }
        }
        VRow {
            objectName: "live-overlay-background-row"
            visible: root.overlayChosen
            label: qsTr("译文背景")
            VSelect {
                objectName: "live-overlay-background"
                options: root.overlayBackgroundOptions
                value: (options.find(o => Number(o.id) === root.overlayBackground) ?? options[0]).label
                onPicked: id => veyra.setPreference("liveOverlayBackground", Number(id))
            }
        }
        VRow {
            objectName: "live-overlay-blur-row"
            visible: root.overlayChosen && (root.overlayBackground === 1 || root.overlayBackground === 3)
            label: qsTr("模糊强度")
            value: root.overlayBlurStrength + "%"
            VSlider {
                objectName: "live-overlay-blur"
                from: 10; to: 100; stepSize: 1
                valueFromModel: true
                value: root.overlayBlurStrength
                onMoved: n => veyra.setPreference("liveOverlayBlurStrength", Math.round(n))
            }
        }
        VRow {
            objectName: "live-overlay-opacity-row"
            visible: root.overlayChosen && root.overlayBackground === 2
            label: qsTr("底框不透明度")
            value: root.overlayOpacity + "%"
            VSlider {
                objectName: "live-overlay-opacity"
                from: 0; to: 100; stepSize: 1
                valueFromModel: true
                value: root.overlayOpacity
                onMoved: n => veyra.setPreference("liveOverlayBackgroundOpacity", Math.round(n))
            }
        }
        VRow {
            visible: root.positionMode === 1
            label: qsTr("水平位置")
            value: root.positionX + "%"
            VSlider {
                objectName: "live-subtitle-x"
                from: 0; to: 100; stepSize: 1
                valueFromModel: true
                value: root.positionX
                onMoved: n => veyra.setPreference("liveSubtitleX", Math.round(n))
            }
        }
        VRow {
            visible: root.positionMode === 1
            label: qsTr("垂直位置")
            value: root.positionY + "%"
            VSlider {
                objectName: "live-subtitle-y"
                from: 0; to: 100; stepSize: 1
                valueFromModel: true
                value: root.positionY
                onMoved: n => veyra.setPreference("liveSubtitleY", Math.round(n))
            }
        }
        VRow {
            label: qsTr("阴影距离")
            value: root.subtitleShadow + " px"
            VSlider {
                objectName: "live-subtitle-shadow"
                from: 0; to: 8; stepSize: 1
                value: root.subtitleShadow
                valueFromModel: true
                onMoved: value => veyra.setPreference("liveSubtitleShadow", Math.round(value))
            }
        }
        VRow {
            objectName: "live-subtitle-outline-row"
            label: qsTr("文字描边（黑边）")
            hintBelow: true
            hint: qsTr("在文字周围加一圈黑色描边：白色译文落在浅色背景上时更清晰。0 为无描边。")
            value: root.subtitleOutline + " px"
            VSlider {
                objectName: "live-subtitle-outline"
                from: 0; to: 8; stepSize: 1
                value: root.subtitleOutline
                valueFromModel: true
                onMoved: value => veyra.setPreference("liveSubtitleOutline", Math.round(value))
            }
        }
        VRow {
            objectName: "live-subtitle-outline-color-row"
            label: qsTr("描边颜色")
            hintBelow: true
            hint: qsTr("自动：译文文字偏亮（如白色）用黑色描边，文字偏暗用白色描边。")
            VSelect {
                objectName: "live-subtitle-outline-color"
                options: root.outlineColorOptions
                value: (options.find(o => Number(o.id) === root.outlineColor) ?? options[0]).label
                onPicked: id => veyra.setPreference("liveSubtitleOutlineColor", Number(id))
            }
        }
        VRow {
            objectName: "live-subtitle-lines-row"
            visible: !root.overlayChosen
            label: qsTr("译文行数上限")
            VSelect {
                options: root.subtitleLineOptions
                value: String(root.subtitleLines)
                onPicked: id => veyra.setPreference("liveSubtitleLines", Number(id))
            }
        }
        VButton {
            objectName: "live-subtitle-reset"
            Layout.alignment: Qt.AlignRight
            text: qsTr("恢复默认")
            ghost: true
            onClicked: {
                veyra.setPreference("liveSubtitlePosition", 0)
                veyra.setPreference("liveSubtitleX", 50)
                veyra.setPreference("liveSubtitleY", 20)
                veyra.setPreference("liveSubtitleSize", 0)
                veyra.setPreference("liveSubtitleColor", "#ffffff")
                veyra.setPreference("liveSubtitleShadow", -1)
                veyra.setPreference("liveSubtitleOutline", -1)
                veyra.setPreference("liveSubtitleOutlineColor", -1)
                veyra.setPreference("liveSubtitleSourceColor", true)
                veyra.setPreference("liveSubtitleLines", 0)
                veyra.setPreference("liveOverlayFontMode", 1)
                veyra.setPreference("liveOverlayMaxBlocks", 0)
                veyra.setPreference("liveOverlayHoldSeconds", 0)
                veyra.setPreference("liveOverlayFollow", true)
                veyra.setPreference("liveOverlayOcrDetail", 1)
                veyra.setPreference("liveOverlayBackground", 3)
                veyra.setPreference("liveOverlayBlurStrength", 50)
                veyra.setPreference("liveOverlayBackgroundOpacity", 85)
            }
        }
    }

}
