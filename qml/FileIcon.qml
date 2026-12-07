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
        source: (fileIcon.iconName || fileIcon.mimeType) !== ""
            ? "image://fileicons/" + encodeURIComponent(fileIcon.iconName || fileIcon.mimeType) : ""
    }
    Icon {
        anchors.centerIn: parent
        size: 22
        name: fileIcon.fallback
        visible: themed.status !== Image.Ready
    }
}
