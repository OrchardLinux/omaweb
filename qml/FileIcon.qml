// The icon theme's 36 pt icon for a kind of file, or a line glyph when
// the theme has none.
import QtQuick
import Omaweb

Item {
    id: fileIcon

    property string mimeType
    // An icon name instead of a MIME type ("folder", the file manager).
    property string iconName
    property string fallback: mimeType.startsWith("image/") ? "image"
        : mimeType.startsWith("text/") || mimeType === "application/pdf" ? "file-text" : "file"

    implicitWidth: 36
    implicitHeight: 36

    Image {
        id: themed
        anchors.fill: parent
        sourceSize: Qt.size(36, 36)
        asynchronous: true
        readonly property string wanted: fileIcon.iconName || fileIcon.mimeType
        // Asked for only where the theme has it: no warning for the rest.
        source: wanted !== "" && fileIcon.visible && OmawebApp.hasIcon(wanted)
            ? "image://fileicons/" + encodeURIComponent(wanted) : ""
    }
    Icon {
        anchors.centerIn: parent
        size: 22
        name: fileIcon.fallback
        visible: themed.status !== Image.Ready
    }
}
