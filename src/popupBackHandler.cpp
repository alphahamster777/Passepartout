#include "popupBackHandler.h"

#include <QGuiApplication>
#include <QInputMethod>
#include <QKeyEvent>
#include <QMetaObject>
#include <QQuickItem>
#include <QQuickWindow>

#include <algorithm>

namespace {
bool isBackKey(const QKeyEvent* event) {
    return event->key() == Qt::Key_Back || event->key() == Qt::Key_Escape;
}

// The window's QQuickOverlay (QML's Overlay.overlay) — a direct child of the
// root item that every open popup's item is reparented into. Matched by
// class name since QQuickOverlay is private API.
QQuickItem* overlayOf(QQuickWindow* window) {
    const auto children = window->contentItem()->childItems();
    for (QQuickItem* child : children) {
        if (child->inherits("QQuickOverlay"))
            return child;
    }
    return nullptr;
}
}

void PopupBackHandler::install(QQuickWindow* window) {
    window->installEventFilter(new PopupBackHandler(window));
}

PopupBackHandler::PopupBackHandler(QQuickWindow* window)
    : QObject(window)
    , m_window(window)
{}

QObject* PopupBackHandler::topmostOpenPopup() const {
    QQuickItem* overlay = overlayOf(m_window);
    if (!overlay)
        return nullptr;

    // childItems() is in insertion order and a popup's item is reparented
    // into the overlay each time it opens, so among equal z the last one is
    // the most recently opened — the one drawn on top.
    QList<QQuickItem*> items = overlay->childItems();
    std::stable_sort(items.begin(), items.end(),
                     [](QQuickItem* a, QQuickItem* b) { return a->z() < b->z(); });
    for (auto it = items.crbegin(); it != items.crend(); ++it) {
        QQuickItem* item = *it;
        if (!item->isVisible() || !item->inherits("QQuickPopupItem"))
            continue;
        QObject* popup = item->parent();
        if (popup && popup->inherits("QQuickPopup") && popup->property("opened").toBool())
            return popup;
    }
    return nullptr;
}

bool PopupBackHandler::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() != QEvent::KeyPress && event->type() != QEvent::KeyRelease)
        return QObject::eventFilter(watched, event);
    auto* keyEvent = static_cast<QKeyEvent*>(event);
    if (!isBackKey(keyEvent))
        return QObject::eventFilter(watched, event);

    if (event->type() == QEvent::KeyPress) {
        if (keyEvent->isAutoRepeat())
            return m_pressSwallowed;
        m_pressSwallowed = topmostOpenPopup() != nullptr;
        return m_pressSwallowed;
    }

    if (keyEvent->isAutoRepeat() || !m_pressSwallowed)
        return QObject::eventFilter(watched, event);
    m_pressSwallowed = false;

    QInputMethod* inputMethod = QGuiApplication::inputMethod();
    if (inputMethod->isVisible()) {
        inputMethod->hide();
        return true;
    }
    if (QObject* popup = topmostOpenPopup()) {
        const char* method = popup->inherits("QQuickDialog") ? "reject" : "close";
        QMetaObject::invokeMethod(popup, method);
    }
    return true;
}
