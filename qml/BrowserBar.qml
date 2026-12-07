// The bar (expose.pen, "Omaweb"): Back, Forward (only when there is
// somewhere to go), the address field, the JavaScript button and
// Reload/Stop, with a 2 pt progress line on the edge next to the page.
// Phones carry it at the bottom, iPads at the top (atBottom).
//
// Start: only the field, "Search or enter address". Typing: the field takes
// the whole bar (accent outline, search glyph) and the buttons go away;
// Enter opens the address or searches, a tap on the page leaves typing.
import QtQuick
import Omaweb

Rectangle {
    id: bar

    required property WebView page
    property bool atBottom: true
    // Extra room under the controls (a phone's rounded corners and home
    // indicator), none while the keyboard is up.
    property real bottomInset: 0

    readonly property bool editing: input.activeFocus
    readonly property bool started: page.url !== "" && page.url !== "about:blank"
    readonly property bool controls: started && !editing

    // Phones: 0 is the full bar, 1 the collapsed strip (expose.pen, "Omaweb
    // collapsing bar"); the window animates it. The bar keeps its size and
    // moves down by shift (a transform), so the page never relayouts; inside
    // it the buttons narrow and fade by 75 %, the field's box dissolves
    // after half way and the address shrinks from 14 to 12 pt and centres.
    property real collapse: 0
    // The strip: as tall as the shell's status bar, plus the home-indicator
    // room the full bar has. This is also the page's reserved bottom space.
    property real stripContent: 24
    readonly property real stripHeight: stripContent + Math.max(0, bottomInset - 8)
    // The address slides to the centre over the collapse (false: it moves
    // there at once).
    property bool addressSlides: true
    readonly property real shift: (implicitHeight - stripHeight) * collapse
    readonly property real buttonsLeft: Math.max(0, 1 - collapse / 0.75)
    readonly property real boxLeft: Math.max(0, Math.min(1, 2 - 2 * collapse))
    signal expandRequested()

    transform: Translate { y: bar.shift }

    function focusAddress() {
        input.forceActiveFocus()
        input.selectAll()
    }

    implicitHeight: 8 + 46 + (atBottom ? Math.max(8, bottomInset) : 8)
    color: Theme.bg

    // The hairline toward the page.
    Rectangle {
        width: parent.width
        height: 1
        color: Theme.line
        y: bar.atBottom ? 0 : parent.height - 1
    }

    // Reload turns into Stop only for a load that lasts: shown after 300 ms
    // of loading, then kept at least 300 ms, so quick navigations never
    // flicker between the two.
    property bool stopShown: false
    property bool stopHeld: false
    Timer {
        id: stopDelay
        interval: 300
        onTriggered: {
            if (bar.page.loading) {
                bar.stopShown = true
                bar.stopHeld = true
                stopHold.restart()
            }
        }
    }
    Timer {
        id: stopHold
        interval: 300
        onTriggered: {
            bar.stopHeld = false
            if (!bar.page.loading)
                bar.stopShown = false
        }
    }
    Connections {
        target: bar.page
        function onLoadingChanged() {
            if (bar.page.loading) {
                stopDelay.restart()
            } else {
                stopDelay.stop()
                if (!bar.stopHeld)
                    bar.stopShown = false
            }
        }
    }

    Item {
        id: row
        x: bar.atBottom ? 8 : 12
        // Collapsing, the row's middle moves to the strip's middle.
        y: 8 - (8 + 23 - bar.stripContent / 2) * bar.collapse
        width: parent.width - 2 * x
        height: 46

        BarCell {
            id: back
            factor: bar.buttonsLeft
            icon: "arrow-left"
            shown: bar.controls && bar.page.canGoBack
            buttonName: qsTr("Back")
            onClicked: bar.page.goBack()
        }
        BarCell {
            id: forward
            factor: bar.buttonsLeft
            x: back.width
            icon: "arrow-right"
            shown: bar.controls && bar.page.canGoForward
            buttonName: qsTr("Forward")
            onClicked: bar.page.goForward()
        }

        Item {
            id: field
            x: back.width + forward.width
            height: 46
            width: row.width - back.width - forward.width - js.width - reload.width

            readonly property bool searchLook: bar.editing || !bar.started
            readonly property color color: Theme.field

            Rectangle {
                anchors.fill: parent
                opacity: bar.boxLeft
                visible: opacity > 0
                color: Theme.field
                border.width: 1
                border.color: bar.editing ? Theme.accent : Theme.line
            }

            Icon {
                id: searchGlyph
                name: "search"
                opacity: field.searchLook ? 1 : 0
                visible: opacity > 0
                Behavior on opacity { NumberAnimation { duration: 130 } }
                color: bar.editing ? Theme.accent : Theme.sec
                x: 14
                anchors.verticalCenter: parent.verticalCenter
            }
            TextInput {
                id: input
                x: field.searchLook ? 42 : 14
                Behavior on x { NumberAnimation { duration: 130; easing.type: Easing.OutCubic } }
                width: parent.width - x - 14
                height: parent.height
                verticalAlignment: TextInput.AlignVCenter
                // Drawn only while typing; otherwise the label below shows
                // the address.
                color: activeFocus ? Theme.bright : "transparent"
                selectionColor: Theme.accent
                selectedTextColor: Theme.accentFg
                font.family: Theme.font
                font.pixelSize: 14
                clip: true
                autoScroll: activeFocus
                inputMethodHints: Qt.ImhUrlCharactersOnly | Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                cursorDelegate: Rectangle { width: 2; color: Theme.bright; visible: input.cursorVisible }
                Accessible.name: qsTr("Address or search")
                // Only the address while not typing; the whole URL to edit.
                Binding on text {
                    value: bar.page.displayUrl
                    when: !input.activeFocus
                    restoreMode: Binding.RestoreNone
                }
                onActiveFocusChanged: {
                    if (activeFocus) {
                        text = bar.page.url === "about:blank" ? "" : bar.page.url
                        selectAll()
                    } else {
                        cursorPosition = 0
                    }
                }
                onAccepted: {
                    bar.page.openAddress(text)
                    bar.page.forceActiveFocus()
                }
                Keys.onEscapePressed: bar.page.forceActiveFocus()
            }
            // The address while not typing: left at 14 pt in the bar, the
            // domain alone, centred at 12 pt, in the strip. Long ones end in "…".
            T {
                id: label
                readonly property real size: 1 - (2 / 14) * bar.collapse
                readonly property real centring: bar.addressSlides ? bar.collapse : (bar.collapse > 0 ? 1 : 0)
                visible: !input.activeFocus && text !== ""
                text: bar.collapse > 0 && bar.page.siteHost !== "" ? bar.page.siteHost : bar.page.displayUrl
                width: Math.min(implicitWidth, (field.width - 28) / size)
                height: parent.height
                scale: size
                transformOrigin: Item.Left
                x: 14 + ((field.width - width * size) / 2 - 14) * centring
                color: Qt.rgba(Theme.bright.r + (Theme.fg.r - Theme.bright.r) * bar.collapse,
                               Theme.bright.g + (Theme.fg.g - Theme.bright.g) * bar.collapse,
                               Theme.bright.b + (Theme.fg.b - Theme.bright.b) * bar.collapse, 1)
            }
            T {
                anchors.fill: input
                text: qsTr("Search or enter address")
                color: Theme.sec
                visible: input.text === "" && input.preeditText === "" && (input.activeFocus || label.text === "")
            }
        }

        BarCell {
            id: js
            factor: bar.buttonsLeft
            x: field.x + field.width
            fieldOnRight: false
            icon: "code"
            // Off: the same glyph dimmed. Nothing else in the bar dims, so
            // dim can only mean off.
            color: bar.page.javascriptEnabled ? Theme.fg : Theme.muted
            shown: bar.controls && bar.page.siteHost !== ""
            buttonName: bar.page.javascriptEnabled ? qsTr("Turn JavaScript off on %1").arg(bar.page.siteHost)
                                                   : qsTr("Turn JavaScript on on %1").arg(bar.page.siteHost)
            onClicked: bar.page.toggleJavaScript()
        }
        BarCell {
            id: reload
            factor: bar.buttonsLeft
            x: js.x + js.width
            fieldOnRight: false
            icon: bar.stopShown ? "x" : "rotate-cw"
            shown: bar.controls
            buttonName: bar.stopShown ? qsTr("Stop") : qsTr("Reload")
            onClicked: bar.stopShown ? bar.page.stop() : bar.page.reload()
        }
    }

    Rectangle {
        id: progress
        height: 2
        y: bar.atBottom ? 0 : parent.height - 2
        width: parent.width * Math.max(0.05, bar.page.progress)
        color: Theme.accent
        visible: bar.page.loading && !bar.editing
    }

    // Collapsed, the whole strip is one target: a tap brings the bar back.
    MouseArea {
        anchors.left: parent.left
        anchors.right: parent.right
        height: bar.stripHeight
        enabled: bar.collapse > 0.99
        visible: enabled
        Accessible.role: Accessible.Button
        Accessible.name: qsTr("Show the address bar")
        onClicked: bar.expandRequested()
    }
}
