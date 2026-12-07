// PLACEHOLDER: a plain bar to exercise the engine (back, forward, address,
// JavaScript switch, reload/stop, progress). It is not the designed UI and
// is replaced by it; keep it plain and do not style it.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Omaweb

Rectangle {
    id: bar

    required property WebView page

    function focusAddress() {
        address.forceActiveFocus()
        address.selectAll()
    }

    implicitHeight: row.implicitHeight + progress.height
    color: "#eeeeee"

    RowLayout {
        id: row
        anchors.left: parent.left
        anchors.right: parent.right
        spacing: 0

        ToolButton {
            text: "‹"
            enabled: bar.page.canGoBack
            Accessible.name: "Back"
            onClicked: bar.page.goBack()
        }
        ToolButton {
            text: "›"
            visible: bar.page.canGoForward
            Accessible.name: "Forward"
            onClicked: bar.page.goForward()
        }
        TextField {
            id: address
            Layout.fillWidth: true
            placeholderText: "Search or enter address"
            inputMethodHints: Qt.ImhUrlCharactersOnly | Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
            Accessible.name: "Address or search"
            Binding on text {
                value: bar.page.url
                when: !address.activeFocus
                restoreMode: Binding.RestoreNone
            }
            onAccepted: {
                bar.page.openAddress(text)
                bar.page.forceActiveFocus()
            }
        }
        ToolButton {
            text: bar.page.javascriptEnabled ? "JS" : "JS ×"
            enabled: bar.page.siteHost !== ""
            Accessible.name: (bar.page.javascriptEnabled ? "Disable" : "Enable") + " JavaScript on " + bar.page.siteHost
            onClicked: bar.page.toggleJavaScript()
        }
        ToolButton {
            text: bar.page.loading ? "×" : "↻"
            Accessible.name: bar.page.loading ? "Stop" : "Reload"
            onClicked: bar.page.reloadOrStop()
        }
    }

    ProgressBar {
        id: progress
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: row.bottom
        height: 3
        visible: bar.page.loading
        value: bar.page.progress
    }
}
