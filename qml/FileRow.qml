// A file in the picker (the launcher's RECENT FILES row): its icon, the
// name and the folder it is in; folders end in a chevron.
import QtQuick
import Omaweb

Item {
    id: row

    property string name
    property string detail
    property alias mimeType: icon.mimeType
    property alias iconName: icon.iconName
    property bool chevron: false
    signal clicked()

    implicitHeight: 52
    Accessible.role: Accessible.Button
    Accessible.name: name
    Accessible.onPressAction: row.clicked()

    Rectangle {
        anchors.fill: parent
        color: Theme.pressed
        visible: area.pressed
    }
    FileIcon {
        id: icon
        anchors.verticalCenter: parent.verticalCenter
        fallback: row.iconName === "folio" || row.iconName === "folder" ? "folder" : (mimeType.startsWith("image/") ? "image" : "file")
    }
    Column {
        x: 50
        width: parent.width - x - (row.chevron ? 28 : 0)
        anchors.verticalCenter: parent.verticalCenter
        spacing: 3
        T {
            width: parent.width
            text: row.name
        }
        T {
            width: parent.width
            visible: row.detail !== ""
            font.pixelSize: 11
            color: Theme.sec
            elide: Text.ElideMiddle
            text: row.detail
        }
    }
    Icon {
        visible: row.chevron
        name: "chevron-right"
        size: 14
        color: Theme.sec
        x: parent.width - 14
        anchors.verticalCenter: parent.verticalCenter
    }
    MouseArea {
        id: area
        anchors.fill: parent
        onClicked: row.clicked()
    }
}
