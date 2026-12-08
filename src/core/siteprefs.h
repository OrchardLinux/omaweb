// Per-site preferences kept as plain host lists in ~/.config/omaweb/.
// The format and the locking are Berkay Kösebay's, from Omarchy Web
// (omarchy-a#193): one host per line, '#' starts a comment, hosts are
// compared lowercased without a trailing dot.
#pragma once

#include <QHash>
#include <QSet>
#include <QString>

#include <optional>

namespace omaweb {

// The hosts in a host-list file; a missing file is an empty list.
QSet<QString> readHosts(const QString &path);

// The configuration directory: $XDG_CONFIG_HOME/omaweb (normally
// ~/.config/omaweb). OMAWEB_CONFIG_DIR overrides it (tests).
QString configDir();

// Which sites have JavaScript turned off ("javascript-off" in the
// configuration directory). JavaScript is on everywhere else.
class JavaScriptPrefs
{
public:
    explicit JavaScriptPrefs(const QString &directory = configDir());

    QString filePath() const;

    // Reads the file again (another window may have changed it).
    void reload();

    bool isEnabled(const QString &host) const;
    bool anyDisabled() const { return !m_off.isEmpty(); }
    const QSet<QString> &disabledHosts() const { return m_off; }

    // Turns JavaScript on or off for host and saves the list. The edit is
    // merged into the file's current contents under a lock, so concurrent
    // writers do not lose each other's changes. Returns false (and keeps the
    // previous state) when the file could not be written.
    bool setEnabled(const QString &host, bool enabled, QString *error = nullptr);

private:
    QString m_directory;
    QSet<QString> m_off;
};

// What each site was allowed or refused when it asked ("permissions" in the
// configuration directory): one "host kind allow|deny" line per answer.
// Kinds are short words: location, notifications, camera, microphone,
// camera-microphone. A site is asked once per kind; the answer is kept.
class SitePermissions
{
public:
    enum class Answer { Ask, Allow, Deny };

    explicit SitePermissions(const QString &directory = configDir());

    QString filePath() const;
    void reload();

    Answer answer(const QString &host, const QString &kind) const;

    // Keeps the answer, merged into the file under the same kind of lock
    // as JavaScriptPrefs. Returns false when the file could not be written.
    bool remember(const QString &host, const QString &kind, bool allowed, QString *error = nullptr);

    // The file's lines as host -> kind -> allowed (unknown lines skipped).
    static QHash<QString, QHash<QString, bool>> read(const QString &path);

private:
    QString m_directory;
    QHash<QString, QHash<QString, bool>> m_answers;
};

// Desktop or mobile pages chosen per site ("desktop-pages-sites" in the
// configuration directory): one "host on|off" line per site. A site without
// a line follows the browser's default (BrowserEngine::desktopPages).
class DesktopPagesPrefs
{
public:
    explicit DesktopPagesPrefs(const QString &directory = configDir());

    QString filePath() const;
    void reload();

    // The site's choice: desktop (true), mobile (false), or none.
    std::optional<bool> choice(const QString &host) const;

    // Keeps the choice for host, or forgets it (std::nullopt: the default
    // applies again), merged into the file under the same kind of lock as
    // JavaScriptPrefs. Returns false when the file could not be written.
    bool setChoice(const QString &host, std::optional<bool> desktop, QString *error = nullptr);

    // The file's lines as host -> desktop (unknown lines skipped).
    static QHash<QString, bool> read(const QString &path);

private:
    QString m_directory;
    QHash<QString, bool> m_choices;
};

} // namespace omaweb
