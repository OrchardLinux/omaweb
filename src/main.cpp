// Omaweb: a small touch browser for Omarchy A, on WPE WebKit and Qt Quick.
#include "app.h"
#include "core/devbuild.h"
#include "core/options.h"
#include "core/singleinstance.h"
#include "engine/browserengine.h"
#include "fileicons.h"

#include <gio/gio.h>

#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QIcon>
#include <QStandardPaths>
#include <QSurfaceFormat>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QSocketNotifier>
#include <QTimer>

#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <fcntl.h>
#include <pthread.h>
#include <unistd.h>

namespace {

void print(const QString &text, FILE *stream)
{
    if (text.isEmpty())
        return;
    const QByteArray bytes = text.toLocal8Bit();
    fwrite(bytes.constData(), 1, size_t(bytes.size()), stream);
    fflush(stream);
}

// A relative file name means a file in this directory; the primary has
// another one, so make it absolute before forwarding.
QStringList resolveFileArguments(QStringList arguments)
{
    for (qsizetype i = 0; i < arguments.size(); ++i) {
        QString &arg = arguments[i];
#ifdef OMAWEB_DEVELOPER_BUILD
        if (arg == QLatin1String("--eval") || arg == QLatin1String("--navigate")) {
            ++i; // Keep script bodies and control URLs verbatim.
            continue;
        }
#endif
        if (!arg.startsWith(QLatin1Char('-')) && !arg.startsWith(QLatin1Char('/')) && !arg.contains(QLatin1String("://"))
            && QFileInfo(arg).isFile())
            arg = QFileInfo(arg).absoluteFilePath();
    }
    return arguments;
}

void onLowMemory(GMemoryMonitor *, GMemoryMonitorWarningLevel, gpointer app)
{
    static_cast<omaweb::App *>(app)->memoryPressure();
}

// SIGTERM, SIGINT and SIGHUP close the browser as --quit does. The default
// action ends this process at once, without closing WebKit's sandboxed
// processes, and an inherited "ignore" would keep it running. The handler
// only writes to a pipe and the event loop quits. Should that hang, a second
// signal, or the alarm five seconds on, ends the process.
int quitPipe[2] = {-1, -1};

std::atomic_flag quitReceived = ATOMIC_FLAG_INIT;

void onQuitSignal(int signal)
{
    const int savedErrno = errno;
    // test_and_set is lock-free and so safe in a signal handler, also when
    // two signals arrive on two threads at once.
    if (quitReceived.test_and_set())
        _exit(128 + signal);
    alarm(5); // SIGALRM's default action ends the process
    const char byte = char(signal);
    [[maybe_unused]] const ssize_t written = write(quitPipe[1], &byte, 1);
    errno = savedErrno;
}

void quitOnSignals(QObject *parent, omaweb::App *app)
{
    if (pipe2(quitPipe, O_CLOEXEC | O_NONBLOCK) != 0)
        return;
    auto *notifier = new QSocketNotifier(quitPipe[0], QSocketNotifier::Read, parent);
    QObject::connect(notifier, &QSocketNotifier::activated, parent, [notifier, app] {
        char byte;
        while (read(quitPipe[0], &byte, 1) > 0) { }
        notifier->setEnabled(false);
        app->quitAll();
    });
    struct sigaction action = {};
    action.sa_handler = onQuitSignal;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_RESTART;
    for (int signal : {SIGTERM, SIGINT, SIGHUP})
        sigaction(signal, &action, nullptr);
    // The deadline needs SIGALRM's default action, whatever the launcher
    // left: an ignored or blocked SIGALRM would make it never fire.
    signal(SIGALRM, SIG_DFL);
    sigset_t unblock;
    sigemptyset(&unblock);
    for (int signal : {SIGTERM, SIGINT, SIGHUP, SIGALRM})
        sigaddset(&unblock, signal);
    pthread_sigmask(SIG_UNBLOCK, &unblock, nullptr);
}

} // namespace

int main(int argc, char **argv)
{
    QStringList arguments;
    for (int i = 1; i < argc; ++i)
        arguments.append(QString::fromLocal8Bit(argv[i]));
    arguments = resolveFileArguments(arguments);

    QString error;
    const std::optional<omaweb::Options> options = omaweb::parseOptions(arguments, &error);
    if (!options) {
        print(QStringLiteral("omaweb: %1\n").arg(error), stderr);
        return 2;
    }
    if (options->help) {
        print(omaweb::usageText(), stdout);
        return 0;
    }

    const QString appSlug = options->appSlug();
    const QString instanceName = appSlug.isEmpty() ? QStringLiteral("omaweb") : QStringLiteral("omaweb-app-") + appSlug;

    // A running browser takes the command line: no window system, no WebKit
    // in this process.
    // The launcher's XDG activation token (xdg-activation-v1): the running
    // browser needs it to come to the front for this launch.
    const QString activationToken = qEnvironmentVariable("XDG_ACTIVATION_TOKEN");
#ifdef OMAWEB_DEVELOPER_BUILD
    if (!options->profileDir.isEmpty())
        qputenv("OMAWEB_PROFILE", QFile::encodeName(QFileInfo(options->profileDir).absoluteFilePath()));
    if (!options->seedCookiesFile.isEmpty())
        qputenv("OMAWEB_SEED_COOKIES", QFile::encodeName(QFileInfo(options->seedCookiesFile).absoluteFilePath()));
#endif
    omaweb::SingleInstance instance(instanceName);
    if (!options->noRemote) {
        if (const auto reply = instance.forward(arguments, options->control == omaweb::ControlCommand::Eval ? 60000 : 3000, activationToken)) {
            print(reply->output, reply->exitCode ? stderr : stdout);
            return reply->exitCode;
        }
    }
    if (options->control != omaweb::ControlCommand::None) {
        print(QStringLiteral("omaweb: no reply from the primary instance\n"), stderr);
        return 1;
    }
    if (options->quit)
        return 0;
    if (options->ping)
        return 1;

    // Choose the WPE rendering policy before WebKit starts any processes.
    const bool software = qgetenv("OMAWEB_RENDERER") == "software" || qgetenv("QT_QUICK_BACKEND") == "software";
    omaweb::BrowserEngine::configureGraphicsEnvironment(software);
    QGuiApplication app(argc, argv);
    // Give each --app-id its own per-user config directory unless explicitly
    // overridden. Installed assets (rules.json) remain under OMAWEB_DATA_DIR;
    // cookies/cache isolation is handled by BrowserEngine's profileSlug.
    if (!appSlug.isEmpty() && qEnvironmentVariableIsEmpty("OMAWEB_CONFIG_DIR")) {
        const QString configDir = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
            + QStringLiteral("/omaweb/apps/") + appSlug;
        qputenv("OMAWEB_CONFIG_DIR", configDir.toUtf8());
    }

    omaweb::BrowserEngine browser(appSlug);
    const auto forceSoftwareGL = qgetenv("LIBGL_ALWAYS_SOFTWARE").toLower();
    const bool cpuGL = forceSoftwareGL == "1" || forceSoftwareGL == "yes" || forceSoftwareGL == "y"
        || forceSoftwareGL == "true" || forceSoftwareGL == "t";
    const bool direct = !cpuGL && !software && qgetenv("OMAWEB_RENDERER") != "opengl"
        && OMAWEB_DEV_SWITCH("OMAWEB_WAYLAND_SUBSURFACE") != "0" && OMAWEB_DEV_SWITCH("OMAWEB_SCREENSHOT").isEmpty()
        && qgetenv("WEBKIT_SKIA_ENABLE_CPU_RENDERING") != "1" && browser.enableWaylandSubsurfaces();
    if (direct) {
        QQuickWindow::setDefaultAlphaBuffer(true);
        qInfo("omaweb: Wayland DMA-BUF subsurfaces with software Qt chrome");
    }
    if (!direct && !software && OMAWEB_DEV_SWITCH("OMAWEB_GL_DEPTH_STENCIL") != "1") {
        // The opaque window clips only axis-aligned rectangles.
        auto format = QSurfaceFormat::defaultFormat();
        format.setDepthBufferSize(0);
        format.setStencilBufferSize(0);
        format.setAlphaBufferSize(0);
        format.setSamples(0);
        QSurfaceFormat::setDefaultFormat(format);
        // Qt Quick also uses this flag to allocate the RHI swapchain's
        // depth/stencil renderbuffer and to select its 2D painter order.
        qputenv("QSG_NO_DEPTH_BUFFER", "1");
        QQuickWindow::setDefaultAlphaBuffer(false);
    }
    // QML's JavaScript runs in the interpreter: no JIT code pages.
    if (qEnvironmentVariableIsEmpty("QV4_FORCE_INTERPRETER") && OMAWEB_DEV_SWITCH("OMAWEB_QML_JIT") != "1")
        qputenv("QV4_FORCE_INTERPRETER", "1");
    QQuickWindow::setGraphicsApi((software || direct) ? QSGRendererInterface::Software : QSGRendererInterface::OpenGL);

    QCoreApplication::setOrganizationName(QStringLiteral("omaweb"));
    QCoreApplication::setApplicationName(QStringLiteral("omaweb"));
    QCoreApplication::setApplicationVersion(QStringLiteral(OMAWEB_VERSION));
    const QString displayTitle = options->title.isEmpty() ? QStringLiteral("Omaweb") : options->title;
    QGuiApplication::setApplicationDisplayName(displayTitle);
    QGuiApplication::setDesktopFileName(options->appId.isEmpty() ? QStringLiteral("org.orchardlinux.omaweb") : options->appId);

    QQmlApplicationEngine engine;
    engine.addImageProvider(QStringLiteral("fileicons"), new omaweb::FileIcons);
    engine.addImageProvider(QStringLiteral("lucide"), new omaweb::LucideIcons);
    omaweb::App omawebApp(&engine, &browser, options->enableControl);
    omawebApp.setAppMode(options->appMode, displayTitle);
    omaweb::App::setInstance(&omawebApp);

    if ((!options->noRemote || options->enableControl) && !instance.listen([&omawebApp](const QStringList &forwarded, const QString &token, omaweb::SingleInstance::Respond respond) {
            omawebApp.handleForwarded(forwarded, token, std::move(respond));
        })) {
        if (options->noRemote) {
            print(QStringLiteral("omaweb: cannot listen on the profile socket\n"), stderr);
            return 1;
        }
        // Another omaweb started at the same moment and won.
        if (const auto reply = instance.forward(arguments, 3000, activationToken)) {
            print(reply->output, reply->exitCode ? stderr : stdout);
            return reply->exitCode;
        }
        print(QStringLiteral("omaweb: another instance is starting\n"), stderr);
        return 1;
    }

    quitOnSignals(&app, &omawebApp);

    GMemoryMonitor *memoryMonitor = g_memory_monitor_dup_default();
    if (memoryMonitor)
        g_signal_connect(memoryMonitor, "low-memory-warning", G_CALLBACK(onLowMemory), &omawebApp);

    const omaweb::SingleInstance::Reply reply = omawebApp.handle(*options, activationToken);
    print(reply.output, reply.exitCode ? stderr : stdout);
    if (reply.exitCode)
        return reply.exitCode;

#ifdef OMAWEB_DEVELOPER_BUILD
    // Tests (CI's smoke run, a developer build): OMAWEB_SCREENSHOT=FILE saves
    // the first window OMAWEB_SCREENSHOT_DELAY seconds (default 10) after
    // start, then quits.
    if (const QString shot = qEnvironmentVariable("OMAWEB_SCREENSHOT"); !shot.isEmpty()) {
        // ... and says whether its desktop entry's icon is found (in
        // hicolor where no icon theme is set, as headless).
        fprintf(stderr, "omaweb test: icon theme '%s', paths %s\n", qPrintable(QIcon::themeName()),
            qPrintable(QIcon::themeSearchPaths().join(QLatin1Char(':'))));
        // Headless there is no desktop platform theme to name the XDG icon
        // directories; add them as it does.
        QStringList paths = QIcon::themeSearchPaths();
        for (const QString &dir : QStandardPaths::standardLocations(QStandardPaths::GenericDataLocation))
            if (!paths.contains(dir + QLatin1String("/icons")))
                paths.append(dir + QLatin1String("/icons"));
        QIcon::setThemeSearchPaths(paths);
        if (QIcon::themeName().isEmpty())
            QIcon::setThemeName(QStringLiteral("hicolor"));
        fprintf(stderr, "omaweb test: icon %s\n",
            QIcon::fromTheme(QStringLiteral("omarchy-browser")).isNull() ? "missing" : "found");
        const int delay = qEnvironmentVariableIsSet("OMAWEB_SCREENSHOT_DELAY") ? qEnvironmentVariableIntValue("OMAWEB_SCREENSHOT_DELAY") : 10;
        QTimer::singleShot(delay * 1000, &app, [shot] {
            int status = 1;
            for (QWindow *window : QGuiApplication::topLevelWindows()) {
                auto *quick = qobject_cast<QQuickWindow *>(window);
                if (quick && quick->isVisible()) {
                    status = quick->grabWindow().save(shot) ? 0 : 1;
                    break;
                }
            }
            QCoreApplication::exit(status);
        });
    }
#endif

    const int status = app.exec();
    if (memoryMonitor) {
        g_signal_handlers_disconnect_by_data(memoryMonitor, &omawebApp);
        g_object_unref(memoryMonitor);
    }
    return status;
}
