// The command line, and the resident (stay-warm) settings.
// Options follow Berkay Kösebay's omarchy-web (omarchy-a#193); its
// benchmark modes are not carried over.
#pragma once

#include <QString>
#include <QStringList>

#include <optional>

namespace omaweb {

inline constexpr int defaultIdleTrimMinutes = 5;

enum class ControlCommand { None, Eval, Navigate, Info };

struct Options {
    bool help = false;
    bool resident = false;   // --resident: closing hides; processes stay warm
    bool hidden = false;     // --hidden: start hidden (implies resident)
    bool daemon = false;     // --daemon: start hidden, prewarm a blank page
    bool newWindow = false;  // --new-window
    bool noRemote = false;
    bool enableControl = false; // listen even on a standalone profile
    ControlCommand control = ControlCommand::None;
    QString controlArgument;
    QString profileDir;
    QString seedCookiesFile;
    bool ping = false;       // --ping: exit 0 when a ready instance runs
    bool quit = false;       // --quit: stop a running instance
    std::optional<double> idleTrimMinutes;
    QStringList targets;     // URL or search terms, joined with spaces

    QString target() const { return targets.join(QLatin1Char(' ')).trimmed(); }
    bool wantsResident() const { return resident || hidden || daemon; }
};

// Parses arguments (without the program name). On a usage error returns
// nullopt and sets error.
std::optional<Options> parseOptions(const QStringList &arguments, QString *error);

QString usageText();

// Minutes before a hidden browser's page process is stopped: 0 turns the
// trim off; the upper bound is what a 32-bit seconds timer holds.
std::optional<double> parseTrimMinutes(const QString &text);

// Resident by default: OMAWEB_RESIDENT=1/0 (true/yes/on, false/no/off),
// else whether ~/.config/omaweb/resident exists.
bool residentByDefault(const QString &configDirectory);

// Idle trim minutes from OMAWEB_IDLE_TRIM_MINUTES, else the default.
double idleTrimMinutesByDefault(bool lowMemory = false);

} // namespace omaweb
