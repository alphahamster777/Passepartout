#include "theoryTextFormat.h"

#include <QFont>
#include <QTest>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>

namespace {
// Format of the character at pos (QTextCursor reports the one before it).
QTextCharFormat formatAt(QTextDocument& doc, int pos) {
    QTextCursor c(&doc);
    c.setPosition(pos + 1);
    return c.charFormat();
}
}

class TestTheoryTextFormat : public QObject {
    Q_OBJECT
private slots:
    void roundTrip_data() {
        QTest::addColumn<QString>("markup");
        QTest::newRow("plain") << "Just text.";
        QTest::newRow("bold and italic") << "Modal **can** and *I can swim.*";
        QTest::newRow("both") << "A ***very*** strong word";
        QTest::newRow("italic inside bold") << "**bold *both* bold**";
        QTest::newRow("bold then italic") << "**a***b*";
        QTest::newRow("bullets") << "Examples:\n- *I can swim.*\n- **could** (past)\nEnd";
        QTest::newRow("empty lines") << "One\n\nTwo";
        QTest::newRow("stray star") << "2 * 3 = 6";
        QTest::newRow("empty") << "";
    }
    void roundTrip() {
        QFETCH(QString, markup);
        QTextDocument doc;
        TheoryTextFormat::setMarkup(&doc, markup);
        QCOMPARE(TheoryTextFormat::toMarkup(&doc), markup);
    }

    void setMarkup_showsFormattingNotMarks() {
        QTextDocument doc;
        TheoryTextFormat::setMarkup(&doc, QStringLiteral("Use **can** here\n- *one*"));
        QCOMPARE(doc.toPlainText(), QStringLiteral("Use can here\n• one"));
        QVERIFY(formatAt(doc, 4).fontWeight() > QFont::Medium);     // "c" of can
        QVERIFY(formatAt(doc, 0).fontWeight() <= QFont::Medium);    // "U"
        QVERIFY(formatAt(doc, 15).fontItalic());                    // "o" of one
        QVERIFY(!formatAt(doc, 13).fontItalic());                   // the bullet
    }

    void hyphenBulletTypedByHand_isKept() {
        QTextDocument doc;
        doc.setPlainText(QStringLiteral("- typed"));
        QCOMPARE(TheoryTextFormat::toMarkup(&doc), QStringLiteral("- typed"));
    }

    void toggleBold_selectionThenOff() {
        QTextDocument doc;
        TheoryTextFormat::setMarkup(&doc, QStringLiteral("I can swim"));
        TheoryTextFormat::toggleBold(&doc, 2, 5);
        QCOMPARE(TheoryTextFormat::toMarkup(&doc), QStringLiteral("I **can** swim"));
        TheoryTextFormat::toggleBold(&doc, 2, 5);
        QCOMPARE(TheoryTextFormat::toMarkup(&doc), QStringLiteral("I can swim"));
    }

    void toggleItalic_emptySelectionTakesWord() {
        QTextDocument doc;
        TheoryTextFormat::setMarkup(&doc, QStringLiteral("I can swim"));
        TheoryTextFormat::toggleItalic(&doc, 7, 7);
        QCOMPARE(TheoryTextFormat::toMarkup(&doc), QStringLiteral("I can *swim*"));
    }

    void toggleBold_partlyBoldTurnsAllOn() {
        QTextDocument doc;
        TheoryTextFormat::setMarkup(&doc, QStringLiteral("**I** can"));
        TheoryTextFormat::toggleBold(&doc, 0, 5);
        QCOMPARE(TheoryTextFormat::toMarkup(&doc), QStringLiteral("**I can**"));
    }

    void mixedStylesSideBySide_roundTrip() {
        QTextDocument doc;
        TheoryTextFormat::setMarkup(&doc, QStringLiteral("Modal verbs **can** go"));
        TheoryTextFormat::toggleItalic(&doc, 8, 13); // "rbs c"
        const QString markup = TheoryTextFormat::toMarkup(&doc);
        QTextDocument reloaded;
        TheoryTextFormat::setMarkup(&reloaded, markup);
        QCOMPARE(TheoryTextFormat::toMarkup(&reloaded), markup);
        QCOMPARE(reloaded.toPlainText(), QStringLiteral("Modal verbs can go"));
        QVERIFY(formatAt(reloaded, 12).fontItalic());                  // "c"
        QVERIFY(formatAt(reloaded, 12).fontWeight() > QFont::Medium);
        QVERIFY(!formatAt(reloaded, 13).fontItalic());                 // "a"
        QVERIFY(formatAt(reloaded, 13).fontWeight() > QFont::Medium);
    }

    void spacesStayOutsideMarkers() {
        QTextDocument doc;
        TheoryTextFormat::setMarkup(&doc, QStringLiteral("a can b"));
        TheoryTextFormat::toggleBold(&doc, 1, 6); // " can " including both spaces
        QCOMPARE(TheoryTextFormat::toMarkup(&doc), QStringLiteral("a **can** b"));
    }

    void toggleBullets_onAndOff() {
        QTextDocument doc;
        TheoryTextFormat::setMarkup(&doc, QStringLiteral("one\ntwo\nthree"));
        TheoryTextFormat::toggleBullets(&doc, 0, 5); // "one" and "two"
        QCOMPARE(TheoryTextFormat::toMarkup(&doc), QStringLiteral("- one\n- two\nthree"));
        TheoryTextFormat::toggleBullets(&doc, 2, 8);
        QCOMPARE(TheoryTextFormat::toMarkup(&doc), QStringLiteral("one\ntwo\nthree"));
    }

    void softLineBreakIsANewline() {
        QTextDocument doc;
        QTextCursor c(&doc);
        c.insertText(QStringLiteral("a") + QChar(0x2028) + QStringLiteral("b"));
        QCOMPARE(TheoryTextFormat::toMarkup(&doc), QStringLiteral("a\nb"));
    }
};

QTEST_MAIN(TestTheoryTextFormat)
#include "tst_theorytextformat.moc"
