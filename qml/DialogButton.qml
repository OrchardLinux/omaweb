// A 46 pt touch button: primary (accent fill, at most one per pop-up; red
// where it destroys something, Clear) or secondary (outlined).
import QtQuick
import Omaweb

Rectangle {
    id: button

    property alias text: label.text
    property bool primary: false
    property bool destructive: false
    signal clicked()

    implicitHeight: 46
    implicitWidth: label.implicitWidth + 32
    color: primary ? (destructive ? Theme.red : Theme.accent) : (area.pressed ? Theme.pressed : "transparent")
    border.width: primary ? 0 : 1
    border.color: Theme.line
    opacity: primary && area.pressed ? 0.85 : 1
    Accessible.role: Accessible.Button
    Accessible.name: label.text
    Accessible.onPressAction: button.clicked()

    T {
        id: label
        anchors.centerIn: parent
        font.pixelSize: 12
        font.bold: button.primary
        color: button.primary ? (button.destructive ? Theme.redFg : Theme.accentFg) : Theme.fg
    }
    MouseArea {
        id: area
        anchors.fill: parent
        onClicked: button.clicked()
    }
}
