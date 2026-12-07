// A bar button that comes and goes as a short layout change: its cell
// (40 pt button plus the 4 pt gap toward the field) slides open or shut in
// 130 ms while the glyph fades, and the field's width follows. Only the
// bar repaints, which the 32-bit software path can afford.
import QtQuick
import Omaweb

Item {
    id: cell

    property bool shown: false
    // The gap sits on the side toward the field.
    property bool fieldOnRight: true
    property alias icon: button.icon
    property alias color: button.color
    property string buttonName
    signal clicked()

    width: shown ? 44 : 0
    height: 46
    clip: true
    visible: width > 0
    Behavior on width { NumberAnimation { duration: 130; easing.type: Easing.OutCubic } }

    GlyphButton {
        id: button
        x: cell.fieldOnRight ? 0 : 4
        Accessible.name: cell.buttonName
        opacity: cell.shown ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: 130 } }
        onClicked: cell.clicked()
    }
}
