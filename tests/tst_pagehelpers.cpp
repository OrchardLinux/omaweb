// Certificate codes, recent files, download names and the bar's address.
#include "core/pagehelpers.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>

using namespace omaweb;

class PageHelpersTest : public QObject
{
    Q_OBJECT

    static void touch(const QString &path)
    {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("x");
    }

private Q_SLOTS:
    void certificateCodes_data()
    {
        QTest::addColumn<unsigned>("flags");
        QTest::addColumn<QString>("code");
        QTest::newRow("unknown CA") << 1u << "net::ERR_CERT_AUTHORITY_INVALID";
        QTest::newRow("wrong host") << 2u << "net::ERR_CERT_COMMON_NAME_INVALID";
        QTest::newRow("not yet valid") << 4u << "net::ERR_CERT_DATE_INVALID";
        QTest::newRow("expired") << 8u << "net::ERR_CERT_DATE_INVALID";
        QTest::newRow("revoked wins") << (16u | 1u | 8u) << "net::ERR_CERT_REVOKED";
        QTest::newRow("date before CA") << (8u | 1u) << "net::ERR_CERT_DATE_INVALID";
        QTest::newRow("insecure") << 32u << "net::ERR_CERT_WEAK_SIGNATURE_ALGORITHM";
        QTest::newRow("generic") << 64u << "net::ERR_CERT_INVALID";
        QTest::newRow("none") << 0u << "net::ERR_CERT_INVALID";
    }
    void certificateCodes()
    {
        QFETCH(unsigned, flags);
        QFETCH(QString, code);
        QCOMPARE(certificateErrorCode(flags), code);
    }

    void accept_data()
    {
        QTest::addColumn<QStringList>("accept");
        QTest::addColumn<QString>("mime");
        QTest::addColumn<QString>("name");
        QTest::addColumn<bool>("accepted");
        QTest::newRow("anything") << QStringList() << "application/pdf" << "a.pdf" << true;
        QTest::newRow("group") << QStringList{"image/*"} << "image/jpeg" << "a.jpg" << true;
        QTest::newRow("group, other") << QStringList{"image/*"} << "application/pdf" << "a.pdf" << false;
        QTest::newRow("exact") << QStringList{"application/pdf"} << "application/pdf" << "a.pdf" << true;
        QTest::newRow("extension") << QStringList{".PDF", ".txt"} << "" << "Itinerary.pdf" << true;
        QTest::newRow("extension, other") << QStringList{".pdf"} << "text/plain" << "notes.txt" << false;
    }
    void accept()
    {
        QFETCH(QStringList, accept);
        QFETCH(QString, mime);
        QFETCH(QString, name);
        QFETCH(bool, accepted);
        QCOMPARE(acceptsFile(accept, mime, name), accepted);
    }

    void recentFiles()
    {
        QTemporaryDir dir;
        const QString photo = dir.filePath("harbour dusk.jpg");
        const QString pdf = dir.filePath("itinerary.pdf");
        const QString notes = dir.filePath("story.md");
        const QString old = dir.filePath("old.txt");
        touch(photo);
        touch(pdf);
        touch(notes);
        touch(old);
        auto bookmark = [](const QString &path, const char *mime, const char *modified) {
            return QStringLiteral("<bookmark href=\"%1\" added=\"2026-01-01T00:00:00Z\" modified=\"%2\" visited=\"%2\">"
                                  "<info><metadata owner=\"http://freedesktop.org\"><mime:mime-type type=\"%3\"/>"
                                  "</metadata></info></bookmark>\n")
                .arg(QString::fromUtf8(QUrl::fromLocalFile(path).toEncoded()), QLatin1String(modified), QLatin1String(mime));
        };
        QString xbel = QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<xbel version=\"1.0\" "
                                      "xmlns:bookmark=\"http://www.freedesktop.org/standards/desktop-bookmarks\" "
                                      "xmlns:mime=\"http://www.freedesktop.org/standards/shared-mime-info\">\n");
        xbel += bookmark(pdf, "application/pdf", "2026-12-05T09:00:00.123456Z");
        xbel += bookmark(photo, "image/jpeg", "2026-12-06T18:30:00.000001Z");
        xbel += bookmark(dir.filePath("gone.png"), "image/png", "2026-12-07T08:00:00Z"); // deleted since
        xbel += bookmark(notes, "text/markdown", "2026-12-04T12:00:00Z");
        xbel += bookmark(old, "text/plain", "2026-11-01T12:00:00Z");
        xbel += QStringLiteral("<bookmark href=\"https://example.com/\" modified=\"2026-12-07T09:00:00Z\"/>\n</xbel>\n");
        const QString path = dir.filePath("recently-used.xbel");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(xbel.toUtf8());
        file.close();

        const QList<RecentFile> newest = readRecentFiles(path, {});
        QCOMPARE(newest.size(), 3);
        QCOMPARE(newest[0].path, photo);
        QCOMPARE(newest[0].mimeType, QString("image/jpeg"));
        QCOMPARE(newest[1].path, pdf);
        QCOMPARE(newest[2].path, notes);

        const QList<RecentFile> images = readRecentFiles(path, {"image/*"});
        QCOMPARE(images.size(), 1);
        QCOMPARE(images[0].path, photo);

        QCOMPARE(readRecentFiles(path, {}, -1).size(), 4);
        QVERIFY(readRecentFiles(dir.filePath("missing.xbel"), {}).isEmpty());
    }

    void downloadNames()
    {
        QTemporaryDir dir;
        QCOMPARE(downloadPath(dir.path(), "itinerary.pdf"), dir.filePath("itinerary.pdf"));
        touch(dir.filePath("itinerary.pdf"));
        QCOMPARE(downloadPath(dir.path(), "itinerary.pdf"), dir.filePath("itinerary (1).pdf"));
        touch(dir.filePath("itinerary (1).pdf"));
        QCOMPARE(downloadPath(dir.path(), "itinerary.pdf"), dir.filePath("itinerary (2).pdf"));
        touch(dir.filePath("src.tar.gz"));
        QCOMPARE(downloadPath(dir.path(), "src.tar.gz"), dir.filePath("src (1).tar.gz"));
        // No way out of the directory, no hidden files, never empty.
        QCOMPARE(downloadPath(dir.path(), "../../etc/passwd"), dir.filePath("passwd"));
        QCOMPARE(downloadPath(dir.path(), "..\\evil.exe"), dir.filePath("evil.exe"));
        QCOMPARE(downloadPath(dir.path(), ".bashrc"), dir.filePath("bashrc"));
        QCOMPARE(downloadPath(dir.path(), ""), dir.filePath("download"));
        QCOMPARE(downloadPath(dir.path(), "README"), dir.filePath("README"));
    }

    void barAddress_data()
    {
        QTest::addColumn<QString>("uri");
        QTest::addColumn<QString>("shown");
        QTest::newRow("bare host") << "https://example.com/" << "example.com";
        QTest::newRow("www") << "https://www.example.com/" << "example.com";
        QTest::newRow("path") << "http://example.com/field-report/" << "example.com/field-report/";
        QTest::newRow("query") << "https://html.duckduckgo.com/html/?q=horses" << "html.duckduckgo.com/html/?q=horses";
        QTest::newRow("blank") << "about:blank" << "";
        QTest::newRow("empty") << "" << "";
        QTest::newRow("file") << "file:///home/tablet/a.html" << "file:///home/tablet/a.html";
    }
    void barAddress()
    {
        QFETCH(QString, uri);
        QFETCH(QString, shown);
        QCOMPARE(displayAddress(uri), shown);
    }

    void addressPieces_data()
    {
        QTest::addColumn<QString>("display");
        QTest::addColumn<QString>("registrable");
        QTest::addColumn<QString>("prefix");
        QTest::addColumn<QString>("domain");
        QTest::addColumn<QString>("suffix");
        QTest::newRow("subdomain, path") << "news.example.com/field-report/" << "example.com" << "news." << "example.com" << "/field-report/";
        QTest::newRow("no subdomain") << "example.com" << "example.com" << "" << "example.com" << "";
        QTest::newRow("two-level suffix") << "a.b.example.co.uk/x?q=1" << "example.co.uk" << "a.b." << "example.co.uk" << "/x?q=1";
        QTest::newRow("long host") << "very-long-subdomain-name.another-level.example.org/a/b/c"
                                   << "example.org" << "very-long-subdomain-name.another-level." << "example.org" << "/a/b/c";
        QTest::newRow("port") << "dev.example.com:8080/" << "example.com" << "dev." << "example.com" << ":8080/";
        QTest::newRow("ipv4") << "192.168.1.10:8080/admin" << "1.10" << "" << "192.168.1.10" << ":8080/admin";
        QTest::newRow("ipv6") << "[2001:db8::1]:8443/" << "" << "" << "[2001:db8::1]" << ":8443/";
        QTest::newRow("localhost") << "localhost:3000/" << "localhost" << "" << "localhost" << ":3000/";
        QTest::newRow("not the host's end") << "example.com/" << "other.org" << "" << "example.com" << "/";
        QTest::newRow("label boundary") << "myexample.com" << "example.com" << "" << "myexample.com" << "";
        QTest::newRow("file") << "file:///tmp/page.html" << "" << "" << "file:///tmp/page.html" << "";
        QTest::newRow("empty") << "" << "" << "" << "" << "";
    }
    void addressPieces()
    {
        QFETCH(QString, display);
        QFETCH(QString, registrable);
        QFETCH(QString, prefix);
        QFETCH(QString, domain);
        QFETCH(QString, suffix);
        const AddressParts parts = splitDisplayAddress(display, registrable);
        QCOMPARE(parts.prefix, prefix);
        QCOMPARE(parts.domain, domain);
        QCOMPARE(parts.suffix, suffix);
        QCOMPARE(parts.prefix + parts.domain + parts.suffix, display); // never a different text
    }

    void fallbackDomains_data()
    {
        QTest::addColumn<QString>("host");
        QTest::addColumn<QString>("domain");
        QTest::newRow("plain") << "example.com" << "example.com";
        QTest::newRow("subdomains") << "a.b.example.com" << "example.com";
        QTest::newRow("co.uk") << "news.bbc.co.uk" << "bbc.co.uk";
        QTest::newRow("com.au") << "www.abc.com.au" << "abc.com.au";
        QTest::newRow("not a second level") << "maps.google.de" << "google.de";
        QTest::newRow("one label") << "localhost" << "localhost";
        QTest::newRow("ipv4") << "10.0.0.1" << "10.0.0.1";
        QTest::newRow("ipv6") << "[::1]" << "[::1]";
        QTest::newRow("empty") << "" << "";
    }
    void fallbackDomains()
    {
        QFETCH(QString, host);
        QFETCH(QString, domain);
        QCOMPARE(fallbackRegistrableDomain(host), domain);
    }

    void navigationSchemes_data()
    {
        QTest::addColumn<QString>("uri");
        QTest::addColumn<bool>("userInitiated");
        QTest::addColumn<int>("expected");

        const int allow = int(NavigationSchemeAction::AllowInWebView);
        const int openExt = int(NavigationSchemeAction::OpenExternal);
        const int ignore = int(NavigationSchemeAction::Ignore);

        QTest::newRow("https") << "https://x.com/home" << false << allow;
        QTest::newRow("http") << "http://example.com" << true << allow;
        QTest::newRow("about") << "about:blank" << false << allow;
        QTest::newRow("file") << "file:///tmp/test.pdf" << false << allow;
        QTest::newRow("data") << "data:text/html,hello" << false << allow;
        QTest::newRow("blob") << "blob:https://example.com/1234" << false << allow;
        QTest::newRow("javascript") << "javascript:void(0)" << true << allow;
        QTest::newRow("pdfjs viewer") << "webkit-pdfjs-viewer://pdfjs/web/viewer.html" << false << allow;
        QTest::newRow("webkit internal") << "webkit://internal" << false << allow;
        QTest::newRow("auto app redirect") << "twitter://timeline" << false << ignore;
        QTest::newRow("auto store redirect") << "itms-apps://itunes.apple.com/app/id123" << false << ignore;
        QTest::newRow("tapped mailto") << "mailto:user@example.com" << true << openExt;
        QTest::newRow("tapped tel") << "tel:+15551234567" << true << openExt;
        QTest::newRow("tapped app link") << "twitter://timeline" << true << openExt;
        QTest::newRow("auto mailto ignored") << "mailto:user@example.com" << false << ignore;
    }
    void navigationSchemes()
    {
        QFETCH(QString, uri);
        QFETCH(bool, userInitiated);
        QFETCH(int, expected);
        QCOMPARE(int(classifyNavigationScheme(uri, userInitiated)), expected);
    }

    void missingMediaPackages()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QCOMPARE(missingMediaPackagesIn(dir.path()),
                 (QStringList{"gst-plugins-base", "gst-plugins-good", "gst-plugins-bad", "gst-libav"}));

        touch(dir.filePath("libgstopus.so"));
        touch(dir.filePath("libgstisomp4.so"));
        touch(dir.filePath("libgstlibav.so"));
        // With libgstlibav.so present (avdec_aac), gst-plugins-bad must not be reported missing.
        QVERIFY(missingMediaPackagesIn(dir.path()).isEmpty());

        QVERIFY(QFile::remove(dir.filePath("libgstlibav.so")));
        touch(dir.filePath("libgstfdkaac.so"));
        QCOMPARE(missingMediaPackagesIn(dir.path()), (QStringList{"gst-libav"}));
    }
};

QTEST_GUILESS_MAIN(PageHelpersTest)
#include "tst_pagehelpers.moc"
