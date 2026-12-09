// A video can't play because codecs are missing (expose.pen, "Omaweb video
// codecs"): on phones a strip just above the bar, on iPads a card at the
// top right under the bar, where the download row goes. Install starts
// Omarchy A's package install (its own password window); once the codecs
// are in, Reload loads the page again with them. The two states cross-fade
// in 130 ms and the strip follows their height.
import QtQuick
import Omaweb

Rectangle {
    id: strip

    required property WebView page
    property bool phone: true
    // "missing", "installing" or "installed"
    property string state_: "missing"
    readonly property bool installed: state_ === "installed"

    implicitHeight: Math.max(46, installed ? installedText.implicitHeight : missingText.implicitHeight) + 16
    height: implicitHeight
    Behavior on height { NumberAnimation { duration: 130; easing.type: Easing.OutCubic } }
    color: Theme.card
    // Phones: a hairline toward the page; iPads: an outlined card.
    border.width: phone ? 0 : 1
    border.color: Theme.cardBorder
    Rectangle {
        visible: strip.phone
        width: parent.width
        height: 1
        color: Theme.line
    }

    component Content: Item {
        id: content
        property bool current
        property string icon
        property alias name: nameText.text
        property alias status: statusText.text
        property alias action: button.text
        property alias column: textColumn
        property bool busy: false
        signal act()

        anchors.fill: parent
        opacity: current ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: 130; easing.type: Easing.OutCubic } }
        visible: opacity > 0

        Item {
            x: 12
            width: 36
            height: 36
            anchors.verticalCenter: parent.verticalCenter
            Icon {
                anchors.centerIn: parent
                name: content.icon
            }
        }
        Column {
            id: textColumn
            x: 60
            width: button.x - 12 - x
            anchors.verticalCenter: parent.verticalCenter
            spacing: 3
            T {
                id: nameText
                width: parent.width
                wrapMode: Text.Wrap
                elide: Text.ElideNone
            }
            T {
                id: statusText
                visible: text !== ""
                width: parent.width
                wrapMode: Text.Wrap
                elide: Text.ElideNone
                font.pixelSize: 11
                color: Theme.sec
            }
        }
        DialogButton {
            id: button
            x: parent.width - 8 - width
            anchors.verticalCenter: parent.verticalCenter
            // While the install runs (and its password window is up), the
            // button takes no taps; it looks the same.
            enabled: content.current && !content.busy
            onClicked: content.act()
        }
    }

    Content {
        id: missingContent
        current: !strip.installed
        busy: strip.state_ === "installing"
        icon: "video-off"
        name: qsTr("Video can't play")
        status: qsTr("It needs codecs that aren't installed")
        action: qsTr("Install")
        onAct: strip.page.installCodecs()
    }
    Content {
        id: installedContent
        current: strip.installed
        icon: "video"
        name: qsTr("Codecs installed")
        action: qsTr("Reload")
        onAct: strip.page.reloadWithCodecs()
    }
    readonly property Item missingText: missingContent.column
    readonly property Item installedText: installedContent.column
}
