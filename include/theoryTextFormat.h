#pragma once

#include <QString>

class QTextDocument;

// What-you-see editing for a rule set's theory text blocks
// (CreatingRuleSet.qml). A block is stored as the small Markdown-like markup
// TheoryFormat.js renders — **bold**, *italic*, lines starting with "- " as
// bullets — but edited in a rich-text TextArea that shows real bold/italic
// and "• " bullets instead of the marks. These convert between the two and
// apply the editor's Bold / Italic / List buttons to the document directly.
namespace TheoryTextFormat {

// Bullet lines are shown with this prefix while editing.
inline constexpr QStringView kBulletPrefix = u"• ";

// Replaces the document's content with `markup`, formatted. Parsing
// follows TheoryFormat.js's styledText(), so what the editor shows matches
// the preview and test.
void setMarkup(QTextDocument* doc, const QString& markup);

// The document as markup. Only bold, italic and the bullet prefix survive —
// fonts, colors or images pasted in from elsewhere are dropped.
QString toMarkup(const QTextDocument* doc);

// Toggle bold / italic on [start, end): off if every letter in it already
// has it, on otherwise. An empty range acts on the word around `start`, as
// in a word processor.
void toggleBold(QTextDocument* doc, int start, int end);
void toggleItalic(QTextDocument* doc, int start, int end);

// Turns every paragraph touched by [start, end] into a bullet, or back into
// a plain paragraph when they all already are.
void toggleBullets(QTextDocument* doc, int start, int end);

}
