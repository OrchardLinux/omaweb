// What shows instead of a page that could not be loaded, in the shell's
// error style: a 20 pt glyph, a bold title and the detail. Not connected /
// can't reach a site have no button (Reload is in the bar); a certificate
// that cannot be verified blocks the page with Go back and Continue anyway.
import QtQuick
import Omaweb

Rectangle {
    id: errorPage

    required property WebView page
    property bool phone: true
    readonly property bool certificate: page.errorKind === "certificate"

    color: Theme.bg
    visible: page.errorKind !== ""

    // The page underneath gets no taps.
    MouseArea { anchors.fill: parent }

    Column {
        anchors.centerIn: parent
        width: errorPage.certificate ? (errorPage.phone ? errorPage.width - 48 : 320) : errorPage.width - 48
        spacing: 8

        Icon {
            anchors.horizontalCenter: parent.horizontalCenter
            size: 20
            name: errorPage.certificate ? "shield-alert" : errorPage.page.errorKind === "offline" ? "wifi-off" : "globe"
            color: errorPage.certificate ? Theme.red : Theme.sec
        }
        T {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            font.bold: true
            text: errorPage.certificate ? qsTr("Can't verify %1").arg(errorPage.page.errorHost)
                : errorPage.page.errorKind === "offline" ? qsTr("Not connected")
                : qsTr("Can't reach %1").arg(errorPage.page.errorHost)
        }
        T {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            font.pixelSize: 12
            color: Theme.sec
            text: errorPage.page.errorKind === "offline" ? errorPage.page.errorHost : errorPage.page.errorDetail
        }
        Item {
            width: 1
            height: 12
            visible: errorPage.certificate
        }
        DialogButton {
            width: parent.width
            visible: errorPage.certificate
            primary: true
            text: qsTr("Go back")
            onClicked: errorPage.page.leaveErrorPage()
        }
        DialogButton {
            width: parent.width
            visible: errorPage.certificate
            text: qsTr("Continue anyway")
            onClicked: errorPage.page.continueAnyway()
        }
    }
}
