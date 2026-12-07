// One browser window: the page and, for now, the placeholder bar.
// The designed UI replaces PlaceholderBar (and may restyle this window); it
// talks to the page only through WebView's properties and methods.
import QtQuick
import QtQuick.Window
import Omaweb

Window {
    id: window

    property alias webView: webPage
    // Extra windows (--new-window) go away when closed; the main window
    // only hides in resident mode.
    property bool closeDestroys: false

    function focusAddress() {
        bar.focusAddress()
    }

    width: 390
    height: 844
    visible: false
    title: webPage.title !== "" ? webPage.title : "Web"
    color: "white"

    onClosing: (close) => {
        if (OmawebApp.hideOnClose(window)) {
            close.accepted = false
            webPage.stop()
            window.hide()
        } else if (closeDestroys) {
            window.destroy()
        }
    }

    // Placeholder: not the designed bar.
    PlaceholderBar {
        id: bar
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        page: webPage
    }

    WebView {
        id: webPage
        anchors.top: bar.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        focus: true
    }
}
