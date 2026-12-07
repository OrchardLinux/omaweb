// What every browser window shares: the WPE display, WebKit's web context
// and network session (cookies, cache, site data), the content filter and
// the per-site JavaScript list.
#pragma once

#include "../core/filtercache.h"
#include "../core/siteprefs.h"
#include "wpeplatform.h"

#include <wpe/webkit.h>

#include <QObject>
#include <memory>

class QQuickWindow;

namespace omaweb {

class WebKitFilterStore;
class WaylandDisplay;

class BrowserEngine : public QObject
{
    Q_OBJECT
public:
    static BrowserEngine *instance();
    explicit BrowserEngine(QObject *parent = nullptr);
    ~BrowserEngine() override;

    // Creates what does not need a window: the network session, the web
    // context and the content filter (compiled or loaded from the cache).
    // Resident mode calls it at start so the first page opens warm.
    void prepare();
    bool cookiesReady() const { return !m_pendingCookies; }
    bool prepared() const { return m_session != nullptr; }

    // Creates the display on first use, matching the window's Qt Quick
    // renderer: OpenGL (zero-copy DMA-BUF frames) or software (shared-memory
    // frames). Every later window must use the same renderer.
    bool enableWaylandSubsurfaces();
    WaylandDisplay *wayland() const { return m_wayland.get(); }
    bool ensureDisplay(QQuickWindow *window, QString *error);
    WPEDisplay *display() const { return m_display; }
    RenderMode mode() const { return m_mode; }

    WebKitWebContext *webContext() const { return m_context; }
    WebKitNetworkSession *networkSession() const { return m_session; }

    FilterCache *filter() const { return m_filter.get(); }
    WebKitUserContentFilter *compiledFilter() const;
    JavaScriptPrefs &javascript() { return m_javascript; }
    SitePermissions &permissions() { return m_permissions; }

    // About 2 GiB of RAM or less: no back/forward page cache.
    static bool lowMemoryDevice();

    // /usr/share/omaweb, or OMAWEB_DATA_DIR (running from a checkout).
    static QString dataDir();

    static void configureGraphicsEnvironment(bool software);
    static const char *userAgentForWindow(QQuickWindow *window);

Q_SIGNALS:
    void filterChanged();
    void cookiesSeeded();

private:
    void startFilter(const QString &cache);
    void seedCookies(WebKitCookieManager *manager, const QString &path);
    int m_pendingCookies = 0;

    std::unique_ptr<WaylandDisplay> m_wayland;
    WPEDisplay *m_display = nullptr;
    RenderMode m_mode = RenderMode::Software;
    WebKitWebContext *m_context = nullptr;
    WebKitNetworkSession *m_session = nullptr;
    std::unique_ptr<WebKitFilterStore> m_filterStore;
    std::unique_ptr<FilterCache> m_filter;
    JavaScriptPrefs m_javascript;
    SitePermissions m_permissions;
};

} // namespace omaweb
