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
};

QTEST_GUILESS_MAIN(SitePrefsTest)
#include "tst_siteprefs.moc"
