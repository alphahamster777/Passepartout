import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import FirebaseAiHelper

// The signed-in account: log out, or delete the account with everything
// stored for it on the server (FirebaseAiHelper.deleteAccount). Opened from
// the account button on the left of SetDirMenu's header. Either way the
// sign-in screen comes back, and the sets on this device stay.
Dialog {
    id: popup
    title: qsTr("Account")
    anchors.centerIn: parent
    width: Math.min(parent.width - 32, 340)
    modal: true
    // No close on a tap outside, as for AiGeneratorPopup.qml: Android's
    // edge-swipe back gesture starts with a touch outside the popup, which
    // closed it and then let the gesture's Back close the popup beneath too.
    // Back/Escape is handled app-wide by PopupBackHandler (popupBackHandler.h).
    closePolicy: Popup.NoAutoClose
    focus: true

    property string errorMessage: ""

    // aboutToShow rather than opened: it runs inside open(), so the error
    // set right after reopening below isn't wiped once the transition ends.
    onAboutToShow: errorMessage = ""

    Connections {
        target: FirebaseAiHelper
        function onAccountDeleted() { popup.close() }
        // Back still closes this while the deletion runs (PopupBackHandler
        // ignores closePolicy), so bring it back to show why it failed.
        function onAccountDeletionFailed(error) {
            if (!popup.opened)
                popup.open()
            popup.errorMessage = error
        }
    }

    ColumnLayout {
        width: parent.width
        spacing: 12

        Label {
            Layout.fillWidth: true
            text: qsTr("Signed in as")
            color: "#7f8c8d"
            font.pixelSize: 12
        }
        Label {
            Layout.fillWidth: true
            Layout.topMargin: -8
            text: FirebaseAiHelper.email
            color: "#2c3e50"
            font.pixelSize: 15; font.bold: true
            wrapMode: Text.WrapAnywhere
        }

        RowLayout {
            Layout.fillWidth: true
            visible: FirebaseAiHelper.deletingAccount || popup.errorMessage !== ""
            spacing: 8
            BusyIndicator {
                visible: FirebaseAiHelper.deletingAccount
                running: FirebaseAiHelper.deletingAccount
                implicitWidth: 20; implicitHeight: 20
            }
            Label {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                font.pixelSize: 13
                color: FirebaseAiHelper.deletingAccount ? "#2c3e50" : "#e74c3c"
                text: FirebaseAiHelper.deletingAccount ? qsTr("Deleting your account…")
                                                       : "⚠ " + popup.errorMessage
            }
        }

        PopupButton {
            text: qsTr("Log out")
            outlined: true; textColor: "#2980b9"
            enabled: !FirebaseAiHelper.deletingAccount
            onClicked: logoutConfirm.open()
        }
        PopupButton {
            text: qsTr("Delete account")
            outlined: true; textColor: "#e74c3c"
            enabled: !FirebaseAiHelper.deletingAccount
            onClicked: deleteConfirm.open()
        }
    }

    footer: Column {
        Rectangle { width: parent.width; height: 1; color: "#ececec" }
        ItemDelegate {
            width: parent.width
            height: 52
            enabled: !FirebaseAiHelper.deletingAccount
            background: Rectangle { color: parent.pressed ? "#f0f4f8" : "transparent"; radius: 12 }
            contentItem: Text {
                text: qsTr("Close")
                color: parent.enabled ? "#2980b9" : "#95a5a6"
                font.pixelSize: 15; font.bold: true
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
            }
            onClicked: popup.close()
        }
    }

    ConfirmDialog {
        id: logoutConfirm
        title: qsTr("Log out?")
        message: qsTr("You'll need to sign in again to use the app. The sets on this device stay here.")
        confirmText: qsTr("Log out")
        confirmColor: "#3498db"
        onAccepted: {
            popup.close()
            FirebaseAiHelper.signOut()
        }
    }

    ConfirmDialog {
        id: deleteConfirm
        title: qsTr("Delete account?")
        message: qsTr("Your account, your cloud backup and the reports you sent are deleted from our servers " +
                      "for good. This can't be undone.\n\nThe sets on this device stay here.")
        confirmText: qsTr("Delete")
        onAccepted: {
            popup.errorMessage = ""
            FirebaseAiHelper.deleteAccount()
        }
    }
}
