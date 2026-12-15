#include "popupBackHandler.h"

#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QTest>

namespace {
// A page that counts the Back releases reaching it — standing in for
// Main.qml, which navigates on release — under every kind of popup the app
// uses.
const char* kQml = R"(
import QtQuick
import QtQuick.Controls
ApplicationWindow {
    id: win
    width: 400; height: 600; visible: true
    property int pageBackReleases: 0
    property int rejectedCount: 0
    Item {
        anchors.fill: parent
        focus: true
        Keys.onReleased: (event) => { if (event.key === Qt.Key_Back) win.pageBackReleases++ }
    }
    Popup { objectName: "lower"; width: 300; height: 300; closePolicy: Popup.NoAutoClose }
    Popup { objectName: "upper"; width: 200; height: 200; closePolicy: Popup.NoAutoClose; focus: true }
    Dialog {
        objectName: "dialog"; width: 300; height: 200; focus: true
        closePolicy: Popup.NoAutoClose
        onRejected: win.rejectedCount++
        contentItem: TextField { objectName: "field"; focus: true }
    }
    Menu { objectName: "menu"; MenuItem { text: "Item" } }
    // Like AccountPopup / CloudBackupPopup / LanguagePickerPopup: NoAutoClose
    // (see why in AccountPopup.qml), no explicit focus, declared inside a
    // page, with a ConfirmDialog stacked on top.
    Item {
        Dialog {
            objectName: "account"; width: 300; height: 300; modal: true
            closePolicy: Popup.NoAutoClose
            onRejected: win.rejectedCount++
            Dialog {
                objectName: "confirm"; anchors.centerIn: Overlay.overlay; width: 200; modal: true
                closePolicy: Popup.NoAutoClose
            }
        }
        Popup {
            objectName: "picker"; width: 300; height: 300; modal: true
            closePolicy: Popup.NoAutoClose
        }
    }
}
)";
}

class TestPopupBack : public QObject {
    Q_OBJECT
    QQmlApplicationEngine* m_engine = nullptr;
    QQuickWindow* m_window = nullptr;
    PopupBackHandler* m_handler = nullptr;

    QObject* find(const char* name) { return m_window->findChild<QObject*>(QLatin1String(name)); }
    void open(QObject* popup) {
        QMetaObject::invokeMethod(popup, "open");
        QTRY_VERIFY(popup->property("opened").toBool());
    }
    void back() {
        QTest::keyPress(m_window, Qt::Key_Back);
        QTest::keyRelease(m_window, Qt::Key_Back);
    }
    int pageBackReleases() { return m_window->property("pageBackReleases").toInt(); }

private slots:
    void init() {
        m_engine = new QQmlApplicationEngine;
        m_engine->loadData(kQml);
        QCOMPARE(m_engine->rootObjects().size(), 1);
        m_window = qobject_cast<QQuickWindow*>(m_engine->rootObjects().first());
        QVERIFY(m_window);
        QVERIFY(QTest::qWaitForWindowExposed(m_window));
        m_handler = new PopupBackHandler(m_window);
        m_window->installEventFilter(m_handler);
    }
    void cleanup() {
        delete m_engine;
        m_engine = nullptr;
    }

    void noPopup_backReachesPage() {
        QCOMPARE(m_handler->topmostOpenPopup(), nullptr);
        back();
        QCOMPARE(pageBackReleases(), 1);
    }

    void stackedPopups_closeTopmostFirst() {
        QObject* lower = find("lower");
        QObject* upper = find("upper");
        open(lower);
        open(upper);
        QCOMPARE(m_handler->topmostOpenPopup(), upper);

        back();
        QTRY_VERIFY(!upper->property("visible").toBool());
        QVERIFY(lower->property("opened").toBool());

        back();
        QTRY_VERIFY(!lower->property("visible").toBool());
        // Neither press nor release leaked through to the page behind.
        QCOMPARE(pageBackReleases(), 0);

        back();
        QCOMPARE(pageBackReleases(), 1);
    }

    void dialogWithFocusedField_isRejected() {
        QObject* dialog = find("dialog");
        open(dialog);
        QTRY_VERIFY(find("field")->property("activeFocus").toBool());
        back();
        QTRY_VERIFY(!dialog->property("visible").toBool());
        QCOMPARE(m_window->property("rejectedCount").toInt(), 1);
        QCOMPARE(pageBackReleases(), 0);
    }

    void escapeClosesToo() {
        QObject* menu = find("menu");
        open(menu);
        QTest::keyClick(m_window, Qt::Key_Escape);
        QTRY_VERIFY(!menu->property("visible").toBool());
    }

    void defaultClosePolicyDialogs_closeOneAtATime() {
        QObject* account = find("account");
        QObject* confirm = find("confirm");
        open(account);
        open(confirm);
        back();
        QTRY_VERIFY(!confirm->property("visible").toBool());
        QVERIFY(account->property("opened").toBool());
        back();
        QTRY_VERIFY(!account->property("visible").toBool());
        QCOMPARE(m_window->property("rejectedCount").toInt(), 1);
        QCOMPARE(pageBackReleases(), 0);
    }

    // Android's edge-swipe back gesture: a touch at the screen edge (outside
    // the popups), then Back. Only the topmost popup may close.
    void edgeSwipeBack_closesOneLayer() {
        QObject* account = find("account");
        QObject* confirm = find("confirm");
        open(account);
        open(confirm);
        const QPoint edge(m_window->width() - 1, m_window->height() / 2);
        QTest::mousePress(m_window, Qt::LeftButton, {}, edge);
        QTest::mouseRelease(m_window, Qt::LeftButton, {}, edge);
        back();
        QTRY_VERIFY(!confirm->property("visible").toBool());
        QVERIFY(account->property("opened").toBool());
        QCOMPARE(pageBackReleases(), 0);
    }

    void unfocusedPopup_closes() {
        QObject* picker = find("picker");
        open(picker);
        back();
        QTRY_VERIFY(!picker->property("visible").toBool());
        QCOMPARE(pageBackReleases(), 0);
    }

    void otherKeysPassThrough() {
        QObject* upper = find("upper");
        open(upper);
        QTest::keyClick(m_window, Qt::Key_A);
        QVERIFY(upper->property("opened").toBool());
    }
};

QTEST_MAIN(TestPopupBack)
#include "tst_popupback.moc"
