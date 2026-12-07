// What the address field makes of typed text. Expected values follow
// Berkay Kösebay's address_uri() and site_host() in omarchy-web.
#include "core/address.h"

#include <QTest>

using namespace omaweb;

class AddressTest : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void addresses_data()
    {
        QTest::addColumn<QString>("typed");
        QTest::addColumn<QString>("uri");

        QTest::newRow("empty") << "" << "";
        QTest::newRow("blank") << "   " << "";
        QTest::newRow("https kept") << "https://example.com/a?b=c" << "https://example.com/a?b=c";
        QTest::newRow("scheme case") << "HTTP://Example.com" << "HTTP://Example.com";
        QTest::newRow("about") << "about:blank" << "about:blank";
        QTest::newRow("file url") << "file:///etc/hostname" << "file:///etc/hostname";
        QTest::newRow("path") << "/usr/share/doc/index.html" << "file:///usr/share/doc/index.html";
        QTest::newRow("path with space") << "/tmp/a b.html" << "file:///tmp/a%20b.html";
        QTest::newRow("host") << "example.com" << "https://example.com";
        QTest::newRow("host trimmed") << "  wikipedia.org  " << "https://wikipedia.org";
        QTest::newRow("host path") << "en.wikipedia.org/wiki/IPhone_5" << "https://en.wikipedia.org/wiki/IPhone_5";
        QTest::newRow("host port") << "example.com:8080/x" << "https://example.com:8080/x";
        QTest::newRow("localhost") << "localhost" << "http://localhost";
        QTest::newRow("localhost port") << "localhost:3000" << "http://localhost:3000";
        QTest::newRow("loopback") << "127.0.0.1:8000" << "http://127.0.0.1:8000";
        QTest::newRow("ipv6 loopback") << "[::1]:8080" << "http://[::1]:8080";
        QTest::newRow("ipv6") << "[2001:db8::1]" << "https://[2001:db8::1]";
        QTest::newRow("bare word with port") << "router:80" << "https://router:80";
        QTest::newRow("user info") << "me@mail.example.org" << "https://me@mail.example.org";
        QTest::newRow("word") << "linux" << "https://html.duckduckgo.com/html/?q=linux";
        QTest::newRow("words") << "iphone 5 battery" << "https://html.duckduckgo.com/html/?q=iphone+5+battery";
        QTest::newRow("dotted words") << "what is example.com" << "https://html.duckduckgo.com/html/?q=what+is+example.com";
        QTest::newRow("bad port") << "foo:bar" << "https://html.duckduckgo.com/html/?q=foo%3Abar";
        QTest::newRow("port too big") << "example.com:70000" << "https://html.duckduckgo.com/html/?q=example.com%3A70000";
        QTest::newRow("unicode") << "smørrebrød" << "https://html.duckduckgo.com/html/?q=sm%C3%B8rrebr%C3%B8d";
        QTest::newRow("symbols") << "c++ & qt" << "https://html.duckduckgo.com/html/?q=c%2B%2B+%26+qt";
    }

    void addresses()
    {
        QFETCH(QString, typed);
        QFETCH(QString, uri);
        QCOMPARE(addressToUri(typed), uri);
    }

    void hosts_data()
    {
        QTest::addColumn<QString>("uri");
        QTest::addColumn<QString>("host");

        QTest::newRow("https") << "https://Example.COM/path" << "example.com";
        QTest::newRow("http port") << "http://example.com:8080/" << "example.com";
        QTest::newRow("trailing dot") << "https://example.com./" << "example.com";
        QTest::newRow("file") << "file:///etc/hostname" << "";
        QTest::newRow("about") << "about:blank" << "";
        QTest::newRow("empty") << "" << "";
        QTest::newRow("idn") << "https://bücher.example/" << "xn--bcher-kva.example";
    }

    void hosts()
    {
        QFETCH(QString, uri);
        QFETCH(QString, host);
        QCOMPARE(siteHost(uri), host);
    }
};

QTEST_GUILESS_MAIN(AddressTest)
#include "tst_address.moc"
