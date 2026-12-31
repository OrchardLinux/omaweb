// The command line and the resident defaults.
#include "core/devbuild.h"
#include "core/options.h"

#include <QFile>
#include <QTemporaryDir>
#include <QTest>

using namespace omaweb;

class OptionsTest : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void targetsJoin()
    {
        QString error;
        const auto options = parseOptions({"iphone", "5", "battery"}, &error);
        QVERIFY(options);
        QCOMPARE(options->target(), QString("iphone 5 battery"));
    }

    void flags()
    {
        QString error;
        const auto options = parseOptions({"--resident", "--new-window", "https://example.com"}, &error);
        QVERIFY(options);
        QVERIFY(options->resident);
        QVERIFY(options->newWindow);
        QVERIFY(options->wantsResident());
        QCOMPARE(options->target(), QString("https://example.com"));
    }

    void hiddenAndDaemonImplyResident()
    {
        QString error;
        QVERIFY(parseOptions({"--hidden"}, &error)->wantsResident());
        QVERIFY(parseOptions({"--daemon"}, &error)->wantsResident());
        QVERIFY(!parseOptions({}, &error)->wantsResident());
    }

    void lazyDaemon()
    {
        QString error;
        QVERIFY(parseOptions({"--daemon", "--idle-trim-minutes", "5"}, &error)->startsHidden());
        QVERIFY(parseOptions({"--hidden"}, &error)->startsHidden());
        QVERIFY(!parseOptions({"--daemon", "--new-window"}, &error)->startsHidden());
        QVERIFY(!parseOptions({"--resident"}, &error)->startsHidden());
        const auto open = parseOptions({"--daemon", "--open", "about:blank"}, &error);
        QVERIFY(open);
        QVERIFY(!open->startsHidden());
        QCOMPARE(open->target(), QString("about:blank"));
        QVERIFY(!parseOptions({"--open"}, &error));
        QVERIFY(!parseOptions({"--open", "--quit"}, &error));
        QVERIFY(!parseOptions({"--app=example.com", "--app-id=example", "--hidden"}, &error)->startsHidden());
    }

    void trimMinutes()
    {
        QString error;
        QCOMPARE(*parseOptions({"--idle-trim-minutes", "0.5"}, &error)->idleTrimMinutes, 0.5);
        QCOMPARE(*parseOptions({"--idle-trim-minutes=0"}, &error)->idleTrimMinutes, 0.0);
        QVERIFY(!parseOptions({"--idle-trim-minutes", "-1"}, &error));
        QVERIFY(!parseOptions({"--idle-trim-minutes", "soon"}, &error));
        QVERIFY(!parseOptions({"--idle-trim-minutes"}, &error));
        QVERIFY(!parseTrimMinutes("1e12"));
        QVERIFY(!parseTrimMinutes("nan"));
    }

    void appModeOptions()
    {
        QString error;
        const auto a = parseOptions({"--app", "--app-id", "org.orchardlinux.omaweb.x", "--title", "X", "https://x.com"}, &error);
        QVERIFY(a);
        QVERIFY(a->appMode);
        QCOMPARE(a->appId, QString("org.orchardlinux.omaweb.x"));
        QCOMPARE(a->appSlug(), QString("org.orchardlinux.omaweb.x"));
        QCOMPARE(a->title, QString("X"));
        QCOMPARE(a->target(), QString("https://x.com"));

        const auto b = parseOptions({"--app=https://example.com", "--app-id=My App!"}, &error);
        QVERIFY(b);
        QVERIFY(b->appMode);
        QCOMPARE(b->target(), QString("https://example.com"));
        QCOMPARE(b->appSlug(), QString("my-app"));

        // --app without --app-id must be rejected so it cannot share the browser socket.
        QVERIFY(!parseOptions({"--app", "https://example.com"}, &error));
        QVERIFY(error.contains("--app-id"));
        QVERIFY(!parseOptions({"--app=https://example.com"}, &error));

        QVERIFY(!parseOptions({"--app-id"}, &error));
        QVERIFY(!parseOptions({"--app-id", "!!!"}, &error));
        QVERIFY(!parseOptions({"--title"}, &error));
    }

    void unknownOption()
    {
        QString error;
        QVERIFY(!parseOptions({"--bogus"}, &error));
        QVERIFY(error.contains("--bogus"));
    }

    void doubleDashEndsOptions()
    {
        QString error;
        const auto options = parseOptions({"--", "--resident"}, &error);
        QVERIFY(options);
        QVERIFY(!options->resident);
        QCOMPARE(options->target(), QString("--resident"));
    }

    void residentDefault()
    {
        QTemporaryDir dir;
        qunsetenv("OMAWEB_RESIDENT");
        QVERIFY(!residentByDefault(dir.path()));
        QFile marker(dir.filePath("resident"));
        QVERIFY(marker.open(QIODevice::WriteOnly));
        marker.close();
        QVERIFY(residentByDefault(dir.path()));
        qputenv("OMAWEB_RESIDENT", "off");
        QCOMPARE(residentByDefault(dir.path()), !developerBuild);
        qputenv("OMAWEB_RESIDENT", "YES");
        QCOMPARE(residentByDefault(QString()), developerBuild);
        qunsetenv("OMAWEB_RESIDENT");
    }

    void idleDefault()
    {
        qunsetenv("OMAWEB_IDLE_TRIM_MINUTES");
        QCOMPARE(idleTrimMinutesByDefault(), 5.0);
        qputenv("OMAWEB_IDLE_TRIM_MINUTES", "2");
        QCOMPARE(idleTrimMinutesByDefault(), 2.0);
        qputenv("OMAWEB_IDLE_TRIM_MINUTES", "junk");
        QCOMPARE(idleTrimMinutesByDefault(), 5.0);
        qunsetenv("OMAWEB_IDLE_TRIM_MINUTES");
    }
};

QTEST_GUILESS_MAIN(OptionsTest)
#include "tst_options.moc"
