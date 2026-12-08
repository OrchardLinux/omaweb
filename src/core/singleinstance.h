// One browser process per user session. The first omaweb becomes the
// primary and listens on a local socket in $XDG_RUNTIME_DIR; a later launch
// connects, sends its command line and exits with the primary's answer, so
// opening a link reuses the warm browser. Same idea as Berkay Kösebay's
// GApplication remote forwarding (omarchy-a#193), on a Qt local socket so
// it needs no session bus.
#pragma once

#include <QLocalServer>
#include <QObject>
#include <QString>
#include <QStringList>

#include <functional>
#include <optional>

namespace omaweb {

class SingleInstance : public QObject
{
    Q_OBJECT
public:
    // What the primary answers a forwarded command line with.
    struct Reply {
        int exitCode = 0;
        QString output;
    };
    // activationToken: the forwarding launch's XDG activation token (empty
    // when it had none), for the primary to raise its window with.
    using Respond = std::function<void(Reply)>;
    using Handler = std::function<void(const QStringList &, const QString &, Respond)>;

    // name is the socket file's name inside the runtime directory.
    explicit SingleInstance(const QString &name = QStringLiteral("omaweb"), QObject *parent = nullptr);
    ~SingleInstance() override;

    // $XDG_RUNTIME_DIR/<name>.socket (a private temporary directory when
    // XDG_RUNTIME_DIR is unset). The directory must be this user's alone
    // (mode 0700): listen() creates or repairs it, forward() refuses others.
    QString socketPath() const;

    // Sends arguments (and this launch's XDG activation token, so the
    // compositor lets the primary come to the front) to a running primary.
    // Returns its reply, or nullopt when no primary answers (none runs, or it
    // did not answer in time).
    std::optional<Reply> forward(const QStringList &arguments, int timeoutMs = 3000, const QString &activationToken = {}) const;

    // Becomes the primary. A stale socket left by a crashed primary is
    // replaced; a live one is not. Returns false when another primary won.
    bool listen(Handler handler);

    bool listen(std::function<Reply(const QStringList &, const QString &)> handler)
    {
        return listen([handler](const QStringList &args, const QString &token, Respond respond) { respond(handler(args, token)); });
    }

    bool isPrimary() const { return m_server.isListening(); }

private:
    void onNewConnection();

    QString m_name;
    QLocalServer m_server;
    Handler m_handler;
    // The socket file this primary created, so that only it removes it.
    quint64 m_socketDevice = 0;
    quint64 m_socketInode = 0;
};

} // namespace omaweb
