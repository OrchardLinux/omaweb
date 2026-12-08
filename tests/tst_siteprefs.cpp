// Per-site JavaScript preferences and host lists in the configuration
// directory.
#include "core/siteprefs.h"

#include <QFile>
#include <QTemporaryDir>
#include <QTest>

using namespace omaweb;

class SitePrefsTest : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void readHostsFormat()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("hosts");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("# a comment\n  Example.COM.  \nnews.example.org # trailing comment\n\n#only.comment\n");
        file.close();
        QCOMPARE(readHosts(path), (QSet<QString>{"example.com", "news.example.org"}));
        QVERIFY(readHosts(dir.filePath("missing")).isEmpty());
    }

    void onByDefault()
    {
        QTemporaryDir dir;
        JavaScriptPrefs prefs(dir.path());
        QVERIFY(prefs.isEnabled("example.com"));
        QVERIFY(!prefs.anyDisabled());
    }

    void turnOffAndOn()
    {
        QTemporaryDir dir;
        const QString config = dir.filePath("omaweb"); // created on first save
        JavaScriptPrefs prefs(config);
        QVERIFY(prefs.setEnabled("Example.com", false));
        QVERIFY(!prefs.isEnabled("example.com"));
        QVERIFY(!prefs.isEnabled("EXAMPLE.COM."));
        QVERIFY(prefs.anyDisabled());

        QFile file(prefs.filePath());
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), QByteArray("example.com\n"));
        file.close();

        // Remembered across starts.
        JavaScriptPrefs again(config);
        QVERIFY(!again.isEnabled("example.com"));

        QVERIFY(prefs.setEnabled("example.com", true));
        QVERIFY(prefs.isEnabled("example.com"));
        QVERIFY(!prefs.anyDisabled());
    }

    void mergesConcurrentEdits()
    {
        // Two windows (or processes) with their own view of the list: each
        // edit merges into the file instead of overwriting the other's.
        QTemporaryDir dir;
        JavaScriptPrefs first(dir.path());
        JavaScriptPrefs second(dir.path());
        QVERIFY(first.setEnabled("a.example", false));
        QVERIFY(second.setEnabled("b.example", false));
        JavaScriptPrefs reader(dir.path());
        QCOMPARE(reader.disabledHosts(), (QSet<QString>{"a.example", "b.example"}));
        QFile file(reader.filePath());
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), QByteArray("a.example\nb.example\n")); // sorted
    }

    void rejectsEmptyHost()
    {
        QTemporaryDir dir;
        JavaScriptPrefs prefs(dir.path());
        QString error;
        QVERIFY(!prefs.setEnabled("  ", false, &error));
        QVERIFY(!error.isEmpty());
    }

    void reportsWriteFailure()
    {
        QTemporaryDir dir;
        QFile blocker(dir.filePath("file"));
        QVERIFY(blocker.open(QIODevice::WriteOnly));
        blocker.close();
        // The configuration "directory" is a file: nothing can be saved.
        JavaScriptPrefs prefs(dir.filePath("file"));
        QString error;
        QVERIFY(!prefs.setEnabled("example.com", false, &error));
        QVERIFY(prefs.isEnabled("example.com"));
    }

    void configDirOverride()
    {
        qputenv("OMAWEB_CONFIG_DIR", "/tmp/omaweb-test-config");
        QCOMPARE(configDir(), QString("/tmp/omaweb-test-config"));
        qunsetenv("OMAWEB_CONFIG_DIR");
        QVERIFY(configDir().endsWith("/omaweb"));
    }

    void permissionsAskFirstThenRemember()
    {
        QTemporaryDir dir;
        const QString config = dir.filePath("omaweb");
        SitePermissions permissions(config);
        QCOMPARE(permissions.answer("example.com", "location"), SitePermissions::Answer::Ask);
        QVERIFY(permissions.remember("Example.COM.", "location", true));
        QVERIFY(permissions.remember("example.com", "camera", false));
        QCOMPARE(permissions.answer("example.com", "location"), SitePermissions::Answer::Allow);
        QCOMPARE(permissions.answer("example.com", "camera"), SitePermissions::Answer::Deny);
        QCOMPARE(permissions.answer("example.com", "microphone"), SitePermissions::Answer::Ask);
        QCOMPARE(permissions.answer("other.example", "location"), SitePermissions::Answer::Ask);

        // Kept on disk, one sorted line per answer.
        QFile file(permissions.filePath());
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), QByteArray("example.com camera deny\nexample.com location allow\n"));
        SitePermissions again(config);
        QCOMPARE(again.answer("example.com", "location"), SitePermissions::Answer::Allow);
    }

    void permissionsChangeAndMergeConcurrentWriters()
    {
        QTemporaryDir dir;
        SitePermissions first(dir.path());
        SitePermissions second(dir.path());
        QVERIFY(first.remember("a.example", "location", true));
        QVERIFY(second.remember("b.example", "notifications", false));
        QVERIFY(first.remember("a.example", "location", false)); // changed mind
        const auto answers = SitePermissions::read(first.filePath());
        QCOMPARE(answers.value("a.example").value("location", true), false);
        QCOMPARE(answers.value("b.example").value("notifications", true), false);
    }

    void permissionsSkipBadLines()
    {
        QTemporaryDir dir;
        QFile file(dir.filePath("permissions"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("# comment\nexample.com location allow\nbroken line\nexample.com camera maybe\n\n");
        file.close();
        SitePermissions permissions(dir.path());
        QCOMPARE(permissions.answer("example.com", "location"), SitePermissions::Answer::Allow);
        QCOMPARE(permissions.answer("example.com", "camera"), SitePermissions::Answer::Ask);
        QString error;
        QVERIFY(!permissions.remember("", "location", true, &error));
        QVERIFY(!permissions.remember("example.com", "two words", true, &error));
    }

    void desktopPagesNoChoiceByDefault()
    {
        QTemporaryDir dir;
        DesktopPagesPrefs prefs(dir.path());
        QVERIFY(!prefs.choice("example.com").has_value());
    }

    void desktopPagesChooseChangeAndForget()
    {
        QTemporaryDir dir;
        const QString config = dir.filePath("omaweb"); // created on first save
        DesktopPagesPrefs prefs(config);
        QVERIFY(prefs.setChoice("Games.Example.com.", false));
        QCOMPARE(prefs.choice("games.example.com"), std::optional<bool>(false));
        QVERIFY(!prefs.choice("example.com").has_value()); // per host, not per domain
        QVERIFY(prefs.setChoice("news.example.org", true));

        QFile file(prefs.filePath());
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), QByteArray("games.example.com off\nnews.example.org on\n"));
        file.close();

        // Another window's object sees the saved choices.
        DesktopPagesPrefs other(config);
        QCOMPARE(other.choice("news.example.org"), std::optional<bool>(true));

        QVERIFY(prefs.setChoice("games.example.com", true));
        QCOMPARE(prefs.choice("games.example.com"), std::optional<bool>(true));
        QVERIFY(prefs.setChoice("games.example.com", std::nullopt));
        QVERIFY(!prefs.choice("games.example.com").has_value());
        QCOMPARE(DesktopPagesPrefs::read(prefs.filePath()), (QHash<QString, bool>{{"news.example.org", true}}));
    }

    void desktopPagesMergesConcurrentWriters()
    {
        QTemporaryDir dir;
        DesktopPagesPrefs first(dir.path());
        DesktopPagesPrefs second(dir.path());
        QVERIFY(first.setChoice("a.example", false));
        QVERIFY(second.setChoice("b.example", true)); // second never read a.example
        first.reload();
        QCOMPARE(first.choice("a.example"), std::optional<bool>(false));
        QCOMPARE(first.choice("b.example"), std::optional<bool>(true));
    }

    void desktopPagesSkipBadLinesAndHosts()
    {
        QTemporaryDir dir;
        QFile file(dir.filePath("desktop-pages-sites"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("# comment\nexample.com off # mobile\nbroken\nexample.org maybe\nexample.net on extra\n");
        file.close();
        DesktopPagesPrefs prefs(dir.path());
        QCOMPARE(prefs.choice("example.com"), std::optional<bool>(false));
        QVERIFY(!prefs.choice("example.org").has_value());
        QVERIFY(!prefs.choice("example.net").has_value());
        QString error;
        QVERIFY(!prefs.setChoice("", true, &error));
        QVERIFY(!prefs.setChoice("two words", true, &error));
    }

    void desktopPagesReportsWriteFailure()
    {
        QTemporaryDir dir;
        QFile blocker(dir.filePath("file"));
        QVERIFY(blocker.open(QIODevice::WriteOnly));
        blocker.close();
        DesktopPagesPrefs prefs(dir.filePath("file"));
        QString error;
        QVERIFY(!prefs.setChoice("example.com", false, &error));
        QVERIFY(!prefs.choice("example.com").has_value());
    }
};

QTEST_GUILESS_MAIN(SitePrefsTest)
#include "tst_siteprefs.moc"
