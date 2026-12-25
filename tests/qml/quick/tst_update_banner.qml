import QtQuick
import QtTest
import Veyra

Item {
    width: 760; height: 420
    UpdateBanner { id: popup; currentVersion: "2.2.7-mf.1" }
    SignalSpy { id: opened; target: popup; signalName: "openRequested" }
    TestCase {
        name: "UpdateBanner"
        when: windowShown
        function cleanup() { popup.blocked = false; popup.pending = false; popup.close(); opened.clear(); tryCompare(popup, "visible", false) }
        function click(name) {
            const button = findChild(popup, name)
            verify(button)
            mouseClick(button, button.width / 2, button.height / 2)
        }
        function test_defaultSilent() { compare(popup.visible, false) }
        function test_open() {
            popup.show("2.2.7-mf.2")
            compare(popup.shown, true)
            verify(popup.title.indexOf("2.2.7-mf.2") >= 0)
            verify(popup.text.indexOf("2.2.7-mf.1") >= 0)
            wait(700)
            click("update-popup-accept")
            compare(opened.count, 1)
            compare(popup.shown, false)
        }
        function test_close() {
            popup.show("2.2.7-mf.2")
            wait(700)
            click("update-popup-reject")
            compare(opened.count, 0)
            compare(popup.shown, false)
        }
        function test_staysUntilClosed() {
            popup.show("2.2.7-mf.2")
            wait(9000)
            compare(popup.shown, true)
            keyClick(Qt.Key_Return)
            compare(opened.count, 0)
            keyClick(Qt.Key_Escape)
            compare(popup.shown, false)
        }
        function test_waitsForOtherDialog() {
            popup.blocked = true
            popup.show("2.2.7-mf.2")
            compare(popup.shown, false)
            popup.blocked = false
            compare(popup.shown, true)
            popup.close()
            popup.blocked = true
            popup.blocked = false
            compare(popup.shown, false)
        }
    }
}
