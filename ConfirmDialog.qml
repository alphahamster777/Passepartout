import QtQuick
import QtQuick.Controls

// "Are you sure?" dialog with Cancel and a colored confirm button. Used by
// CloudBackupPopup and AccountPopup; connect to accepted().
Dialog {
    id: confirm
    property alias message: messageLabel.text
    property string confirmText: ""
    property color confirmColor: "#e74c3c"
    anchors.centerIn: Overlay.overlay
    width: 300
    modal: true
    // No close on a tap outside, as for AiGeneratorPopup.qml: Android's
    // edge-swipe back gesture starts with a touch outside the popup, which
    // closed it and then let the gesture's Back close the popup beneath too.
    // Back/Escape is handled app-wide by PopupBackHandler (popupBackHandler.h).
    closePolicy: Popup.NoAutoClose
    focus: true

    Label {
        id: messageLabel
        width: confirm.availableWidth
        wrapMode: Text.WordWrap
        color: "#2c3e50"
    }

    footer: Column {
        Rectangle { width: parent.width; height: 1; color: "#ececec" }
        Row {
            width: parent.width
            ItemDelegate {
                width: parent.width / 2
                height: 52
                background: Rectangle { color: parent.pressed ? "#f0f4f8" : "transparent"; radius: 12 }
                contentItem: Text {
                    text: qsTr("Cancel")
                    color: "#7f8c8d"
                    font.pixelSize: 15; font.bold: true
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
                onClicked: confirm.reject()
            }
            ItemDelegate {
                id: confirmButton
                width: parent.width / 2
                height: 52
                background: Rectangle {
                    radius: 12
                    color: confirmButton.pressed ? Qt.darker(confirm.confirmColor, 1.15) : confirm.confirmColor
                }
                contentItem: Text {
                    text: confirm.confirmText
                    color: "white"
                    font.pixelSize: 15; font.bold: true
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    elide: Text.ElideRight
                }
                onClicked: confirm.accept()
            }
        }
    }
}
