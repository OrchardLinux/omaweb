// FilterStore on WebKit's user-content-filter store (WebKitUserContentFilter
// Store.h): compiled filters live in $XDG_CACHE_HOME/omaweb/filters.
#pragma once

#include "../core/filtercache.h"

#include <wpe/webkit.h>
#include <QPointer>

namespace omaweb {

class WebKitFilterStore : public QObject, public FilterStore
{
public:
    explicit WebKitFilterStore(const QString &storagePath);
    ~WebKitFilterStore() override;

    void load(const QString &identifier, std::function<void(bool ok)> done) override;
    void compile(const QString &identifier, const QString &path,
                 std::function<void(bool ok, const QString &error)> done) override;
    void removeAllExcept(const QString &identifier) override;

    // The filter that load() or compile() produced (owned by the store).
    WebKitUserContentFilter *filter() const { return m_filter; }

private:
    WebKitUserContentFilterStore *m_store;
    WebKitUserContentFilter *m_filter = nullptr;
};

} // namespace omaweb
