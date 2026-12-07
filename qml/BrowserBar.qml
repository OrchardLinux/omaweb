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

    Row {
        id: row
        x: bar.atBottom ? 8 : 12
        y: 8
        width: parent.width - 2 * x
        height: 46
        spacing: 4

        GlyphButton {
            id: back
            icon: "arrow-left"
            visible: bar.controls && bar.page.canGoBack
            Accessible.name: qsTr("Back")
            onClicked: bar.page.goBack()
        }
        GlyphButton {
            id: forward
            icon: "arrow-right"
            visible: bar.controls && bar.page.canGoForward
            Accessible.name: qsTr("Forward")
            onClicked: bar.page.goForward()
        }

        Rectangle {
            id: field
            height: 46
            width: {
                let w = row.width
                for (const b of [back, forward, js, reload]) {
                    if (b.visible)
                        w -= b.width + row.spacing
                }
                return w
            }
            color: Theme.field
            border.width: 1
            border.color: bar.editing ? Theme.accent : Theme.line

            readonly property bool searchLook: bar.editing || !bar.started

            Icon {
                id: searchGlyph
                name: "search"
                visible: field.searchLook
                color: bar.editing ? Theme.accent : Theme.sec
                x: 14
                anchors.verticalCenter: parent.verticalCenter
            }
            TextInput {
                id: input
                x: field.searchLook ? 42 : 14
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

        GlyphButton {
            id: js
            icon: "code"
            // Off: the same glyph dimmed. Nothing else in the bar dims, so
            // dim can only mean off.
            color: bar.page.javascriptEnabled ? Theme.fg : Theme.muted
            visible: bar.controls && bar.page.siteHost !== ""
            Accessible.name: bar.page.javascriptEnabled ? qsTr("Turn JavaScript off on %1").arg(bar.page.siteHost)
                                                        : qsTr("Turn JavaScript on on %1").arg(bar.page.siteHost)
            onClicked: bar.page.toggleJavaScript()
        }
        GlyphButton {
            id: reload
            icon: bar.page.loading ? "x" : "rotate-cw"
            visible: bar.controls
            Accessible.name: bar.page.loading ? qsTr("Stop") : qsTr("Reload")
            onClicked: bar.page.reloadOrStop()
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
