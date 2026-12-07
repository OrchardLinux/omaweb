// The newest download: on phones a strip just above the bar, on iPads a
// card at the top right under the bar (where banners go). Running: the
// received size and a cancel glyph over a 2 pt progress line; finished:
// Open; failed: retry.
import QtQuick
import Omaweb

Rectangle {
    id: row

    required property WebView page
    property bool phone: true
    readonly property string state_: page.downloadState

    function megabytes(bytes) {
        return (bytes / 1048576).toLocaleString(Qt.locale(), "f", bytes >= 10485760 ? 0 : 1)
    }

    visible: state_ !== ""
    height: 62
    color: Theme.card
    border.width: 1
    border.color: Theme.line

    // A finished or failed row goes away by itself after a while.
    Timer {
        running: row.state_ === "finished" || row.state_ === "failed"
        interval: 10000
        onTriggered: row.page.dismissDownload()
    }

    Row {
        x: 12
        anchors.verticalCenter: parent.verticalCenter
        width: parent.width - 20
        spacing: 12

        FileIcon {
            anchors.verticalCenter: parent.verticalCenter
            mimeType: row.page.downloadMimeType
        }
        Column {
            anchors.verticalCenter: parent.verticalCenter
            width: parent.width - 36 - trailing.width - 2 * parent.spacing
            spacing: 3
            T {
                width: parent.width
                text: row.page.downloadName
            }
            T {
                width: parent.width
                font.pixelSize: 11
                color: row.state_ === "failed" ? Theme.red : Theme.sec
                text: row.state_ === "failed" ? qsTr("Failed")
                    : row.state_ === "finished" ? qsTr("%1 MB").arg(row.megabytes(row.page.downloadTotal))
                    : row.page.downloadTotal > 0 ? qsTr("%1 of %2 MB").arg(row.megabytes(row.page.downloadReceived)).arg(row.megabytes(row.page.downloadTotal))
                    : qsTr("%1 MB").arg(row.megabytes(row.page.downloadReceived))
            }
        }
        Item {
            id: trailing
            anchors.verticalCenter: parent.verticalCenter
            width: row.state_ === "finished" ? open.width : 40
            height: 46
            GlyphButton {
                visible: row.state_ === "running"
                icon: "x"
                Accessible.name: qsTr("Cancel download")
                onClicked: row.page.cancelDownload()
            }
            GlyphButton {
                visible: row.state_ === "failed"
                icon: "rotate-cw"
                Accessible.name: qsTr("Try again")
                onClicked: row.page.retryDownload()
            }
            DialogButton {
                id: open
                visible: row.state_ === "finished"
                text: qsTr("Open")
                onClicked: row.page.openDownload()
            }
        }
    }

    Rectangle {
        visible: row.state_ === "running"
        height: 2
        y: row.phone ? 0 : parent.height - 2
        width: parent.width * row.page.downloadProgress
        color: Theme.accent
    }
}
