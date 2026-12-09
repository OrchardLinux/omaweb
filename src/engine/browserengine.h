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
    explicit BrowserEngine(const QString &profileSlug = {}, QObject *parent = nullptr);
    ~BrowserEngine() override;

    // Creates what does not need a window: the network session, the web
    // context and the content filter (compiled or loaded from the cache).
    // Resident mode calls it at start so the first page opens warm.
    void prepare();
#ifdef OMAWEB_DEVELOPER_BUILD
    // Developer builds: seeded cookies are in before the first page loads.
    bool cookiesReady() const { return !m_pendingCookies; }
#endif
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
    DesktopPagesPrefs &desktopPagesPrefs() { return m_desktopPages; }

    // About 2 GiB of RAM or less: no back/forward page cache.
    static bool lowMemoryDevice();

    // /usr/share/omaweb, or OMAWEB_DATA_DIR (running from a checkout).
    static QString dataDir();

    // The optional video packages (the recipe's optdepends) that are not
    // installed, each found by one of its GStreamer plugins; read once, and
    // again with recheck (after the codecs strip installed them).
    static QStringList missingMediaPackages(bool recheck = false);

    // Graphics defaults for small devices, set in the environment before Qt
    // and WebKit read it.
    static void configureGraphicsEnvironment(bool software);

    // Desktop or mobile pages: the site's choice in the page options menu, else the
    // browser's default: the "desktop-pages" setting if there is one, else
    // mobile pages on every device. The user agent follows.
    bool desktopPagesDefault() const;
    bool desktopPages(const QString &host) const;
    QByteArray userAgentFor(const QString &host) const;

    // WebGPU: off unless the user turns it on in the page options menu. Available
    // when this WebKit really gives pages a GPU adapter (probeWebGPU).
    bool webGPUAvailable();
    // Finds out once, in a hidden page, whether WebGPU works with the
    // installed WebKit; the answer is kept until WebKit or wgpu-native
    // changes. Needs the display. Emits webGPUAvailableChanged.
    void probeWebGPU();
    bool webGPU();
    // False (and nothing changes) when the choice cannot be saved.
    bool setWebGPU(bool enabled);

Q_SIGNALS:
    void filterChanged();
    void webGPUChanged();
    void webGPUAvailableChanged();
#ifdef OMAWEB_DEVELOPER_BUILD
    void cookiesSeeded();
#endif

private:
    void finishWebGPUProbe(std::optional<bool> answer);
    QString profileDataDir() const;
    QString profileCacheDir() const;
    void startFilter(const QString &cache);
#ifdef OMAWEB_DEVELOPER_BUILD
    void seedCookies(WebKitCookieManager *manager, const QString &path);
    int m_pendingCookies = 0;
#endif

    QString m_profileSlug;
    std::unique_ptr<WaylandDisplay> m_wayland;
    WPEDisplay *m_display = nullptr;
    RenderMode m_mode = RenderMode::Software;
    WebKitWebContext *m_context = nullptr;
    WebKitNetworkSession *m_session = nullptr;
    std::unique_ptr<WebKitFilterStore> m_filterStore;
    std::unique_ptr<FilterCache> m_filter;
    JavaScriptPrefs m_javascript;
    SitePermissions m_permissions;
    DesktopPagesPrefs m_desktopPages;
    // The "desktop-pages" setting, read once: nothing in the browser writes
    // it (a change by hand applies at the next start).
    std::optional<bool> m_desktopPagesSetting;
    std::optional<bool> m_webGPUAvailable;
    WebKitWebView *m_webGPUProbe = nullptr;
    bool m_webGPUProbeStarted = false;
};

} // namespace omaweb
