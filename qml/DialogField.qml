// A text field inside a dialog: 46 pt, accent outline while typing.
import QtQuick
import Omaweb

Rectangle {
    id: field

    property alias text: input.text
    property alias placeholder: hint.text
    property alias echoMode: input.echoMode
    property alias input: input
    signal accepted()

    implicitHeight: 46
    color: Theme.inset
    border.width: 1
    border.color: input.activeFocus ? Theme.accent : Theme.line

    TextInput {
        id: input
        anchors.fill: parent
        anchors.leftMargin: 12
        anchors.rightMargin: 12
        verticalAlignment: TextInput.AlignVCenter
        color: Theme.bright
        selectionColor: Theme.accent
        selectedTextColor: Theme.accentFg
        font.family: Theme.font
        font.pixelSize: 14
        clip: true
        inputMethodHints: Qt.ImhNoPredictiveText
        cursorDelegate: Rectangle { width: 2; color: Theme.bright; visible: input.cursorVisible }
        onAccepted: field.accepted()
    }
    T {
        id: hint
        anchors.fill: input
        color: Theme.sec
        visible: input.text === "" && input.preeditText === ""
    }
}
