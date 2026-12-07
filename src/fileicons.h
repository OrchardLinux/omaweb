// image://fileicons/<MIME type>: the icon theme's icon for a kind of file
// (the files a picker offers, a download). No icon: an error, and the UI
// shows its line glyph instead.
#pragma once

#include <QIcon>
#include <QQuickImageProvider>

namespace omaweb {

class FileIcons : public QQuickImageProvider
{
public:
    FileIcons();
    QPixmap requestPixmap(const QString &id, QSize *size, const QSize &requestedSize) override;
    // An icon name ("folder", "folio") or a MIME type ("image/png").
    static QIcon lookup(const QString &name);
};

} // namespace omaweb
