#pragma once

#include <QObject>
#include <QPointer>
#include <QQuickTextDocument>
#include <QtQml/qqml.h>

// QML front end for TheoryTextFormat (theoryTextFormat.h) — attach one to a
// rich-text TextArea via its textDocument:
//
//   TheoryTextFormatter { id: formatter; document: area.textDocument }
//
// and load/save the block with setMarkup()/markup().
class TheoryTextFormatter : public QObject {
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(QQuickTextDocument* document READ document WRITE setDocument NOTIFY documentChanged)

public:
    using QObject::QObject;

    QQuickTextDocument* document() const { return m_document; }
    void setDocument(QQuickTextDocument* document);

    Q_INVOKABLE void setMarkup(const QString& markup);
    Q_INVOKABLE QString markup() const;
    Q_INVOKABLE void toggleBold(int start, int end);
    Q_INVOKABLE void toggleItalic(int start, int end);
    Q_INVOKABLE void toggleBullets(int start, int end);

signals:
    void documentChanged();

private:
    QPointer<QQuickTextDocument> m_document;
};
