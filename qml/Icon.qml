// A lucide glyph, stroked like the design's icons.
import QtQuick
import Omaweb

Image {
    id: icon
    property string name
    property color color: Theme.fg
    property real size: 18

    width: size
    height: size
    readonly property int pixels: Math.max(1, Math.round(size * Screen.devicePixelRatio))
    source: name && visible ? "image://lucide/" + name + "/" + color.toString().slice(1) + "/" + pixels : ""
}
