#include "wpeclipboard.h"

#include <QBuffer>
#include <QByteArray>
#include <QClipboard>
#include <QGuiApplication>
#include <QImage>
#include <QMimeData>
#include <QPointer>

#include <cstring>

struct OmawebClipboard {
    WPEClipboard parent_instance;
    QMetaObject::Connection *changes;
    // What a page copied last, while Qt's clipboard still holds it.
    QPointer<QMimeData> *own;
};
struct OmawebClipboardClass {
    WPEClipboardClass parent_class;
};
static GType omaweb_clipboard_get_type();
G_DEFINE_TYPE(OmawebClipboard, omaweb_clipboard, WPE_TYPE_CLIPBOARD)
#define OMAWEB_CLIPBOARD(obj) (G_TYPE_CHECK_INSTANCE_CAST((obj), omaweb_clipboard_get_type(), OmawebClipboard))

static const char pngFormat[] = "image/png";

static bool isPlainText(const char *format)
{
    return g_ascii_strncasecmp(format, "text/plain", strlen("text/plain")) == 0;
}

// Another app's content (or the browser's own Copy link and Copy image).
static GBytes *omawebClipboardRead(WPEClipboard *, const char *format)
{
    const QMimeData *mime = QGuiApplication::clipboard()->mimeData();
    if (!mime)
        return nullptr;
    QByteArray data;
    if (isPlainText(format))
        data = mime->text().toUtf8();
    else
        data = mime->data(QString::fromUtf8(format));
    if (data.isEmpty() && strcmp(format, pngFormat) == 0 && mime->hasImage()) {
        QBuffer buffer(&data);
        buffer.open(QIODevice::WriteOnly);
        qvariant_cast<QImage>(mime->imageData()).save(&buffer, "PNG");
    }
    return data.isEmpty() ? nullptr : g_bytes_new(data.constData(), gsize(data.size()));
}

// isLocal: a page copied something (content), or emptied the clipboard
// (nullptr). The parent class keeps it and answers WebKit's reads from it.
static void omawebClipboardChanged(WPEClipboard *clipboard, GPtrArray *formats, gboolean isLocal, WPEClipboardContent *content)
{
    WPE_CLIPBOARD_CLASS(omaweb_clipboard_parent_class)->changed(clipboard, formats, isLocal, content);
    if (!isLocal)
        return;
    auto *mime = new QMimeData;
    if (content) {
        if (const char *text = wpe_clipboard_content_get_text(content))
            mime->setText(QString::fromUtf8(text));
        for (guint i = 0; formats && i < formats->len; ++i) {
            const auto *format = static_cast<const char *>(g_ptr_array_index(formats, i));
            if (isPlainText(format))
                continue;
            if (GBytes *bytes = wpe_clipboard_content_get_bytes(content, format)) { // transfer none
                gsize size = 0;
                const auto *data = static_cast<const char *>(g_bytes_get_data(bytes, &size));
                mime->setData(QString::fromUtf8(format), QByteArray(data, qsizetype(size)));
            }
        }
    }
    // Before setMimeData(), which may emit dataChanged() at once.
    *OMAWEB_CLIPBOARD(clipboard)->own = mime;
    QGuiApplication::clipboard()->setMimeData(mime);
}

// Qt's clipboard changed: tell WebKit which formats it can ask for.
static void takeSystemClipboard(OmawebClipboard *self)
{
    const QMimeData *mime = QGuiApplication::clipboard()->mimeData();
    if (mime && mime == self->own->data())
        return; // the page's own copy, coming back from the compositor
    // WPEClipboard finds formats by address: only interned strings work.
    GPtrArray *formats = g_ptr_array_new_null_terminated(8, nullptr, TRUE);
    const auto add = [formats](const char *format) {
        auto *interned = const_cast<char *>(g_intern_string(format));
        if (!g_ptr_array_find(formats, interned, nullptr))
            g_ptr_array_add(formats, interned);
    };
    if (mime) {
        if (mime->hasText()) {
            add("text/plain");
            add("text/plain;charset=utf-8");
        }
        bool image = false;
        const QStringList offered = mime->formats();
        for (const QString &format : offered) {
            const QByteArray name = format.toUtf8();
            image = image || name.startsWith("image/");
            // Not X11's names (UTF8_STRING) nor Qt's own (application/x-qt-image).
            if (name.contains('/') && !isPlainText(name.constData()) && !name.startsWith("application/x-qt-"))
                add(name.constData());
        }
        // Copy image keeps only a QImage: omawebClipboardRead() encodes it.
        if (!image && mime->hasImage())
            add(pngFormat);
    }
    WPE_CLIPBOARD_GET_CLASS(self)->changed(WPE_CLIPBOARD(self), formats, FALSE, nullptr);
    g_ptr_array_unref(formats);
}

static void omawebClipboardFinalize(GObject *object)
{
    auto *self = OMAWEB_CLIPBOARD(object);
    QObject::disconnect(*self->changes);
    delete self->changes;
    delete self->own;
    G_OBJECT_CLASS(omaweb_clipboard_parent_class)->finalize(object);
}

static void omaweb_clipboard_init(OmawebClipboard *self)
{
    self->own = new QPointer<QMimeData>;
    self->changes = new QMetaObject::Connection(QObject::connect(QGuiApplication::clipboard(), &QClipboard::dataChanged,
        qApp, [self] { takeSystemClipboard(self); }));
}

static void omaweb_clipboard_class_init(OmawebClipboardClass *klass)
{
    G_OBJECT_CLASS(klass)->finalize = omawebClipboardFinalize;
    WPE_CLIPBOARD_CLASS(klass)->read = omawebClipboardRead;
    WPE_CLIPBOARD_CLASS(klass)->changed = omawebClipboardChanged;
}

WPEClipboard *omaweb::createClipboard(WPEDisplay *display)
{
    auto *self = OMAWEB_CLIPBOARD(g_object_new(omaweb_clipboard_get_type(), "display", display, nullptr));
    takeSystemClipboard(self); // what was copied before the browser started
    return WPE_CLIPBOARD(self);
}
