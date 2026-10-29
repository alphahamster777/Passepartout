#include "theoryTextFormat.h"

#include <QFont>
#include <QRegularExpression>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>

#include <functional>

namespace TheoryTextFormat {

namespace {

// Stand-ins for TheoryFormat.js's <b></b> / <i></i> while parsing a line.
constexpr QChar kBoldOn(0x01), kBoldOff(0x02), kItalicOn(0x03), kItalicOff(0x04);

// QTextDocument's soft line break (Shift+Enter) — saved as a newline.
constexpr QChar kLineSeparator(0x2028);

bool isBold(const QTextCharFormat& f) { return f.fontWeight() > QFont::Medium; }

// Unstyled text leaves the weight unset rather than Normal, so it takes the
// editor's own font — a table's header cells are bold throughout.
QTextCharFormat styleFormat(bool bold, bool italic) {
    QTextCharFormat f;
    if (bold)
        f.setFontWeight(QFont::Bold);
    f.setFontItalic(italic);
    return f;
}

// Same patterns and order as TheoryFormat.js's inlineStyles(): a marker
// only counts when it hugs its text, and italic is matched after bold has
// been taken out, so "***both***" is bold and italic.
void insertInline(QTextCursor& cursor, const QString& line) {
    static const QRegularExpression boldRe(QStringLiteral(R"(\*\*(\S(?:.*?\S)?)\*\*)"));
    static const QRegularExpression italicRe(QStringLiteral(R"(\*(\S(?:.*?\S)?)\*)"));
    QString marked = line;
    marked.replace(boldRe, QString(kBoldOn) + QStringLiteral("\\1") + kBoldOff);
    marked.replace(italicRe, QString(kItalicOn) + QStringLiteral("\\1") + kItalicOff);

    bool bold = false, italic = false;
    QString run;
    auto flush = [&] {
        if (!run.isEmpty())
            cursor.insertText(run, styleFormat(bold, italic));
        run.clear();
    };
    for (const QChar c : std::as_const(marked)) {
        if (c == kBoldOn || c == kBoldOff || c == kItalicOn || c == kItalicOff) {
            flush();
            if (c == kBoldOn || c == kBoldOff) bold = (c == kBoldOn);
            else italic = (c == kItalicOn);
        } else {
            run += c;
        }
    }
    flush();
}

struct Run {
    QString text;
    bool bold;
    bool italic;
};

// One line's runs as markup. Bold and italic are marked as separate spans,
// nested where they meet ("**bold *both* bold**"), so a line that mixes them
// reads back the same through insertInline(). Whitespace at a span's edges
// goes outside its markers ("** word**" wouldn't parse as bold).
QString lineMarkup(const QList<Run>& runs) {
    QString text;
    QList<bool> bold, italic;
    for (const Run& r : runs) {
        text += r.text;
        for (qsizetype i = 0; i < r.text.size(); ++i) {
            bold << r.bold;
            italic << r.italic;
        }
    }
    const qsizetype n = text.size();
    // opens[i] / closes[i]: markers placed before / after character i.
    QList<QString> opens(n), closes(n);
    auto markSpans = [&](const QList<bool>& styled, const QString& marker, bool outer) {
        for (qsizetype i = 0; i < n;) {
            if (!styled[i]) { ++i; continue; }
            qsizetype end = i;
            while (end < n && styled[end]) ++end;
            qsizetype first = i, last = end;
            while (first < last && text.at(first).isSpace()) ++first;
            while (last > first && text.at(last - 1).isSpace()) --last;
            if (first < last) {
                // Bold is the outer marker where both open or close together.
                opens[first] = outer ? marker + opens[first] : opens[first] + marker;
                closes[last - 1] = outer ? closes[last - 1] + marker : marker + closes[last - 1];
            }
            i = end;
        }
    };
    markSpans(bold, QStringLiteral("**"), true);
    markSpans(italic, QStringLiteral("*"), false);
    QString out;
    for (qsizetype i = 0; i < n; ++i)
        out += opens[i] + text.at(i) + closes[i];
    return out;
}

QString finishLine(QList<Run>& runs) {
    QString plain;
    for (const Run& r : std::as_const(runs)) plain += r.text;
    // The bullet prefix itself is never formatted in the markup.
    if (plain.startsWith(kBulletPrefix)) {
        qsizetype drop = kBulletPrefix.size();
        while (drop > 0 && !runs.isEmpty()) {
            Run& r = runs.first();
            const qsizetype n = qMin(drop, r.text.size());
            r.text.remove(0, n);
            drop -= n;
            if (r.text.isEmpty()) runs.removeFirst();
        }
        const QString rest = lineMarkup(runs);
        runs.clear();
        return QStringLiteral("- ") + rest;
    }
    const QString line = lineMarkup(runs);
    runs.clear();
    return line;
}

// Selects [start, end) — or, for an empty range, the word around start.
QTextCursor rangeCursor(QTextDocument* doc, int start, int end) {
    QTextCursor c(doc);
    start = qBound(0, start, doc->characterCount() - 1);
    end = qBound(0, end, doc->characterCount() - 1);
    if (start == end) {
        c.setPosition(start);
        c.select(QTextCursor::WordUnderCursor);
    } else {
        c.setPosition(qMin(start, end));
        c.setPosition(qMax(start, end), QTextCursor::KeepAnchor);
    }
    return c;
}

// True if every non-space character in the cursor's selection matches.
bool allMatch(QTextDocument* doc, const QTextCursor& range, const std::function<bool(const QTextCharFormat&)>& has) {
    bool any = false;
    for (int p = range.selectionStart(); p < range.selectionEnd(); ++p) {
        if (doc->characterAt(p).isSpace() || doc->characterAt(p) == QChar::ParagraphSeparator)
            continue;
        QTextCursor at(doc);
        at.setPosition(p + 1); // charFormat() is the format of the character before
        if (!has(at.charFormat()))
            return false;
        any = true;
    }
    return any;
}

void toggleStyle(QTextDocument* doc, int start, int end, bool bold) {
    QTextCursor c = rangeCursor(doc, start, end);
    if (!c.hasSelection())
        return;
    const bool on = !allMatch(doc, c, [bold](const QTextCharFormat& f) {
        return bold ? isBold(f) : f.fontItalic();
    });
    QTextCharFormat f;
    if (bold) f.setFontWeight(on ? QFont::Bold : QFont::Normal);
    else f.setFontItalic(on);
    c.mergeCharFormat(f);
}

}

void setMarkup(QTextDocument* doc, const QString& markup) {
    static const QRegularExpression bulletRe(QStringLiteral(R"(^\s*[-•]\s+(.*)$)"));
    QTextCursor c(doc);
    c.beginEditBlock();
    c.select(QTextCursor::Document);
    c.removeSelectedText();
    c.setBlockFormat(QTextBlockFormat());
    c.setCharFormat(styleFormat(false, false));
    const QStringList lines = markup.split(QLatin1Char('\n'));
    for (qsizetype i = 0; i < lines.size(); ++i) {
        if (i > 0)
            c.insertBlock(QTextBlockFormat(), styleFormat(false, false));
        const auto bullet = bulletRe.match(lines.at(i));
        if (bullet.hasMatch()) {
            c.insertText(kBulletPrefix.toString(), styleFormat(false, false));
            insertInline(c, bullet.captured(1));
        } else {
            insertInline(c, lines.at(i));
        }
    }
    c.endEditBlock();
}

QString toMarkup(const QTextDocument* doc) {
    QStringList lines;
    QList<Run> runs;
    for (QTextBlock block = doc->begin(); block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            const QTextCharFormat f = fragment.charFormat();
            const bool bold = isBold(f), italic = f.fontItalic();
            // A soft line break ends a line just like a new paragraph.
            const QStringList parts = fragment.text().remove(QChar::ObjectReplacementCharacter).split(kLineSeparator);
            for (qsizetype i = 0; i < parts.size(); ++i) {
                if (i > 0)
                    lines << finishLine(runs);
                if (parts.at(i).isEmpty())
                    continue;
                if (!runs.isEmpty() && runs.last().bold == bold && runs.last().italic == italic)
                    runs.last().text += parts.at(i);
                else
                    runs.append({parts.at(i), bold, italic});
            }
        }
        lines << finishLine(runs);
    }
    // A document always has at least one (possibly empty) block.
    return lines.join(QLatin1Char('\n'));
}

void toggleBold(QTextDocument* doc, int start, int end) { toggleStyle(doc, start, end, true); }
void toggleItalic(QTextDocument* doc, int start, int end) { toggleStyle(doc, start, end, false); }

void toggleBullets(QTextDocument* doc, int start, int end) {
    const QTextBlock first = doc->findBlock(qMin(start, end));
    const QTextBlock last = doc->findBlock(qMax(start, end));
    if (!first.isValid())
        return;
    QList<QTextBlock> blocks;
    for (QTextBlock b = first; b.isValid(); b = b.next()) {
        blocks << b;
        if (b == last) break;
    }
    const bool allBullets = std::all_of(blocks.cbegin(), blocks.cend(), [](const QTextBlock& b) {
        return b.text().startsWith(kBulletPrefix);
    });
    QTextCursor c(doc);
    c.beginEditBlock();
    for (const QTextBlock& b : std::as_const(blocks)) {
        c.setPosition(b.position());
        if (allBullets) {
            c.setPosition(b.position() + int(kBulletPrefix.size()), QTextCursor::KeepAnchor);
            c.removeSelectedText();
        } else if (!b.text().startsWith(kBulletPrefix)) {
            c.insertText(kBulletPrefix.toString(), styleFormat(false, false));
        }
    }
    c.endEditBlock();
}

}
