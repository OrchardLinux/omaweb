// A second launch forwards its command line to the running browser.
#include "core/singleinstance.h"

#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QLocalServer>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>

#include <atomic>
#include <optional>

using namespace omaweb;

namespace {

// Runs a blocking forward() on another thread while this thread's event
// loop serves the primary.
std::optional<SingleInstance::Reply> forwardFromThread(const QStringList &arguments, int timeoutMs = 3000, const QString &token = {})
{
    std::optional<SingleInstance::Reply> reply;
    std::atomic<bool> done{false};
    QThread *thread = QThread::create([&] {
        SingleInstance client;
        reply = client.forward(arguments, timeoutMs, token);
        done = true;
    });
    thread->start();
    QDeadlineTimer deadline(timeoutMs + 2000);
    while (!done.load() && !deadline.hasExpired())
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    thread->wait();
    delete thread;
    return reply;
}

} // namespace

class SingleInstanceTest : public QObject
{
    Q_OBJECT
private:
    QTemporaryDir m_runtime;

private Q_SLOTS:
    void init()
    {
        qputenv("XDG_RUNTIME_DIR", QFile::encodeName(m_runtime.path()));
    }

    void noPrimary()
    {
        SingleInstance client;
        QVERIFY(!client.forward({"https://example.com"}, 500));
    }

    void forwardsArguments()
    {
        SingleInstance primary;
        QStringList received;
        QVERIFY(primary.listen([&](const QStringList &arguments, const QString &) {
            received = arguments;
            return SingleInstance::Reply{0, "opened\n"};
        }));
        QVERIFY(primary.isPrimary());
        const auto reply = forwardFromThread({"--new-window", "iphone 5", "/tmp/ä file.html"});
        QVERIFY(reply);
        QCOMPARE(reply->exitCode, 0);
        QCOMPARE(reply->output, QString("opened\n"));
        QCOMPARE(received, (QStringList{"--new-window", "iphone 5", "/tmp/ä file.html"}));
    }

    void forwardsTheActivationToken()
    {
        SingleInstance primary;
        QString token = QStringLiteral("unset");
        QVERIFY(primary.listen([&](const QStringList &, const QString &activation) {
            token = activation;
            return SingleInstance::Reply{};
        }));
        QVERIFY(forwardFromThread({"https://example.com"}, 3000, QStringLiteral("labwc-1234_TIME5")));
        QCOMPARE(token, QString("labwc-1234_TIME5"));
        // A launch without one forwards none.
        QVERIFY(forwardFromThread({"https://example.com"}));
        QCOMPARE(token, QString());
    }

    void exitCodesPassThrough()
    {
        SingleInstance primary;
        QVERIFY(primary.listen([](const QStringList &, const QString &) { return SingleInstance::Reply{1, {}}; }));
        const auto reply = forwardFromThread({"--ping"});
        QVERIFY(reply);
        QCOMPARE(reply->exitCode, 1);
    }

    void secondPrimaryRefused()
    {
        SingleInstance primary;
        QVERIFY(primary.listen([](const QStringList &, const QString &) { return SingleInstance::Reply{}; }));
        bool second = true;
        std::atomic<bool> done{false};
        // listen() probes the live primary, which must answer from this
        // thread's event loop.
        QThread *thread = QThread::create([&] {
            SingleInstance other;
            second = other.listen([](const QStringList &, const QString &) { return SingleInstance::Reply{}; });
            done = true;
        });
        thread->start();
        QTRY_VERIFY_WITH_TIMEOUT(done.load(), 5000);
        thread->wait();
        delete thread;
        QVERIFY(!second);
    }

    void staleSocketReplaced()
    {
        // A crashed primary leaves its socket file behind.
        SingleInstance probe;
        const QString path = probe.socketPath();
        {
            QFile stale(path);
            QVERIFY(stale.open(QIODevice::WriteOnly));
        }
        SingleInstance primary;
        QVERIFY(primary.listen([](const QStringList &, const QString &) { return SingleInstance::Reply{3, {}}; }));
        const auto reply = forwardFromThread({});
        QVERIFY(reply);
        QCOMPARE(reply->exitCode, 3);
    }

    void socketRemovedOnExit()
    {
        QString path;
        {
            SingleInstance primary;
            path = primary.socketPath();
            QVERIFY(primary.listen([](const QStringList &, const QString &) { return SingleInstance::Reply{}; }));
            QVERIFY(QFile::exists(path));
        }
        QVERIFY(!QFile::exists(path));
    }
};

QTEST_GUILESS_MAIN(SingleInstanceTest)
#include "tst_singleinstance.moc"
