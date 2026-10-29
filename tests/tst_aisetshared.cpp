#include "aiRuleSetShared.h"
#include "aiWordSetShared.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

using AiRuleSetShared::TypeCounts;

namespace {
QJsonObject json(const char* text) {
    return QJsonDocument::fromJson(QByteArray(text)).object();
}

QStringList types(const QVariantMap& result) {
    QStringList out;
    for (const auto& q : result.value("questions").toList())
        out << q.toMap().value("type").toString();
    return out;
}
}

class TestAiSetShared : public QObject {
    Q_OBJECT
private slots:
    void parseWords() {
        const auto words = AiWordSetShared::parseWords(
            QStringLiteral(R"({"words":[{"expression":"la cuchara","hint":"spoon","exampleUsage":"Uso la cuchara."}]})"),
            3, 0);
        QCOMPARE(words.size(), 1);
        QCOMPARE(words.first().toMap().value("exampleUsage").toString(), QStringLiteral("Uso ** *******."));
        const auto w = words.first().toMap();
        QCOMPARE(w.value("expression").toString(), QStringLiteral("la cuchara"));
        QCOMPARE(w.value("hint").toString(), QStringLiteral("spoon"));
        QCOMPARE(w.value("languageFrom").toInt(), 3);
        QCOMPARE(w.value("languageTo").toInt(), 0);
        QVERIFY(w.value("imagePath").toString().isEmpty());
    }

    void maskExample_data() {
        QTest::addColumn<QString>("example");
        QTest::addColumn<QString>("expression");
        QTest::addColumn<QString>("masked");
        QTest::newRow("marked") << "I use a [[spoon]] every day." << "spoon" << "I use a ***** every day.";
        QTest::newRow("marked inflection") << "Yesterday I [[went]] home." << "go" << "Yesterday I **** home.";
        QTest::newRow("multi-word keeps spaces") << "[[La cuchara]] está aquí." << "la cuchara" << "** ******* está aquí.";
        QTest::newRow("apostrophe kept") << "Mi piace [[l'acqua]]." << "acqua" << "Mi piace *'*****.";
        QTest::newRow("unmarked, case-insensitive") << "The CAT sat." << "cat" << "The *** sat.";
        QTest::newRow("no partial word") << "A category of cats." << "cat" << "A category of cats.";
        QTest::newRow("combining accent is one letter") << QString::fromUtf8("Un cafe\u0301 noir.") << QString::fromUtf8("cafe\u0301") << "Un **** noir.";
        QTest::newRow("unspaced script") << QString::fromUtf8("我喜欢吃苹果。") << QString::fromUtf8("苹果") << QString::fromUtf8("我喜欢吃**。");
        QTest::newRow("stray marker removed") << "Broken [[mark" << "mark" << "Broken ****";
        QTest::newRow("absent word untouched") << "No match here." << "zebra" << "No match here.";
    }
    void maskExample() {
        QFETCH(QString, example);
        QFETCH(QString, expression);
        QFETCH(QString, masked);
        QCOMPARE(AiWordSetShared::maskExample(example, expression), masked);
    }

    void parseWords_masksExamples() {
        const auto words = AiWordSetShared::parseWords(
            QStringLiteral(R"({"words":[{"expression":"la cuchara","hint":"spoon","exampleUsage":"Uso [[la cuchara]]."}]})"),
            3, 0);
        QCOMPARE(words.first().toMap().value("exampleUsage").toString(), QStringLiteral("Uso ** *******."));
        QCOMPARE(words.first().toMap().value("expression").toString(), QStringLiteral("la cuchara"));
    }

    void parseWords_garbage() {
        QVERIFY(AiWordSetShared::parseWords(QStringLiteral("not json"), 0, 0).isEmpty());
        QVERIFY(AiWordSetShared::parseWords(QStringLiteral(R"({"other":[]})"), 0, 0).isEmpty());
    }

    void theory_skipsBlankParagraphs() {
        const auto r = AiRuleSetShared::parseRuleSet(json(R"({"theory":["  First.  ","", "   "]})"), {});
        const auto blocks = r.value("theory").toMap().value("blocks").toList();
        QCOMPARE(blocks.size(), 1);
        QCOMPARE(blocks.first().toMap().value("value").toString(), QStringLiteral("First."));
        QCOMPARE(blocks.first().toMap().value("kind").toString(), QStringLiteral("text"));
    }

    void theoryBlocks_mapsHeadingsTextAndTables() {
        const auto r = AiRuleSetShared::parseRuleSet(json(R"({"theoryBlocks":[
            {"kind":"heading","text":"  Lokal\nadverbien ","level":7},
            {"kind":"text","text":"**wo?**\\n*Ich bin draußen.*"},
            {"kind":"table","rows":[["wo?","wohin?"],["rechts"],[]]},
            {"kind":"table","rows":[["header only"]]},
            {"kind":"text","text":"   "},
            {"kind":"image","text":"x.png"}
        ],"theory":["ignored when theoryBlocks is present"]})"), {});
        const auto blocks = r.value("theory").toMap().value("blocks").toList();
        QCOMPARE(blocks.size(), 3);
        const auto heading = blocks.at(0).toMap();
        QCOMPARE(heading.value("kind").toString(), QStringLiteral("heading"));
        QCOMPARE(heading.value("value").toString(), QStringLiteral("Lokal adverbien"));
        QCOMPARE(heading.value("level").toInt(), 3);
        QCOMPARE(blocks.at(1).toMap().value("value").toString(), QStringLiteral("**wo?**\n*Ich bin draußen.*"));
        const auto table = blocks.at(2).toMap();
        QCOMPARE(table.value("kind").toString(), QStringLiteral("table"));
        QCOMPARE(table.value("value").toString(), QStringLiteral(R"([["wo?","wohin?"],["rechts",""]])"));
    }

    void theory_legacyParagraphsWithoutTheoryBlocks() {
        const auto r = AiRuleSetShared::parseRuleSet(json(R"({"theory":["Old backend."]})"), {});
        const auto blocks = r.value("theory").toMap().value("blocks").toList();
        QCOMPARE(blocks.size(), 1);
        QCOMPARE(blocks.first().toMap().value("kind").toString(), QStringLiteral("text"));
    }

    void gap_normalizesBlanksAndChecksAnswerCount() {
        const auto r = AiRuleSetShared::parseRuleSet(json(R"({"gapQuestions":[
            {"text":"I ______ home and she … too.","answers":["went","did"]},
            {"text":"No blank here.","answers":["x"]},
            {"text":"One ___ blank.","answers":["a","b"]}
        ]})"), TypeCounts{.gap = 5});
        const auto qs = r.value("questions").toList();
        QCOMPARE(qs.size(), 1);
        const auto q = qs.first().toMap();
        QCOMPARE(q.value("text").toString(), QStringLiteral("I ___ home and she ___ too."));
        QCOMPARE(q.value("answers").toList().size(), 2);
    }

    void mc_dropsBadCorrectIndex() {
        const auto r = AiRuleSetShared::parseRuleSet(json(R"({"mcQuestions":[
            {"text":"Pick","options":["a","b","c"],"correctIndex":1},
            {"text":"Out of range","options":["a","b"],"correctIndex":2},
            {"text":"Missing index","options":["a","b"]},
            {"text":"One option","options":["a"],"correctIndex":0}
        ]})"), TypeCounts{.mc = 5});
        const auto qs = r.value("questions").toList();
        QCOMPARE(qs.size(), 1);
        const auto q = qs.first().toMap();
        QCOMPARE(q.value("type").toString(), QStringLiteral("mc"));
        QCOMPARE(q.value("correctIndices").toList(), QVariantList{1});
        QVERIFY(q.value("singleAnswer").toBool());
    }

    void combo_requiresSingleBlank_andWrapsOptionsPerGap() {
        const auto r = AiRuleSetShared::parseRuleSet(json(R"({"comboQuestions":[
            {"text":"She ____ here.","options":["is","are","be"],"correctIndex":0},
            {"text":"Two ___ blanks ___.","options":["a","b"],"correctIndex":0}
        ]})"), TypeCounts{.combobox = 5});
        const auto qs = r.value("questions").toList();
        QCOMPARE(qs.size(), 1);
        const auto q = qs.first().toMap();
        QCOMPARE(q.value("text").toString(), QStringLiteral("She ___ here."));
        QCOMPARE(q.value("answers").toList(), QVariantList{"is"});
        // Regression (c66a605): one option list per blank, not a flat list.
        const auto perGap = q.value("optionsPerGap").toList();
        QCOMPARE(perGap.size(), 1);
        QCOMPARE(perGap.first().toList().size(), 3);
    }

    void dragdrop_keepsOptions() {
        const auto r = AiRuleSetShared::parseRuleSet(json(R"({"dragdropQuestions":[
            {"text":"He (  ) late.","options":["was","were","be"],"correctIndex":0}
        ]})"), TypeCounts{.dragdrop = 1});
        const auto q = r.value("questions").toList().value(0).toMap();
        QCOMPARE(q.value("type").toString(), QStringLiteral("dragdrop"));
        QCOMPARE(q.value("text").toString(), QStringLiteral("He ___ late."));
        QCOMPARE(q.value("options").toList().size(), 3);
    }

    void capsAndInterleavesTypes() {
        // Three valid gaps and two valid mcs, but only 2 + 1 requested.
        const auto r = AiRuleSetShared::parseRuleSet(json(R"({
            "gapQuestions":[{"text":"a ___","answers":["1"]},{"text":"b ___","answers":["2"]},
                            {"text":"c ___","answers":["3"]}],
            "mcQuestions":[{"text":"m1","options":["x","y"],"correctIndex":0},
                           {"text":"m2","options":["x","y"],"correctIndex":1}]
        })"), TypeCounts{.gap = 2, .mc = 1});
        QCOMPARE(types(r), (QStringList{"gap", "mc", "gap"}));
        QCOMPARE(r.value("requestedCount").toInt(), 3);
    }

    void requestedCount_isClamped() {
        const auto r = AiRuleSetShared::parseRuleSet({}, TypeCounts{.gap = 999, .mc = -4});
        QCOMPARE(r.value("requestedCount").toInt(), AiRuleSetShared::kMaxQuestionCount);
        QVERIFY(r.value("questions").toList().isEmpty());
    }

    void prompt_clipsThemeAndCounts() {
        const QString longTheme(500, QLatin1Char('a'));
        const QString prompt = AiWordSetShared::buildPrompt(longTheme, 0, 3, 1000);
        QVERIFY(prompt.contains(QString(AiWordSetShared::kMaxThemeLength, QLatin1Char('a'))));
        QVERIFY(!prompt.contains(QString(AiWordSetShared::kMaxThemeLength + 1, QLatin1Char('a'))));
        QVERIFY(prompt.startsWith(QStringLiteral("Generate exactly %1 ").arg(AiWordSetShared::kMaxWordCount)));
    }
};

QTEST_GUILESS_MAIN(TestAiSetShared)
#include "tst_aisetshared.moc"
