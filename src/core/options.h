// The command line, and the resident (stay-warm) settings.
// Options follow Berkay Kösebay's omarchy-web (omarchy-a#193); its
// benchmark modes are not carried over.
#pragma once

#include <QString>
#include <QStringList>

#include <optional>

namespace omaweb {

inline constexpr int defaultIdleTrimMinutes = 5;

// Developer builds only (devbuild.h): commands for a browser started with
// --enable-control.
enum class ControlCommand { None, Eval, Navigate, Info };

struct Options {
    bool help = false;
    bool resident = false;   // --resident: closing hides; processes stay warm
    bool hidden = false;     // --hidden: start hidden (implies resident)
    bool daemon = false;     // --daemon: start as an idle resident listener
    bool newWindow = false;  // --new-window
    bool ping = false;       // --ping: exit 0 when a ready instance runs
    bool quit = false;       // --quit: stop a running instance
    bool appMode = false;    // --app: chromeless web-app window
    QString appId;           // --app-id: desktop id / profile / socket key
    QString title;           // --title: window & application display name
    std::optional<double> idleTrimMinutes;
    QStringList targets;     // URL or search terms, joined with spaces
#ifdef OMAWEB_DEVELOPER_BUILD
    bool noRemote = false;      // --no-remote: never forward to a running browser
    bool enableControl = false; // --enable-control: accept control commands
    ControlCommand control = ControlCommand::None;
    QString controlArgument;
    QString profileDir;         // --profile DIR
    QString seedCookiesFile;    // --seed-cookies FILE
#else
    // Release builds have none of the developer options: constants, so the
    // code that checks them compiles away.
    static constexpr bool noRemote = false;
    static constexpr bool enableControl = false;
    static constexpr ControlCommand control = ControlCommand::None;
#endif

    QString target() const { return targets.join(QLatin1Char(' ')).trimmed(); }
    bool startsHidden() const { return (daemon || hidden) && !newWindow && target().isEmpty(); }
    bool wantsResident() const { return resident || hidden || daemon; }
    // Sanitized instance/profile slug from --app-id (empty when not set).
    QString appSlug() const;
};

// Parses arguments (without the program name). On a usage error returns
// nullopt and sets error.
std::optional<Options> parseOptions(const QStringList &arguments, QString *error);

QString usageText();

// Minutes before a hidden browser's page process is stopped: 0 turns the
// trim off; the upper bound is what a 32-bit seconds timer holds.
std::optional<double> parseTrimMinutes(const QString &text);

// Resident by default: whether ~/.config/omaweb/resident exists. Developer
// builds also take OMAWEB_RESIDENT=1/0 (true/yes/on, false/no/off) first.
bool residentByDefault(const QString &configDirectory);

// Idle trim minutes from OMAWEB_IDLE_TRIM_MINUTES, else the default.
double idleTrimMinutesByDefault(bool lowMemory = false);

} // namespace omaweb
