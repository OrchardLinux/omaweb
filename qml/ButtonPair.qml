// A dialog's buttons: the secondary one (left, outlined) and the primary
// one (right, accent). Without cancelText only the primary one, full width.
import QtQuick
import Omaweb

Row {
    id: pair

    property string cancelText
    property string okText
    signal cancel()
    signal ok()

    spacing: 8

    DialogButton {
        visible: pair.cancelText !== ""
        width: (pair.width - pair.spacing) / 2
        text: pair.cancelText
        onClicked: pair.cancel()
    }
    DialogButton {
        width: pair.cancelText !== "" ? (pair.width - pair.spacing) / 2 : pair.width
        primary: true
        text: pair.okText
        onClicked: pair.ok()
    }
}
