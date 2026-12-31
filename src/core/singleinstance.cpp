#include "singleinstance.h"
#include "devbuild.h"

#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QLockFile>
#include <QPointer>
#include <QStandardPaths>
#include <QTimer>

#include <cerrno>
#include <cstring>
#include <memory>

#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace omaweb {

namespace {

constexpr qsizetype maxMessage = 64 * 1024;
// A client that connects but never finishes its request line is dropped.
constexpr int requestTimeoutMs = 5000;

// The socket's directory must be this user's alone. listen() creates it
// (0700) or repairs its mode; forward() only checks, so it never talks to a
// socket in a directory someone else could have placed it in.
bool privateDirectory(const QString &dir, bool repair)
{
    const QByteArray path = QFile::encodeName(dir);
    if (repair && ::mkdir(path.constData(), 0700) != 0 && errno != EEXIST) {
        if (errno != ENOENT || !QDir().mkpath(dir))
            return false;
    }
    struct stat st;
    if (::lstat(path.constData(), &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != ::getuid())
        return false;
    if ((st.st_mode & 077) == 0)
        return true;
    return repair && ::chmod(path.constData(), 0700) == 0;
}

QByteArray encodeLine(const QJsonObject &object)
{
    return QJsonDocument(object).toJson(QJsonDocument::Compact) + '\n';
}

} // namespace

SingleInstance::SingleInstance(const QString &name, QObject *parent)
    : QObject(parent)
    , m_name(name)
{
    connect(&m_server, &QLocalServer::newConnection, this, &SingleInstance::onNewConnection);
}

SingleInstance::~SingleInstance()
{
    if (!m_server.isListening())
        return;
    const QString path = m_server.fullServerName();
    m_server.close();
    // Remove the socket only under the startup lock and only if it is still
    // the one this primary created: a newer primary may have replaced it.
    QLockFile lock(path + QLatin1String(".lock"));
    lock.setStaleLockTime(10000);
    if (!lock.tryLock(1000))
        return;
    struct stat st;
    if (::lstat(QFile::encodeName(path).constData(), &st) == 0 && st.st_dev == m_socketDevice && st.st_ino == m_socketInode)
        QFile::remove(path);
}

QString SingleInstance::socketPath() const
{
    QString dir = QString::fromLocal8Bit(OMAWEB_DEV_SWITCH("OMAWEB_PROFILE"));
    if (dir.isEmpty())
        dir = qEnvironmentVariable("XDG_RUNTIME_DIR");
    if (dir.isEmpty())
        dir = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    return dir + QLatin1Char('/') + m_name + QLatin1String(".socket");
}

// Plain POSIX sockets: forwarding runs before any Qt application object
// exists, so a second launch never touches the window system.
std::optional<SingleInstance::Reply> SingleInstance::forward(const QStringList &arguments, int timeoutMs, const QString &activationToken) const
{
    if (!privateDirectory(QFileInfo(socketPath()).absolutePath(), false))
        return std::nullopt;
    const QByteArray path = QFile::encodeName(socketPath());
    sockaddr_un address{};
    if (path.size() >= qsizetype(sizeof(address.sun_path)))
        return std::nullopt;
    address.sun_family = AF_UNIX;
    memcpy(address.sun_path, path.constData(), size_t(path.size()));

    const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0)
        return std::nullopt;
    struct Closer {
        int fd;
        ~Closer() { ::close(fd); }
    } closer{fd};
    ::fcntl(fd, F_SETFD, FD_CLOEXEC);
#ifdef SO_NOSIGPIPE
    const int one = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
#ifdef MSG_NOSIGNAL
    constexpr int sendFlags = MSG_NOSIGNAL;
#else
    constexpr int sendFlags = 0;
#endif
    if (::connect(fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)) != 0)
        return std::nullopt;

    QDeadlineTimer deadline(timeoutMs);
    auto waitFor = [&](short events) {
        pollfd pfd{fd, events, 0};
        for (;;) {
            const int r = ::poll(&pfd, 1, int(qMax<qint64>(0, deadline.remainingTime())));
            if (r < 0 && errno == EINTR)
                continue;
            return r > 0;
        }
    };

    QJsonObject request{{QStringLiteral("argv"), QJsonArray::fromStringList(arguments)}};
    if (!activationToken.isEmpty())
        request.insert(QStringLiteral("activation"), activationToken);
    const QByteArray message = encodeLine(request);
    qsizetype sent = 0;
    while (sent < message.size()) {
        if (!waitFor(POLLOUT))
            return std::nullopt;
        const ssize_t n = ::send(fd, message.constData() + sent, size_t(message.size() - sent), sendFlags);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return std::nullopt;
        sent += n;
    }

    QByteArray buffer;
    char chunk[4096];
    while (!buffer.contains('\n')) {
        if (buffer.size() > maxMessage || !waitFor(POLLIN))
            return std::nullopt;
        const ssize_t n = ::recv(fd, chunk, sizeof(chunk), 0);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return std::nullopt; // Closed without an answer.
        buffer.append(chunk, n);
    }
    const QJsonObject reply = QJsonDocument::fromJson(buffer.left(buffer.indexOf('\n'))).object();
    if (!reply.contains(QStringLiteral("exit")))
        return std::nullopt;
    return Reply{reply.value(QStringLiteral("exit")).toInt(), reply.value(QStringLiteral("out")).toString()};
}

bool SingleInstance::listen(Handler handler)
{
    m_handler = std::move(handler);
    const QString path = socketPath();
    if (!privateDirectory(QFileInfo(path).absolutePath(), true))
        return false;

    // Two launches at the same moment must not both remove and recreate the
    // socket: decide under a lock.
    QLockFile lock(path + QLatin1String(".lock"));
    lock.setStaleLockTime(10000);
    if (!lock.tryLock(3000))
        return false;

    {
        QLocalSocket probe;
        probe.connectToServer(path);
        if (probe.waitForConnected(500))
            return false; // A live primary.
    }
    QLocalServer::removeServer(path);
    m_server.setSocketOptions(QLocalServer::UserAccessOption);
    if (!m_server.listen(path))
        return false;
    struct stat st;
    if (QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner) && ::lstat(QFile::encodeName(path).constData(), &st) == 0) {
        m_socketDevice = st.st_dev;
        m_socketInode = st.st_ino;
        return true;
    }
    m_server.close();
    return false;
}

void SingleInstance::onNewConnection()
{
    while (QLocalSocket *socket = m_server.nextPendingConnection()) {
        connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
        // Never buffer more than one request may be, and drop a client that
        // does not finish its request in time.
        socket->setReadBufferSize(maxMessage + 1);
        auto *deadline = new QTimer(socket);
        deadline->setSingleShot(true);
        connect(deadline, &QTimer::timeout, socket, &QLocalSocket::abort);
        deadline->start(requestTimeoutMs);
        auto pending = std::make_shared<QByteArray>();
        connect(socket, &QLocalSocket::readyRead, this, [this, socket, pending, deadline] {
            QByteArray &buffer = *pending;
            buffer += socket->read(maxMessage + 1 - buffer.size());
            if (buffer.size() > maxMessage) {
                socket->abort();
                return;
            }
            const qsizetype newline = buffer.indexOf('\n');
            if (newline < 0)
                return;
            deadline->stop();
            const QJsonObject message = QJsonDocument::fromJson(buffer.left(newline)).object();
            // Exactly one request per connection, even while JavaScript is pending.
            disconnect(socket, &QLocalSocket::readyRead, this, nullptr);
            QStringList arguments;
            for (const QJsonValue &value : message.value(QStringLiteral("argv")).toArray())
                arguments.append(value.toString());
            const QString token = message.value(QStringLiteral("activation")).toString();
            m_handler(arguments, token, [socket = QPointer<QLocalSocket>(socket)](Reply reply) {
                if (!socket || socket->state() != QLocalSocket::ConnectedState)
                    return;
                socket->write(encodeLine({{QStringLiteral("exit"), reply.exitCode}, {QStringLiteral("out"), reply.output}}));
                socket->flush(); // An accepted open can start WebKit before the next event loop turn.
                socket->disconnectFromServer();
            });
        });
    }
}

} // namespace omaweb
