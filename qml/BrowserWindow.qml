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
    // From the screen alone, never from the keyboard's state (which comes
    // and goes while typing and would move the bar and the page with it).
    readonly property real homeInset: phone && Math.max(Screen.width, Screen.height) >= 812 ? 28 : 8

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
    title: webPage.title !== "" ? webPage.title : OmawebApp.appTitle
    color: OmawebApp.subsurfacesEnabled ? "transparent" : Theme.bg

    Rectangle {
        anchors.fill: parent
        color: Theme.bg
        visible: OmawebApp.subsurfacesEnabled && (!webPage.subsurfaceActive || webPage.opacity === 0 || webPage.errorKind !== "")
    }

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
        anchors.top: (window.phone || OmawebApp.appMode || pageFullscreen) ? parent.top : bar.bottom
        anchors.bottom: parent.bottom
        // On phones the bar floats; the page always keeps the strip's height
        // free at the bottom (or the whole bar before there is a page).
        // In --app mode the browser bar is hidden and the page fills the window.
        anchors.bottomMargin: (OmawebApp.appMode || pageFullscreen) ? 0 : (window.phone ? (bar.started ? bar.stripHeight : bar.height) : 0)
        // labwc can scan out a full-output topmost DMA-BUF. Put the page
        // back below Qt before a popup or download row needs to cover it.
        aboveChrome: pageFullscreen && !popupLoader.popupOpen && !fullscreenExit.shown && downloadState === "" && errorKind === ""
        focus: true
        // Before the first page: the plain window.
        opacity: url === "" || url === "about:blank" ? 0 : 1
    }

    Loader {
        anchors.fill: webPage
        active: OmawebApp.eagerPopups || webPage.errorKind !== ""
        sourceComponent: ErrorPage {
            page: webPage
            phone: window.phone
        }
    }

    // Fullscreen: the browser's own way out. The exit button shows for three
    // seconds after the page goes fullscreen and again after a tap on the
    // strip along the top edge; Escape works too (WebView).
    Item {
        id: fullscreenExit
        property bool shown: false
        anchors.fill: parent
        visible: webPage.pageFullscreen
        onVisibleChanged: if (visible) reveal()
        function reveal() {
            shown = true
            exitHide.restart()
        }
        Timer {
            id: exitHide
            interval: 3000
            onTriggered: fullscreenExit.shown = false
        }
        MouseArea {
            anchors.left: parent.left
            anchors.right: parent.right
            height: 32
            onClicked: fullscreenExit.reveal()
        }
        Rectangle {
            visible: fullscreenExit.shown
            x: parent.width - width - 12
            y: 12
            width: 40
            height: 40
            radius: 20
            color: Theme.card
            opacity: 0.85
            GlyphButton {
                anchors.centerIn: parent
                icon: "x"
                Accessible.name: qsTr("Leave fullscreen")
                onClicked: webPage.exitFullscreen()
            }
        }
    }

    BrowserBar {
        id: bar
        // Hidden in --app mode; a fullscreen video has the whole window.
        visible: !OmawebApp.appMode && !webPage.pageFullscreen
        layer.enabled: OmawebApp.barLayer
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: window.phone ? undefined : parent.top
        anchors.bottom: window.phone ? parent.bottom : undefined
        page: webPage
        atBottom: window.phone
        homeInset: window.homeInset
        collapse: OmawebApp.testCollapse >= 0 ? OmawebApp.testCollapse : (window.showStrip ? 1 : 0)
        Behavior on collapse { NumberAnimation { duration: 150; easing.type: Easing.OutCubic } }
        onExpandRequested: window.collapsed = false
        onPageMenuRequested: popupLoader.popup().showPageMenu()
    }


    Loader {
        active: OmawebApp.eagerPopups || webPage.downloadState !== ""
        width: window.phone ? parent.width : 380
        x: window.phone ? 0 : parent.width - width - 12
        y: window.phone ? parent.height - bar.height + bar.shift - height : bar.height + 12
        sourceComponent: DownloadRow {
            page: webPage
            phone: window.phone
        }
    }

    Loader {
        id: popupLoader
        anchors.fill: parent
        property bool popupOpen: false
        // An advisory (the codecs notice) waits behind an open menu or dialog.
        property var queuedCodecs: null
        active: OmawebApp.eagerPopups || popupOpen
        focus: popupOpen
        function popup() {
            popupOpen = true
            return item
        }
        function advise(packages) {
            if (popupOpen && item && item.open)
                queuedCodecs = packages
            else
                popup().showMediaPlugins(packages)
        }
        sourceComponent: Popups {
            page: webPage
            focus: open
            onClosed: {
                popupLoader.popupOpen = false
                const queued = popupLoader.queuedCodecs
                popupLoader.queuedCodecs = null
                if (queued)
                    Qt.callLater(() => popupLoader.popup().showMediaPlugins(queued))
            }
        }
    }

    Connections {
        target: webPage
        function onOptionMenuRequested(items) { popupLoader.popup().showOptionMenu(items) }
        function onLinkMenuRequested(uri) { popupLoader.popup().showLinkMenu(uri) }
        function onImageMenuRequested(uri, linkUri) { popupLoader.popup().showImageMenu(uri, linkUri) }
        function onScriptDialogRequested(kind, host, message, defaultText) { popupLoader.popup().showScriptDialog(kind, host, message, defaultText) }
        function onAuthenticationRequested(host, realm, retry) { popupLoader.popup().showAuthentication(host, realm, retry) }
        function onFileChooserRequested(accept, multiple, recent) { popupLoader.popup().showFileChooser(accept, multiple, recent) }
        function onPermissionRequested(kind, host) { popupLoader.popup().showPermission(kind, host) }
        function onMediaPluginsMissing(packages) { popupLoader.advise(packages) }
    }
}
