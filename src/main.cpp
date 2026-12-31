// Omaweb: a small touch browser for Omarchy A, on WPE WebKit and Qt Quick.
#include "browser.h"
#include "core/devbuild.h"
#include "core/runtime.h"

#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QLibrary>
#include <QStandardPaths>
#include <QSocketNotifier>
#include <memory>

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

void quitOnSignals(QObject *parent, const std::unique_ptr<omaweb::Browser> &browser)
{
    if (pipe2(quitPipe, O_CLOEXEC | O_NONBLOCK) != 0)
        return;
    auto *notifier = new QSocketNotifier(quitPipe[0], QSocketNotifier::Read, parent);
    QObject::connect(notifier, &QSocketNotifier::activated, parent, [notifier, &browser] {
        char byte;
        while (read(quitPipe[0], &byte, 1) > 0) { }
        notifier->setEnabled(false);
        if (browser)
            browser->quitAll();
        else
            QCoreApplication::quit();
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
    omaweb::configureEnvironment(omaweb::devicePolicy(), software);
    QGuiApplication app(argc, argv);
    // Give each --app-id its own per-user config directory unless explicitly
    // overridden. Installed assets (rules.json) remain under OMAWEB_DATA_DIR;
    // cookies/cache isolation is handled by BrowserEngine's profileSlug.
    if (!appSlug.isEmpty() && qEnvironmentVariableIsEmpty("OMAWEB_CONFIG_DIR")) {
        const QString configDir = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
            + QStringLiteral("/omaweb/apps/") + appSlug;
        qputenv("OMAWEB_CONFIG_DIR", configDir.toUtf8());
    }

    QCoreApplication::setOrganizationName(QStringLiteral("omaweb"));
    QCoreApplication::setApplicationName(QStringLiteral("omaweb"));
    QCoreApplication::setApplicationVersion(QStringLiteral(OMAWEB_VERSION));
    const QString displayTitle = options->title.isEmpty() ? QStringLiteral("Omaweb") : options->title;
    QGuiApplication::setApplicationDisplayName(displayTitle);
    QGuiApplication::setDesktopFileName(options->appId.isEmpty() ? QStringLiteral("org.orchardlinux.omaweb") : options->appId);

    QGuiApplication::setQuitOnLastWindowClosed(false);
    // Registered QML types and WebKit callbacks outlive individual sessions.
    QLibrary library;
    library.setLoadHints(QLibrary::PreventUnloadHint);
    std::unique_ptr<omaweb::Browser> browser;
    auto startup = *options;
    auto dispatch = [&](const omaweb::Options &request, const QString &token, omaweb::SingleInstance::Respond respond) {
        if (!browser) {
            if (request.quit) {
                respond({});
                QCoreApplication::quit();
                return;
            }
            if (request.idleTrimMinutes)
                startup.idleTrimMinutes = request.idleTrimMinutes;
            if (request.help)
                return respond({0, omaweb::usageText()});
            if (request.ping)
                return respond({});
            if (request.control != omaweb::ControlCommand::None) {
                if (!startup.enableControl)
                    return respond({2, QStringLiteral("control disabled\n")});
                if (request.control != omaweb::ControlCommand::Navigate)
                    return respond({1, QStringLiteral("no main view\n")});
            } else if (request.startsHidden() && OMAWEB_DEV_SWITCH("OMAWEB_SCREENSHOT").isEmpty())
                return respond({});

            const QDir bin(QCoreApplication::applicationDirPath());
            const QString name = QStringLiteral("libomaweb_ui.so");
            const QString installed = bin.filePath(QStringLiteral(OMAWEB_UI_DIR "/") + name);
            library.setFileName(QFileInfo::exists(installed) ? installed : bin.filePath(name));
            const auto create = reinterpret_cast<omaweb::CreateBrowser>(library.resolve("omawebCreateBrowser"));
            if (!create)
                return respond({1, QStringLiteral("omaweb: %1\n").arg(library.errorString())});
            browser.reset(create(startup));
        }
        browser->dispatch(request, token, std::move(respond));
    };
    if ((!options->noRemote || options->enableControl) && !instance.listen([&](const QStringList &forwarded, const QString &token, omaweb::SingleInstance::Respond respond) {
            QString error;
            if (auto request = omaweb::parseOptions(forwarded, &error))
                dispatch(*request, token, std::move(respond));
            else
                respond({2, QStringLiteral("omaweb: %1\n").arg(error)});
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

    quitOnSignals(&app, browser);
    // Startup never runs asynchronous developer controls.
    omaweb::SingleInstance::Reply reply;
    dispatch(*options, activationToken, [&](auto result) { reply = std::move(result); });
    print(reply.output, reply.exitCode ? stderr : stdout);
    return reply.exitCode ? reply.exitCode : app.exec();
}
