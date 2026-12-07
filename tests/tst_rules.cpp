// The shipped filter data: valid WebKit content-blocker JSON whose
// identifier is its SHA-256, as tools/update-web-filter.py writes it.
#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

class RulesTest : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void versionIsChecksum()
    {
        QFile rules(OMAWEB_SOURCE_DIR "/data/rules.json");
        QFile version(OMAWEB_SOURCE_DIR "/data/rules.version");
        QVERIFY(rules.open(QIODevice::ReadOnly));
        QVERIFY(version.open(QIODevice::ReadOnly));
        QCOMPARE(QString::fromLatin1(version.readAll()).trimmed(),
                 QString::fromLatin1(QCryptographicHash::hash(rules.readAll(), QCryptographicHash::Sha256).toHex()));
    }

    void rulesAreContentBlockers()
    {
        QFile rules(OMAWEB_SOURCE_DIR "/data/rules.json");
        QVERIFY(rules.open(QIODevice::ReadOnly));
        QJsonParseError error;
        const QJsonDocument document = QJsonDocument::fromJson(rules.readAll(), &error);
        QCOMPARE(error.error, QJsonParseError::NoError);
        QVERIFY(document.isArray());
        const QJsonArray array = document.array();
        QCOMPARE(array.size(), 6540 + 8);
        for (const QJsonValue &value : array) {
            const QJsonObject rule = value.toObject();
            const QJsonObject trigger = rule.value("trigger").toObject();
            QVERIFY(trigger.value("url-filter").toString().startsWith("^https?://"));
            QCOMPARE(trigger.value("load-type").toArray(), QJsonArray{"third-party"});
            QCOMPARE(rule.value("action").toObject().value("type").toString(), QString("block"));
        }
    }
};

QTEST_GUILESS_MAIN(RulesTest)
#include "tst_rules.moc"
