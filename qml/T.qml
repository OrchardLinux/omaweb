// Text in the shell's font. Always plain text: page titles, hosts and
// messages come from web pages.
import QtQuick
import Omaweb

Text {
    textFormat: Text.PlainText
    color: Theme.bright
    font.family: Theme.font
    font.pixelSize: 14
    elide: Text.ElideRight
    verticalAlignment: Text.AlignVCenter
}
