#pragma once

#include <QObject>

class QQuickItem;
class QQuickWindow;

// Makes the Android Back key (and Escape on desktop) behave the same for
// every Popup, Dialog, Menu and ComboBox dropdown in the app, while one is
// open:
//  - with the on-screen keyboard up, it only hides the keyboard;
//  - otherwise it closes the topmost open popup (reject() for a Dialog, so
//    its onRejected runs the same as its Cancel button).
// Qt's own Popup.CloseOnEscape ignores Qt::Key_Back entirely, and Keys
// handlers can't be attached to a Popup (it isn't an Item), so doing this
// per popup in QML meant every one of them needed its own focus juggling.
//
// Installed on the window as an event filter, so it sees the key before any
// item does. It consumes both the press and the release: Main.qml navigates
// back on the *release*, so closing a popup on the press and letting the
// release through would also pop the page underneath it. With no popup
// open, Back reaches Main.qml untouched.
class PopupBackHandler : public QObject {
    Q_OBJECT
public:
    static void install(QQuickWindow* window);

    explicit PopupBackHandler(QQuickWindow* window);

    // The open popup Back would act on: the last-stacked visible one in the
    // window's overlay. nullptr if none is open.
    QObject* topmostOpenPopup() const;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    QQuickWindow* m_window;
    // Set when a Back/Escape press was swallowed because a popup was open,
    // so its release gets swallowed (and acted on) too.
    bool m_pressSwallowed = false;
};
