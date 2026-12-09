// A bare glyph in a 40 x 46 touch cell: Back, Forward, page options,
// Reload/Stop, the download row's cancel and retry.
import QtQuick
import Omaweb

Item {
    id: button

    property alias icon: glyph.name
    property alias color: glyph.color
    signal clicked()

    implicitWidth: 40
    implicitHeight: 46
    Accessible.role: Accessible.Button
    Accessible.onPressAction: button.clicked()

    Rectangle {
        anchors.fill: parent
        color: Theme.pressed
        visible: area.pressed
    }
    Icon {
        id: glyph
        anchors.centerIn: parent
    }
    MouseArea {
        id: area
        anchors.fill: parent
        onClicked: button.clicked()
    }
}
