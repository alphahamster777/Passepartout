import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import CloudBackup

// Cloud backup status and actions (see cloudBackup.h). Opened from the ☁
// button in SetDirMenu's header. Backing up and restoring both happen by
// themselves; this only shows how it's going, plus the on/off switch,
// a retry after a failure, and deleting the backup.
Dialog {
    id: popup
    title: qsTr("Cloud backup")
    anchors.centerIn: parent
    width: Math.min(parent.width - 32, 340)
    modal: true

    function mb(bytes) {
        return (bytes / (1024 * 1024)).toFixed(1)
    }

    function formatDate(iso) {
        if (iso === "") return ""
        return new Date(iso).toLocaleString(Qt.locale(), Locale.ShortFormat)
    }

    onOpened: CloudBackup.refreshStatus()

    component ActionButton: ItemDelegate {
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

    ColumnLayout {
        width: parent.width
        spacing: 12

        Label {
            Layout.fillWidth: true
            text: qsTr("Your sets, photos and recordings are saved to the cloud under your Google account. " +
                       "After reinstalling the app or on a new phone, they're added back automatically when you sign in.")
            color: "#7f8c8d"
            font.pixelSize: 12
            wrapMode: Text.WordWrap
        }

        Switch {
            id: enabledSwitch
            Layout.fillWidth: true
            text: qsTr("Automatic backup")
            checked: CloudBackup.enabled
            enabled: !CloudBackup.busy
            onToggled: CloudBackup.enabled = checked
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            BusyIndicator {
                visible: CloudBackup.busy
                running: CloudBackup.busy
                implicitWidth: 20; implicitHeight: 20
            }
            Label {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                font.pixelSize: 13
                color: CloudBackup.errorMessage !== "" && !CloudBackup.busy ? "#e74c3c" : "#2c3e50"
                text: {
                    if (CloudBackup.restoring)
                        return CloudBackup.progressTotal > 0
                            ? qsTr("Restoring your sets… %1 of %2 files").arg(CloudBackup.progressDone).arg(CloudBackup.progressTotal)
                            : qsTr("Restoring your sets…")
                    if (CloudBackup.busy && CloudBackup.linked)
                        return qsTr("Backing up…")
                    if (CloudBackup.busy)
                        return qsTr("Checking…")
                    if (CloudBackup.errorMessage !== "")
                        return "⚠ " + CloudBackup.errorMessage
                    if (!CloudBackup.enabled)
                        return qsTr("Automatic backup is off.")
                    if (CloudBackup.linked && CloudBackup.lastBackupAt !== "")
                        return qsTr("Last backup: %1").arg(popup.formatDate(CloudBackup.lastBackupAt))
                    if (CloudBackup.linked)
                        return qsTr("Backed up.")
                    return ""
                }
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            visible: CloudBackup.statusKnown
            spacing: 4
            // Over the limit, it shows what the sets on this device need
            // (more than what's stored), full and red.
            readonly property bool over: CloudBackup.neededBytes > CloudBackup.limitBytes
            readonly property double shown: over ? CloudBackup.neededBytes : CloudBackup.usedBytes
            ProgressBar {
                id: usageBar
                Layout.fillWidth: true
                from: 0
                to: CloudBackup.limitBytes
                value: Math.min(parent.shown, CloudBackup.limitBytes)
                contentItem: Item {
                    implicitHeight: 6
                    Rectangle {
                        width: usageBar.visualPosition * parent.width
                        height: parent.height
                        radius: 3
                        color: usageBar.parent.over ? "#e74c3c" : "#3498db"
                    }
                }
                background: Rectangle {
                    implicitHeight: 6
                    radius: 3
                    color: "#ececec"
                }
            }
            Label {
                text: qsTr("%1 MB of %2 MB used").arg(popup.mb(parent.shown)).arg(popup.mb(CloudBackup.limitBytes))
                color: parent.over ? "#e74c3c" : "#7f8c8d"
                font.pixelSize: 11
                font.bold: parent.over
            }
        }

        ActionButton {
            text: qsTr("Retry")
            visible: CloudBackup.errorMessage !== "" && CloudBackup.enabled
            enabled: !CloudBackup.busy
            onClicked: CloudBackup.retry()
        }
        ActionButton {
            text: qsTr("Delete cloud backup")
            outlined: true; textColor: "#e74c3c"
            enabled: !CloudBackup.busy && CloudBackup.backupExists
            onClicked: deleteConfirm.open()
        }
    }

    footer: Column {
        Rectangle { width: parent.width; height: 1; color: "#ececec" }
        ItemDelegate {
            width: parent.width
            height: 52
            background: Rectangle { color: parent.pressed ? "#f0f4f8" : "transparent"; radius: 12 }
            contentItem: Text {
                text: qsTr("Close")
                color: "#2980b9"
                font.pixelSize: 15; font.bold: true
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
            }
            onClicked: popup.close()
        }
    }

    // ── Confirmations ──────────────────────────────────────────────────────
    component ConfirmDialog: Dialog {
        id: confirm
        property alias message: messageLabel.text
        property string confirmText: ""
        property color confirmColor: "#e74c3c"
        anchors.centerIn: Overlay.overlay
        width: 300
        modal: true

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

    ConfirmDialog {
        id: deleteConfirm
        title: qsTr("Delete cloud backup?")
        message: qsTr("Your backup will be deleted from the cloud. The sets on this device stay as they are. " +
                      "Automatic backup is turned off.")
        confirmText: qsTr("Delete")
        onAccepted: CloudBackup.deleteBackup()
    }
}
