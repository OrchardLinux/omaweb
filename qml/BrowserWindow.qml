// One browser window: the page, the bar (bottom on phones, top on iPads),
// the error page, the download row and the pop-ups. Everything talks to
// the page only through WebView's properties, methods and signals.
import QtQuick
import QtQuick.Window
import Omaweb

Window {
    id: window

    property alias webView: webPage
    // Extra windows (--new-window) go away when closed; the main window
    // only hides in resident mode.
    property bool closeDestroys: false

    // Phones (the shorter screen side under 600 pt) carry the bar at the
    // bottom, within thumb reach; iPads at the top, like other windows.
    readonly property bool phone: Math.min(Screen.width, Screen.height) < 600
    // Phones without a home button (iPhone X and later, 812 pt and taller)
    // need room under the bar for their rounded corners.
    readonly property real homeInset: phone && Math.max(Screen.width, Screen.height) >= 812 && !Qt.inputMethod.visible ? 28 : 8

    function focusAddress() {
        bar.focusAddress()
    }

    width: 414
    height: 872
    visible: false
    title: webPage.title !== "" ? webPage.title : "Omaweb"
    color: Theme.bg

    onClosing: (close) => {
        if (OmawebApp.hideOnClose(window)) {
            close.accepted = false
            webPage.stop()
            window.hide()
        } else if (closeDestroys) {
            window.destroy()
        }
    }

    WebView {
        id: webPage
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: window.phone ? parent.top : bar.bottom
        anchors.bottom: window.phone ? bar.top : parent.bottom
        focus: true
        // Before the first page: the plain window.
        opacity: url === "" || url === "about:blank" ? 0 : 1
    }

    ErrorPage {
        anchors.fill: webPage
        page: webPage
        phone: window.phone
    }

    BrowserBar {
        id: bar
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: window.phone ? undefined : parent.top
        anchors.bottom: window.phone ? parent.bottom : undefined
        page: webPage
        atBottom: window.phone
        bottomInset: window.homeInset
    }

    DownloadRow {
        page: webPage
        phone: window.phone
        width: window.phone ? parent.width : 380
        x: window.phone ? 0 : parent.width - width - 12
        y: window.phone ? bar.y - height : bar.height + 12
    }

    Popups {
        anchors.fill: parent
        page: webPage
        focus: open
    }
}
