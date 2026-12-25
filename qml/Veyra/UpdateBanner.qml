import QtQuick

// A newer release of this fork: a pop-up in the middle of the window that stays until it is closed.
// Nothing is downloaded or installed here; the action opens the release page in the browser.
VConfirm {
    id: popup
    objectName: "update-popup"
    property string version: ""
    property string currentVersion: ""
    // Something else has the window (a dialog, the walkthrough): the pop-up waits until that is closed.
    property bool blocked: false
    property bool pending: false
    signal openRequested()
    cardWidth: 600
    glyph: "info"
    title: qsTr("发现新版本 %1").arg(version)
    text: qsTr("当前版本：%1").arg(currentVersion) + "\n\n"
          + qsTr("点击“打开下载页”会在浏览器中打开新版本的发布页面，可以查看更新内容并下载。程序不会自动下载或安装。")
    rejectText: qsTr("关闭")
    acceptText: qsTr("打开下载页")
    onAccepted: openRequested()
    onBlockedChanged: present()
    function show(value) { version = value; pending = true; present() }
    function present() {
        if (!pending || blocked) return
        pending = false
        if (!shown) open()
    }
}
