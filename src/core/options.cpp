#include "options.h"
#include "devbuild.h"

#include <QFileInfo>

#include <cmath>

namespace omaweb {

QString Options::appSlug() const
{
    QString slug;
    for (const QChar c : appId) {
        if (c.isLetterOrNumber() || c == QLatin1Char('-') || c == QLatin1Char('_') || c == QLatin1Char('.'))
            slug.append(c.toLower());
        else if (!slug.isEmpty() && slug.back() != QLatin1Char('-'))
            slug.append(QLatin1Char('-'));
    }
    while (slug.endsWith(QLatin1Char('-')))
        slug.chop(1);
    return slug;
}

std::optional<double> parseTrimMinutes(const QString &text)
{
    bool ok = false;
    const double minutes = text.trimmed().toDouble(&ok);
    if (!ok || !std::isfinite(minutes) || minutes < 0 || minutes > (4294967295.0 / 60.0))
        return std::nullopt;
    return minutes;
}

std::optional<Options> parseOptions(const QStringList &arguments, QString *error)
{
    Options options;
#ifdef OMAWEB_DEVELOPER_BUILD
    options.profileDir = qEnvironmentVariable("OMAWEB_PROFILE");
    options.seedCookiesFile = qEnvironmentVariable("OMAWEB_SEED_COOKIES");
    options.enableControl = qgetenv("OMAWEB_ENABLE_CONTROL") == "1";
#endif
    bool onlyTargets = false;
    for (qsizetype i = 0; i < arguments.size(); ++i) {
        const QString &arg = arguments.at(i);
        if (onlyTargets || !arg.startsWith(QLatin1Char('-')) || arg == QLatin1String("-")) {
            options.targets.append(arg);
            continue;
        }
        if (arg == QLatin1String("--")) {
            onlyTargets = true;
        } else if (arg == QLatin1String("-h") || arg == QLatin1String("--help")) {
            options.help = true;
        } else if (arg == QLatin1String("--resident")) {
            options.resident = true;
        } else if (arg == QLatin1String("--hidden")) {
            options.hidden = true;
        } else if (arg == QLatin1String("--daemon")) {
            options.daemon = true;
        } else if (arg == QLatin1String("--open")) {
            // An explicit open is the normal positional invocation.
            if (i + 1 == arguments.size() || arguments.at(i + 1).startsWith(QLatin1String("--"))) {
                if (error)
                    *error = QStringLiteral("--open needs an address");
                return std::nullopt;
            }
            options.targets.append(arguments.at(++i));
        } else if (arg == QLatin1String("--new-window")) {
            options.newWindow = true;
#ifdef OMAWEB_DEVELOPER_BUILD
        } else if (arg == QLatin1String("--no-remote")) {
            options.noRemote = true;
        } else if (arg == QLatin1String("--enable-control")) {
            options.enableControl = true;
        } else if (arg == QLatin1String("--eval") || arg == QLatin1String("--navigate") || arg == QLatin1String("--info")) {
            if (options.control != ControlCommand::None) {
                if (error)
                    *error = QStringLiteral("choose one control command");
                return std::nullopt;
            }
            if (arg == QLatin1String("--info")) {
                options.control = ControlCommand::Info;
            } else {
                if (++i == arguments.size()) {
                    if (error)
                        *error = QStringLiteral("%1 needs an argument").arg(arg);
                    return std::nullopt;
                }
                options.control = arg == QLatin1String("--eval") ? ControlCommand::Eval : ControlCommand::Navigate;
                options.controlArgument = arguments.at(i);
            }
        } else if (arg == QLatin1String("--profile") || arg == QLatin1String("--seed-cookies")) {
            if (++i == arguments.size() || arguments.at(i).isEmpty() || arguments.at(i).startsWith(QLatin1String("--"))) {
                if (error)
                    *error = QStringLiteral("%1 needs a path").arg(arg);
                return std::nullopt;
            }
            if (arg == QLatin1String("--profile"))
                options.profileDir = arguments.at(i);
            else
                options.seedCookiesFile = arguments.at(i);
#endif
        } else if (arg == QLatin1String("--ping")) {
            options.ping = true;
        } else if (arg == QLatin1String("--quit")) {
            options.quit = true;
        } else if (arg == QLatin1String("--app")) {
            options.appMode = true;
        } else if (arg.startsWith(QLatin1String("--app="))) {
            options.appMode = true;
            const QString url = arg.section(QLatin1Char('='), 1);
            if (!url.isEmpty())
                options.targets.append(url);
        } else if (arg == QLatin1String("--app-id") || arg.startsWith(QLatin1String("--app-id="))) {
            QString value;
            if (arg.contains(QLatin1Char('=')))
                value = arg.section(QLatin1Char('='), 1);
            else if (i + 1 < arguments.size())
                value = arguments.at(++i);
            else {
                if (error)
                    *error = QStringLiteral("--app-id needs a value");
                return std::nullopt;
            }
            options.appId = value.trimmed();
            if (options.appSlug().isEmpty()) {
                if (error)
                    *error = QStringLiteral("--app-id: invalid identifier: %1").arg(value);
                return std::nullopt;
            }
        } else if (arg == QLatin1String("--title") || arg.startsWith(QLatin1String("--title="))) {
            QString value;
            if (arg.contains(QLatin1Char('=')))
                value = arg.section(QLatin1Char('='), 1);
            else if (i + 1 < arguments.size())
                value = arguments.at(++i);
            else {
                if (error)
                    *error = QStringLiteral("--title needs a value");
                return std::nullopt;
            }
            options.title = value.trimmed();
        } else if (arg == QLatin1String("--idle-trim-minutes") || arg.startsWith(QLatin1String("--idle-trim-minutes="))) {
            QString value;
            if (arg.contains(QLatin1Char('=')))
                value = arg.section(QLatin1Char('='), 1);
            else if (i + 1 < arguments.size())
                value = arguments.at(++i);
            else {
                if (error)
                    *error = QStringLiteral("--idle-trim-minutes needs a value");
                return std::nullopt;
            }
            options.idleTrimMinutes = parseTrimMinutes(value);
            if (!options.idleTrimMinutes) {
                if (error)
                    *error = QStringLiteral("--idle-trim-minutes: not a number of minutes: %1").arg(value);
                return std::nullopt;
            }
        } else {
            if (error)
                *error = QStringLiteral("unknown option: %1").arg(arg);
            return std::nullopt;
        }
    }
    if (!options.help && options.appMode && options.appSlug().isEmpty()) {
        if (error)
            *error = QStringLiteral("--app requires --app-id");
        return std::nullopt;
    }
    return options;
}

QString usageText()
{
    QString text = QStringLiteral(
        "usage: omaweb [options] [URL | search terms]\n"
        "\n"
        "options:\n"
        "  --resident               Keep the browser hidden on close; reuse processes\n"
        "  --daemon                 Listen for opens without starting the browser engine\n"
        "  --hidden                 Start hidden (implies --resident)\n"
        "  --idle-trim-minutes N    Stop the hidden page process after N minutes (0=off, default 1 on <=2 GiB, otherwise 5)\n"
        "  --open URL               Open an address in the main window\n"
        "  --new-window             Open a new window in the running instance\n"
        "  --app [URL]              Run as a chromeless web app (requires --app-id)\n"
        "  --app-id ID              Desktop/profile id for an isolated web app instance\n"
        "  --title NAME             Window display name (default: Omaweb)\n"
        "  --ping                   Exit 0 when a primary instance is ready, 1 otherwise\n"
        "  --quit                   Stop a running instance\n");
#ifdef OMAWEB_DEVELOPER_BUILD
    text += QStringLiteral(
        "\n"
        "developer build:\n"
        "  --profile DIR            Keep config, data, cache and the socket in DIR (OMAWEB_PROFILE)\n"
        "  --seed-cookies FILE      Load cookies from JSON at startup (OMAWEB_SEED_COOKIES)\n"
        "  --no-remote              Start without forwarding to a running instance\n"
        "  --enable-control         Accept control commands on the private socket\n"
        "  --eval SCRIPT            Run a JavaScript function body and print its JSON result\n"
        "  --navigate URL           Navigate the main window\n"
        "  --info                   Print the main view's status as JSON\n");
#endif
    return text;
}

bool residentByDefault(const QString &configDirectory)
{
    const QString env = QString::fromLocal8Bit(OMAWEB_DEV_SWITCH("OMAWEB_RESIDENT")).trimmed().toLower();
    if (env == QLatin1String("1") || env == QLatin1String("true") || env == QLatin1String("yes") || env == QLatin1String("on"))
        return true;
    if (env == QLatin1String("0") || env == QLatin1String("false") || env == QLatin1String("no") || env == QLatin1String("off"))
        return false;
    return QFileInfo::exists(configDirectory + QLatin1String("/resident"));
}

double idleTrimMinutesByDefault(bool lowMemory)
{
    const QByteArray raw = qgetenv("OMAWEB_IDLE_TRIM_MINUTES");
    if (!raw.trimmed().isEmpty()) {
        if (auto minutes = parseTrimMinutes(QString::fromLocal8Bit(raw)))
            return *minutes;
    }
    return lowMemory ? 1 : defaultIdleTrimMinutes;
}

} // namespace omaweb
