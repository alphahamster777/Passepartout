#include "theoryTextFormatter.h"

#include "theoryTextFormat.h"

#include <QTextDocument>

void TheoryTextFormatter::setDocument(QQuickTextDocument* document) {
    if (m_document == document)
        return;
    m_document = document;
    emit documentChanged();
}

void TheoryTextFormatter::setMarkup(const QString& markup) {
    if (m_document)
        TheoryTextFormat::setMarkup(m_document->textDocument(), markup);
}

QString TheoryTextFormatter::markup() const {
    return m_document ? TheoryTextFormat::toMarkup(m_document->textDocument()) : QString();
}

void TheoryTextFormatter::toggleBold(int start, int end) {
    if (m_document)
        TheoryTextFormat::toggleBold(m_document->textDocument(), start, end);
}

void TheoryTextFormatter::toggleItalic(int start, int end) {
    if (m_document)
        TheoryTextFormat::toggleItalic(m_document->textDocument(), start, end);
}

void TheoryTextFormatter::toggleBullets(int start, int end) {
    if (m_document)
        TheoryTextFormat::toggleBullets(m_document->textDocument(), start, end);
}
