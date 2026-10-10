#include "contentFilter.h"

#include <QTest>

using ContentFilter::Scope;

class TestContentFilter : public QObject {
    Q_OBJECT
private slots:
    void normalizedTokens_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<QStringList>("tokens");
        QTest::newRow("case and punctuation") << "Hello, World!" << QStringList{"hello", "world"};
        QTest::newRow("diacritics") << "naïve café" << QStringList{"naive", "cafe"};
        QTest::newRow("sharp s") << "Straße" << QStringList{"strasse"};
        QTest::newRow("leetspeak") << "s3x p0rn$tar" << QStringList{"sex", "pornstar"};
        QTest::newRow("underscores split") << "x--y__z" << QStringList{"x", "y", "z"};
        QTest::newRow("empty") << "" << QStringList{};
    }
    void normalizedTokens() {
        QFETCH(QString, text);
        QFETCH(QStringList, tokens);
        QCOMPARE(ContentFilter::normalizedTokens(text), tokens);
    }

    void restricted_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<bool>("strict");
        QTest::addColumn<bool>("imageQuery");
        QTest::newRow("whole word") << "sexy" << true << true;
        QTest::newRow("case/leet") << "S3XY outfits" << true << true;
        QTest::newRow("phrase") << "Sexual   intercourse" << true << true;
        QTest::newRow("stem in compound") << "pornography" << true << true;
        QTest::newRow("innocent substring") << "Essex county" << false << false;
        QTest::newRow("image-only term") << "undressing" << false << true;
        QTest::newRow("innocent theme") << "Animals at the farm" << false << false;
        QTest::newRow("empty") << "" << false << false;
    }
    void restricted() {
        QFETCH(QString, text);
        QFETCH(bool, strict);
        QFETCH(bool, imageQuery);
        QCOMPARE(ContentFilter::containsRestrictedTerm(text, Scope::Strict), strict);
        QCOMPARE(ContentFilter::containsRestrictedTerm(text, Scope::ImageQuery), imageQuery);
    }
};

QTEST_GUILESS_MAIN(TestContentFilter)
#include "tst_contentfilter.moc"
