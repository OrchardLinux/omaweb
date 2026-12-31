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
    // need room under the bar for their rounded corners, and have a notch.
    // From the screen alone, never from the keyboard's state (which comes
    // and goes while typing and would move the bar and the page with it).
    readonly property bool notched: phone && Math.max(Screen.width, Screen.height) >= 812
    readonly property real homeInset: notched ? 28 : 8
    // A page's fullscreen (a video), or the test pictures of it.
    readonly property bool pageFullscreen: webPage.pageFullscreen || OmawebApp.testShow.startsWith("fullscreen")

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
        enabled: window.phone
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
        anchors.top: (window.phone || OmawebApp.appMode || window.pageFullscreen) ? parent.top : bar.bottom
        anchors.bottom: parent.bottom
        // On phones the bar floats; the page always keeps the strip's height
        // free at the bottom (or the whole bar before there is a page).
        // In --app mode the browser bar is hidden and the page fills the window.
        anchors.bottomMargin: (OmawebApp.appMode || window.pageFullscreen) ? 0 : (window.phone ? (bar.started ? bar.stripHeight : bar.height) : 0)
        // labwc can scan out a full-output topmost DMA-BUF. Put the page
        // back below Qt before a popup or download row needs to cover it.
        // (The exit button is always there in fullscreen, so for now the
        // page stays below Qt.)
        aboveChrome: pageFullscreen && !popupLoader.popupOpen && !fullscreenExit.visible && downloadState === "" && errorKind === ""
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

    // Fullscreen: the browser's own way out (expose.pen, "Omaweb full-screen
    // video"). Exit full screen is there the whole time; after three seconds
    // without a touch it dims to 35 %, and any touch brings it back. It fades
    // in and out with the fullscreen. Escape works too (WebView).
    Item {
        id: fullscreenExit
        property bool awake: true
        anchors.fill: parent
        opacity: window.pageFullscreen ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: 130; easing.type: Easing.OutCubic } }
        visible: opacity > 0
        function wake() {
            awake = true
            exitDim.restart()
        }
        Connections {
            target: window
            function onPageFullscreenChanged() { if (window.pageFullscreen) fullscreenExit.wake() }
        }
        Timer {
            id: exitDim
            interval: 3000
            running: OmawebApp.testShow === "fullscreen-dimmed"
            onTriggered: fullscreenExit.awake = false
        }
        // Watches touches without taking them: the page still gets each one.
        PointHandler {
            enabled: window.pageFullscreen
            onActiveChanged: if (active) fullscreenExit.wake()
        }
        Rectangle {
            // Clear of the notch: below it upright, beside it sideways.
            readonly property bool upright: window.height >= window.width
            x: window.notched && !upright ? 48 : 16
            y: window.notched && upright ? 48 : 16
            width: exitRow.implicitWidth + 28
            height: 46
            color: Theme.menu
            border.width: 1
            border.color: Theme.line
            opacity: fullscreenExit.awake ? 1 : 0.35
            Behavior on opacity { NumberAnimation { duration: 130; easing.type: Easing.OutCubic } }
            Accessible.role: Accessible.Button
            Accessible.name: exitLabel.text
            Accessible.onPressAction: webPage.exitFullscreen()
            Rectangle {
                anchors.fill: parent
                color: Theme.pressed
                visible: exitArea.pressed
            }
            Row {
                id: exitRow
                x: 14
                anchors.verticalCenter: parent.verticalCenter
                spacing: 10
                Icon {
                    name: "minimize-2"
                    anchors.verticalCenter: parent.verticalCenter
                }
                T {
                    id: exitLabel
                    anchors.verticalCenter: parent.verticalCenter
                    font.pixelSize: 12
                    color: Theme.fg
                    text: qsTr("Exit full screen")
                }
            }
            MouseArea {
                id: exitArea
                anchors.fill: parent
                onClicked: webPage.exitFullscreen()
            }
        }
    }

    BrowserBar {
        id: bar
        // Hidden in --app mode; a fullscreen video has the whole window.
        visible: !OmawebApp.appMode && !window.pageFullscreen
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
        id: downloadRow
        active: OmawebApp.eagerPopups || webPage.downloadState !== ""
        width: window.phone ? parent.width : 380
        x: window.phone ? 0 : parent.width - width - 12
        y: window.phone ? parent.height - bar.height + bar.shift - height : bar.height + 12
        sourceComponent: DownloadRow {
            page: webPage
            phone: window.phone
        }
    }

    // Missing video codecs: the strip slides out from under the bar (from
    // behind it on iPads) in 150 ms, as the bar collapses, and back when it
    // goes; it keeps its last state while it slides away. Above the download
    // row where both are out.
    Item {
        id: codecSlot
        readonly property string state_: OmawebApp.testShow === "codecs" ? "missing"
                                       : OmawebApp.testShow === "codecs-installed" ? "installed" : webPage.codecState
        property string shownState: "missing"
        onState_Changed: if (state_ !== "") shownState = state_
        Component.onCompleted: if (state_ !== "") shownState = state_
        readonly property bool shown: state_ !== "" && !window.pageFullscreen && !OmawebApp.appMode
        property real reveal: shown ? 1 : 0
        Behavior on reveal { NumberAnimation { duration: 150; easing.type: Easing.OutCubic } }
        readonly property real downloadHeight: downloadRow.item && downloadRow.item.visible ? downloadRow.item.height : 0
        visible: reveal > 0
        clip: true
        width: window.phone ? parent.width : 380
        x: window.phone ? 0 : parent.width - width - 12
        height: window.phone ? codecStrip.height : codecStrip.height + 12
        y: window.phone ? parent.height - bar.height + bar.shift - downloadHeight - height
                        : bar.height + (downloadHeight > 0 ? downloadHeight + 12 : 0)
        CodecStrip {
            id: codecStrip
            width: parent.width
            page: webPage
            phone: window.phone
            state_: codecSlot.shownState
            y: window.phone ? (1 - codecSlot.reveal) * height : 12 - (1 - codecSlot.reveal) * (height + 12)
        }
    }

    Loader {
        id: popupLoader
        anchors.fill: parent
        property bool popupOpen: false
        active: OmawebApp.eagerPopups || popupOpen
        focus: popupOpen
        function popup() {
            popupOpen = true
            return item
        }
        sourceComponent: Popups {
            page: webPage
            focus: open
            onClosed: popupLoader.popupOpen = false
        }
    }

    // Tests (CI's pictures): the page options menu or the clear-all
    // question, once the page has had time to load.
    Timer {
        running: OmawebApp.testShow === "page-options" || OmawebApp.testShow === "clear-all"
        interval: 3000
        onTriggered: {
            if (OmawebApp.testShow === "page-options")
                popupLoader.popup().showPageMenu()
            else
                popupLoader.popup().showClearAll()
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
    }
}
