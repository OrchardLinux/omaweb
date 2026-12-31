#include "webkitfilterstore.h"

#include <QDir>

namespace omaweb {

namespace {

struct LoadCall {
    QPointer<WebKitFilterStore> self;
    std::function<void(bool)> done;
};

struct CompileCall {
    QPointer<WebKitFilterStore> self;
    std::function<void(bool, const QString &)> done;
};

void keep(WebKitUserContentFilter **slot, WebKitUserContentFilter *filter)
{
    if (*slot)
        webkit_user_content_filter_unref(*slot);
    *slot = filter;
}

} // namespace

WebKitFilterStore::WebKitFilterStore(const QString &storagePath)
{
    QDir().mkpath(storagePath);
    m_store = webkit_user_content_filter_store_new(QFile::encodeName(storagePath).constData());
}

WebKitFilterStore::~WebKitFilterStore()
{
    if (m_filter)
        webkit_user_content_filter_unref(m_filter);
    g_object_unref(m_store);
}

// A resident trim may destroy the store before a GLib completion runs.
void WebKitFilterStore::load(const QString &identifier, std::function<void(bool ok)> done)
{
    auto *call = new LoadCall{this, std::move(done)};
    webkit_user_content_filter_store_load(m_store, identifier.toUtf8().constData(), nullptr,
        [](GObject *source, GAsyncResult *result, gpointer data) {
            std::unique_ptr<LoadCall> call(static_cast<LoadCall *>(data));
            GError *error = nullptr;
            WebKitUserContentFilter *filter = webkit_user_content_filter_store_load_finish(
                WEBKIT_USER_CONTENT_FILTER_STORE(source), result, &error);
            g_clear_error(&error);
            if (!call->self) {
                if (filter)
                    webkit_user_content_filter_unref(filter);
                return;
            }
            if (filter)
                keep(&call->self->m_filter, filter);
            call->done(filter != nullptr);
        },
        call);
}

void WebKitFilterStore::compile(const QString &identifier, const QString &path,
                                std::function<void(bool ok, const QString &error)> done)
{
    auto *call = new CompileCall{this, std::move(done)};
    GFile *file = g_file_new_for_path(QFile::encodeName(path).constData());
    webkit_user_content_filter_store_save_from_file(m_store, identifier.toUtf8().constData(), file, nullptr,
        [](GObject *source, GAsyncResult *result, gpointer data) {
            std::unique_ptr<CompileCall> call(static_cast<CompileCall *>(data));
            GError *error = nullptr;
            WebKitUserContentFilter *filter = webkit_user_content_filter_store_save_from_file_finish(
                WEBKIT_USER_CONTENT_FILTER_STORE(source), result, &error);
            const QString message = error ? QString::fromUtf8(error->message) : QString();
            g_clear_error(&error);
            if (!call->self) {
                if (filter)
                    webkit_user_content_filter_unref(filter);
                return;
            }
            if (filter)
                keep(&call->self->m_filter, filter);
            call->done(filter != nullptr, message);
        },
        call);
    g_object_unref(file);
}

void WebKitFilterStore::removeAllExcept(const QString &identifier)
{
    auto *keepId = new QByteArray(identifier.toUtf8());
    webkit_user_content_filter_store_fetch_identifiers(m_store, nullptr,
        [](GObject *source, GAsyncResult *result, gpointer data) {
            std::unique_ptr<QByteArray> keepId(static_cast<QByteArray *>(data));
            auto *store = WEBKIT_USER_CONTENT_FILTER_STORE(source);
            gchar **identifiers = webkit_user_content_filter_store_fetch_identifiers_finish(store, result);
            for (gchar **id = identifiers; id && *id; ++id) {
                if (*keepId != *id)
                    webkit_user_content_filter_store_remove(store, *id, nullptr, [](GObject *source, GAsyncResult *result, gpointer) {
                        webkit_user_content_filter_store_remove_finish(WEBKIT_USER_CONTENT_FILTER_STORE(source), result, nullptr);
                    }, nullptr);
            }
            g_strfreev(identifiers);
        },
        keepId);
}

} // namespace omaweb
