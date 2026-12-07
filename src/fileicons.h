// image://fileicons/<MIME type>: the icon theme's icon for a kind of file
// (the files a picker offers, a download). No icon: an error, and the UI
// shows its line glyph instead.
#pragma once

#include <QQuickImageProvider>

namespace omaweb {

class FileIcons : public QQuickImageProvider
{
public:
    FileIcons();
    QPixmap requestPixmap(const QString &id, QSize *size, const QSize &requestedSize) override;
};

} // namespace omaweb
