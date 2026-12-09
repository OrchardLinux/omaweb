// A 38 pt menu row (the launcher's App Menu): an optional 15 pt glyph, a
// 12 pt label, an accent check on the chosen option. A detail (what the
// row applies to) goes on a second, smaller line, elided in the middle.
import QtQuick
import Omaweb

Item {
    id: row

    property alias text: label.text
    property string detail
    property string icon
    property bool checked: false
    // A group heading inside a <select>: not an option.
    property bool heading: false
    signal clicked()

    implicitHeight: detail === "" ? 38 : 48
    opacity: enabled || heading ? 1 : 0.5
    Accessible.role: heading ? Accessible.StaticText : Accessible.MenuItem
    Accessible.name: detail === "" ? label.text : label.text + " " + detail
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
    Column {
        x: glyph.visible ? 35 : 10
        width: parent.width - x - (check.visible ? 35 : 10)
        anchors.verticalCenter: parent.verticalCenter
        spacing: 2
        T {
            id: label
            width: parent.width
            font.pixelSize: 12
            font.bold: row.heading
            color: row.heading ? Theme.sec : Theme.bright
        }
        T {
            visible: row.detail !== ""
            width: parent.width
            text: row.detail
            font.pixelSize: 10
            color: Theme.sec
            elide: Text.ElideMiddle
        }
    }
    Icon {
        id: check
        visible: row.checked
        name: "check"
        size: 15
        color: Theme.accent
        x: parent.width - 25
        anchors.verticalCenter: parent.verticalCenter
    }
    MouseArea {
        id: area
        anchors.fill: parent
        enabled: row.enabled && !row.heading
        onClicked: row.clicked()
    }
}
