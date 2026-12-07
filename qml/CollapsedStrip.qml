// PROVISIONAL look (the design is being drawn): the phone bar collapsed
// into a thin strip at the bottom that shows only the site's domain. A tap
// expands the bar again. Its height is the page's permanently reserved
// bottom space, so the end of a page is never hidden behind it.
import QtQuick
import Omaweb

Rectangle {
    id: strip

    required property WebView page
    // Room for a phone's rounded corners and home indicator.
    property real bottomInset: 0
    signal tapped()

    implicitHeight: 28 + bottomInset
    color: Theme.bg

    Rectangle {
        width: parent.width
        height: 1
        color: Theme.line
    }
    T {
        anchors.horizontalCenter: parent.horizontalCenter
        y: 0
        height: 28
        width: Math.min(implicitWidth, parent.width - 32)
        font.pixelSize: 12
        color: Theme.sec
        text: strip.page.siteHost !== "" ? strip.page.siteHost : strip.page.displayUrl
    }
    Rectangle {
        visible: strip.page.loading
        height: 2
        width: parent.width * Math.max(0.05, strip.page.progress)
        color: Theme.accent
    }
    MouseArea {
        anchors.fill: parent
        Accessible.role: Accessible.Button
        Accessible.name: qsTr("Show the address bar")
        onClicked: strip.tapped()
    }
}
