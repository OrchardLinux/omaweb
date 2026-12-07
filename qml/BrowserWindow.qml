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

    // Phones: the bar floats over the page and collapses into a thin strip
    // while the page is scrolled down (a finger moving up), coming back when
    // it scrolls up or the strip is tapped. Only the bar's position and
    // opacity animate; the page keeps its size, so nothing relayouts per
    // frame. It stays out while typing, loading a new page or on a
    // stand-still page (start, error).
    property bool collapsed: false
    readonly property bool canCollapse: phone && bar.started && !bar.editing && webPage.errorKind === ""
    readonly property bool showStrip: collapsed && canCollapse

    function focusAddress() {
        collapsed = false
        bar.focusAddress()
    }

    Connections {
        target: webPage
        function onDragged(direction) { window.collapsed = direction > 0 }
        function onLoadingChanged() { if (webPage.loading) window.collapsed = false }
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
        anchors.bottom: parent.bottom
        // On phones the bar floats; the page always keeps the strip's height
        // free at the bottom (or the whole bar before there is a page).
        anchors.bottomMargin: window.phone ? (bar.started ? strip.height : bar.height) : 0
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
        transform: Translate {
            y: window.showStrip ? bar.height : 0
            Behavior on y { NumberAnimation { duration: 150; easing.type: Easing.OutCubic } }
        }
        opacity: window.showStrip ? 0 : 1
        Behavior on opacity { NumberAnimation { duration: 150 } }
        enabled: !window.showStrip
    }

    CollapsedStrip {
        id: strip
        visible: window.phone && opacity > 0
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        page: webPage
        bottomInset: Math.max(0, window.homeInset - 8)
        opacity: window.showStrip ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: 150 } }
        enabled: window.showStrip
        onTapped: window.collapsed = false
    }

    DownloadRow {
        page: webPage
        phone: window.phone
        width: window.phone ? parent.width : 380
        x: window.phone ? 0 : parent.width - width - 12
        // Above whichever of bar or strip is out.
        y: window.phone ? parent.height - (window.showStrip ? strip.height : bar.height) - height : bar.height + 12
        Behavior on y { enabled: window.phone; NumberAnimation { duration: 150; easing.type: Easing.OutCubic } }
    }

    Popups {
        anchors.fill: parent
        page: webPage
        focus: open
    }
}
