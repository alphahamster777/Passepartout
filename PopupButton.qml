import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Full-width rounded button for the actions in CloudBackupPopup and
// AccountPopup.
ItemDelegate {
    id: button
    property color fill: "#3498db"
    property color textColor: "white"
    // White with a border instead of a filled button.
    property bool outlined: false
    Layout.fillWidth: true
    Layout.preferredHeight: 44
    background: Rectangle {
        radius: 10
        color: button.outlined ? (button.pressed ? "#f0f4f8" : "transparent")
             : !button.enabled ? "#dfe4ea" : button.pressed ? Qt.darker(button.fill, 1.15) : button.fill
        border.color: button.outlined ? "#dce1e7" : "transparent"
    }
    contentItem: Text {
        text: button.text
        color: button.enabled ? button.textColor : "#95a5a6"
        font.pixelSize: 14; font.bold: true
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        wrapMode: Text.WordWrap
    }
}
