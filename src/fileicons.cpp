#include "fileicons.h"

#include <QIcon>
#include <QMimeDatabase>
#include <QUrl>

namespace omaweb {

FileIcons::FileIcons()
    : QQuickImageProvider(QQuickImageProvider::Pixmap)
{
}

QPixmap FileIcons::requestPixmap(const QString &id, QSize *size, const QSize &requestedSize)
{
    const QIcon icon = lookup(QUrl::fromPercentEncoding(id.toUtf8()));
    const QSize want = requestedSize.isValid() ? requestedSize : QSize(36, 36);
    if (size)
        *size = want;
    return icon.isNull() ? QPixmap() : icon.pixmap(want);
}

QIcon FileIcons::lookup(const QString &name)
{
    QIcon icon;
    // "folder" and the file manager are names; anything with a slash a MIME type.
    if (!name.contains(QLatin1Char('/'))) {
        icon = QIcon::fromTheme(name);
    } else {
        const QMimeType mime = QMimeDatabase().mimeTypeForName(name);
        if (mime.isValid()) {
            icon = QIcon::fromTheme(mime.iconName());
            if (icon.isNull())
                icon = QIcon::fromTheme(mime.genericIconName());
        }
    }
    return icon;
}

} // namespace omaweb
