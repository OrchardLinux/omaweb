#include "fileicons.h"

#include <QIcon>
#include <QMimeDatabase>
#include <QPainter>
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

LucideIcons::LucideIcons()
    : QQuickImageProvider(QQuickImageProvider::Pixmap)
    , m_glyphs(QStringLiteral(":/data/lucide.svg"))
{
}

QPixmap LucideIcons::requestPixmap(const QString &id, QSize *size, const QSize &)
{
    const auto parts = id.split(QLatin1Char('/'));
    if (parts.size() != 3 || !m_glyphs.elementExists(parts[0]))
        return {};
    const int pixels = parts[2].toInt();
    const QColor color(QLatin1Char('#') + parts[1]);
    if (pixels <= 0 || !color.isValid())
        return {};
    QPixmap pixmap(pixels, pixels);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.scale(pixels / 24.0, pixels / 24.0);
    // Keep the path in its original position inside the 24-point icon.
    m_glyphs.render(&painter, parts[0], m_glyphs.boundsOnElement(parts[0]));
    painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
    painter.fillRect(QRect(0, 0, 24, 24), color);
    painter.end();
    if (size)
        *size = pixmap.size();
    return pixmap;
}

} // namespace omaweb
