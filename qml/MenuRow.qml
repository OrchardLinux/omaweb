// A 38 pt menu row (the launcher's App Menu): an optional 15 pt glyph, a
// 12 pt label, an accent check on the chosen option.
import QtQuick
import Omaweb

Item {
    id: row

    property alias text: label.text
    property string icon
    property bool checked: false
    // A group heading inside a <select>: not an option.
    property bool heading: false
    signal clicked()

    implicitHeight: 38
    opacity: enabled || heading ? 1 : 0.5
    Accessible.role: heading ? Accessible.StaticText : Accessible.MenuItem
    Accessible.name: label.text
    Accessible.checked: checked
    Accessible.onPressAction: row.clicked()

    Rectangle {
        anchors.fill: parent
        color: Theme.pressed
        visible: area.pressed
    }
    Icon {
        id: glyph
        visible: row.icon !== ""
        name: row.icon
        size: 15
        x: 10
        anchors.verticalCenter: parent.verticalCenter
    }
    T {
        id: label
        x: glyph.visible ? 35 : 10
        width: parent.width - x - (check.visible ? 34 : 10)
        anchors.verticalCenter: parent.verticalCenter
        font.pixelSize: 12
        font.bold: row.heading
        color: row.heading ? Theme.sec : Theme.bright
    }
    Icon {
        id: check
        visible: row.checked
        name: "check"
        size: 14
        color: Theme.accent
        x: parent.width - 24
        anchors.verticalCenter: parent.verticalCenter
    }
    MouseArea {
        id: area
        anchors.fill: parent
        enabled: row.enabled && !row.heading
        onClicked: row.clicked()
    }
}
