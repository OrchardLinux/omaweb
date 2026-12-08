// A bar button that comes and goes as a short layout change: its cell
// (40 pt button plus the 4 pt gap toward the field) slides open or shut in
// 130 ms while the glyph fades, and the field's width follows. Only the
// bar repaints, which the 32-bit software path can afford.
import QtQuick
import Omaweb

Item {
    id: cell

    property bool shown: false
    // How much of it the collapsing phone bar leaves (1 full, 0 gone).
    property real factor: 1
    property real openness: shown ? 1 : 0
    Behavior on openness { NumberAnimation { duration: 130; easing.type: Easing.OutCubic } }
    // The gap sits on the side toward the field.
    property bool fieldOnRight: true
    property alias icon: button.icon
    property alias color: button.color
    property string buttonName
    property alias holdable: button.holdable
    signal clicked()
    signal pressAndHold()

    width: 44 * openness * factor
    height: 46
    // Cut only while narrowing: a full button is never clipped.
    clip: width < 43.5
    visible: width > 0.5

    // The glyph keeps to the cell's outer edge, so while the cell narrows
    // it slides under the field's side and never past the end of the bar:
    // the software renderer could leave what was drawn there behind.
    GlyphButton {
        id: button
        x: cell.fieldOnRight ? 0 : cell.width - width
        Accessible.name: cell.buttonName
        opacity: cell.openness * cell.factor
        onClicked: cell.clicked()
        onPressAndHold: cell.pressAndHold()
    }
}
