// Per-site preferences kept as plain host lists in ~/.config/omaweb/.
// The format and the locking are Berkay Kösebay's, from Omarchy Web
// (omarchy-a#193): one host per line, '#' starts a comment, hosts are
// compared lowercased without a trailing dot.
#pragma once

#include <QSet>
#include <QString>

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

} // namespace omaweb
