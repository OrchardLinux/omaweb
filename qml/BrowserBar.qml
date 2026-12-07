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
        y: 8
        width: parent.width - 2 * x
        height: 46

        BarCell {
            id: back
            icon: "arrow-left"
            shown: bar.controls && bar.page.canGoBack
            buttonName: qsTr("Back")
            onClicked: bar.page.goBack()
        }
        BarCell {
            id: forward
            x: back.width
            icon: "arrow-right"
            shown: bar.controls && bar.page.canGoForward
            buttonName: qsTr("Forward")
            onClicked: bar.page.goForward()
        }

        Rectangle {
            id: field
            x: back.width + forward.width
            height: 46
            width: row.width - back.width - forward.width - js.width - reload.width
            color: Theme.field
            border.width: 1
            border.color: bar.editing ? Theme.accent : Theme.line

            readonly property bool searchLook: bar.editing || !bar.started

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
                color: Theme.bright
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
            // Long addresses end in "…" while not typing.
            T {
                anchors.fill: input
                text: input.text
                visible: !input.activeFocus && input.text !== "" && input.contentWidth > input.width
                Rectangle { anchors.fill: parent; color: field.color; z: -1 }
            }
            T {
                anchors.fill: input
                text: qsTr("Search or enter address")
                color: Theme.sec
                visible: input.text === "" && input.preeditText === ""
            }
        }

        BarCell {
            id: js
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
}
