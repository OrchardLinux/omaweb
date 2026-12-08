// The bar (expose.pen, "Omaweb"): Back, Forward (only when there is
// somewhere to go), the address field, the JavaScript button and
// Reload/Stop, with a 2 pt progress line on the edge next to the page.
// A long press on Reload opens the page menu.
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
    // A phone's room for its rounded corners and home indicator (from the
    // screen alone). Under the full bar except while typing, when the bar
    // sits on the keyboard; under the strip always.
    property real homeInset: 0

    // Typing: the field has the focus. Its focus, not its activeFocus: that
    // goes whenever the window is briefly inactive, and coming back must not
    // count as a new start (reloading the address over what was typed, and
    // the bar's layout moving under the fingers).
    readonly property bool editing: input.focus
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
    readonly property real stripHeight: stripContent + Math.max(0, homeInset - 8)
    // The address slides to the centre over the collapse (false: it moves
    // there at once).
    property bool addressSlides: true
    readonly property real shift: (implicitHeight - stripHeight) * collapse
    readonly property real buttonsLeft: Math.max(0, 1 - collapse / 0.75)
    readonly property real boxLeft: Math.max(0, Math.min(1, 2 - 2 * collapse))
    signal expandRequested()
    // A long press on Reload: the page menu (desktop pages, WebGPU).
    signal pageMenuRequested()

    transform: Translate { y: bar.shift }

    function focusAddress() {
        input.forceActiveFocus()
        input.selectAll()
    }

    implicitHeight: 8 + 46 + (atBottom && !editing ? Math.max(8, homeInset) : 8)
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
            EditField {
                id: input
                selectAllOnFocus: true
                x: field.searchLook ? 42 : 14
                Behavior on x { NumberAnimation { duration: 130; easing.type: Easing.OutCubic } }
                width: parent.width - x - 14
                height: parent.height
                verticalAlignment: TextInput.AlignVCenter
                // Drawn only while typing; otherwise the label below shows
                // the address.
                color: focus ? Theme.bright : "transparent"
                selectionColor: Theme.accent
                selectedTextColor: Theme.accentFg
                font.family: Theme.font
                font.pixelSize: 14
                clip: true
                autoScroll: focus
                inputMethodHints: Qt.ImhUrlCharactersOnly | Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                caretColor: Theme.bright
                Accessible.name: qsTr("Address or search")
                // Only the address while not typing; the whole URL to edit.
                Binding on text {
                    value: bar.page.displayUrl
                    when: !input.focus
                    restoreMode: Binding.RestoreNone
                }
                // Once per start of typing; a window that was inactive for a
                // moment keeps what was typed.
                onFocusChanged: {
                    if (focus) {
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
            // The address while not typing, in three pieces so that nothing
            // swaps mid-collapse: what the strip drops (subdomains before the
            // domain; port, path and query after it) narrows to nothing and
            // fades by 75 % of the way, while the domain shrinks from 14 to
            // 12 pt and slides to the centre. Expanding runs the same way back.
            // A long address gives up its path first, then its subdomains
            // (from the left); the domain is cut last.
            Item {
                id: label
                readonly property real size: 1 - (2 / 14) * bar.collapse
                readonly property real going: Math.max(0, 1 - bar.collapse / 0.75)
                readonly property real centring: bar.addressSlides ? bar.collapse : (bar.collapse > 0 ? 1 : 0)
                readonly property real room: Math.max(0, (field.width - 28) / size)
                readonly property real domainFull: Math.min(domainText.implicitWidth, room)
                readonly property real prefixFull: Math.min(prefixText.implicitWidth, Math.max(0, room - domainFull))
                readonly property real suffixFull: Math.min(suffixText.implicitWidth, Math.max(0, room - domainFull - prefixFull))
                readonly property color tint: Qt.rgba(Theme.bright.r + (Theme.fg.r - Theme.bright.r) * bar.collapse,
                                                      Theme.bright.g + (Theme.fg.g - Theme.bright.g) * bar.collapse,
                                                      Theme.bright.b + (Theme.fg.b - Theme.bright.b) * bar.collapse, 1)
                visible: !input.focus && bar.page.displayUrl !== ""
                height: parent.height
                width: prefixBox.width + domainFull + suffixBox.width
                scale: size
                transformOrigin: Item.Left
                // The domain moves in one straight line, by the same progress
                // as everything else, from where it rests in the full bar
                // (the layout with every shown button at full width) to the
                // strip's centre; the label is placed around it. The field's
                // own edge, which the buttons push while they narrow or grow,
                // plays no part, so the address never overshoots either way.
                readonly property real fieldRestX: 44 * back.openness + 44 * forward.openness
                readonly property real roomRest: Math.max(0, row.width - fieldRestX - 44 * js.openness - 44 * reload.openness - 28)
                readonly property real domainRest: Math.min(domainText.implicitWidth, roomRest)
                readonly property real prefixRest: Math.min(prefixText.implicitWidth, Math.max(0, roomRest - domainRest))
                readonly property real domainStart: fieldRestX + 14 + prefixRest
                readonly property real domainEnd: (row.width - Math.min(domainText.implicitWidth, (row.width - 28) * 14 / 12) * 12 / 14) / 2
                readonly property real domainX: domainStart + (domainEnd - domainStart) * centring
                x: domainX - prefixBox.width * size - field.x

                // Tests: where the domain is on screen, at a held collapse.
                Timer {
                    running: OmawebApp.testCollapse >= 0 && label.visible
                    interval: 3000
                    onTriggered: console.info("omaweb test: collapse " + bar.collapse.toFixed(2) + " domain x "
                                              + domainText.mapToItem(null, 0, 0).x.toFixed(1))
                }
                Item {
                    id: prefixBox
                    width: label.prefixFull * label.going
                    height: parent.height
                    clip: true
                    T {
                        id: prefixText
                        anchors.right: parent.right
                        width: label.prefixFull
                        height: parent.height
                        elide: Text.ElideLeft
                        // Cut short, it still ends right at the domain.
                        horizontalAlignment: Text.AlignRight
                        color: label.tint
                        opacity: label.going
                        text: bar.page.addressPrefix
                    }
                }
                T {
                    id: domainText
                    x: prefixBox.width
                    width: label.domainFull
                    height: parent.height
                    color: label.tint
                    text: bar.page.addressDomain
                }
                Item {
                    id: suffixBox
                    x: prefixBox.width + label.domainFull
                    width: label.suffixFull * label.going
                    height: parent.height
                    clip: true
                    T {
                        id: suffixText
                        width: label.suffixFull
                        height: parent.height
                        color: label.tint
                        opacity: label.going
                        text: bar.page.addressSuffix
                    }
                }
            }
            T {
                anchors.fill: input
                text: qsTr("Search or enter address")
                color: Theme.sec
                visible: input.text === "" && input.preeditText === "" && (input.focus || bar.page.displayUrl === "")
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
            holdable: true
            onClicked: bar.stopShown ? bar.page.stop() : bar.page.reload()
            onPressAndHold: bar.pageMenuRequested()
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
