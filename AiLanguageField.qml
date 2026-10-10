import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import LanguageHelper

// A captioned, tappable language box for the AI generator popups (word/hint
// language, topic/explanation language). Shows `languageId`'s native name;
// the caller opens its LanguagePickerPopup from clicked().
ColumnLayout {
    id: field
    property alias caption: captionLabel.text
    property int languageId: -1
    signal clicked()

    Layout.fillWidth: true
    spacing: 4

    Label { id: captionLabel; font.pixelSize: 11; color: "#7f8c8d" }
    Rectangle {
        Layout.fillWidth: true
        implicitHeight: 34
        radius: 8
        color: "#faf6fc"
        border.color: "#e7d5ef"; border.width: 1
        Label {
            anchors { fill: parent; leftMargin: 10; rightMargin: 8 }
            text: LanguageHelper.displayName(field.languageId)
            font.pixelSize: 13; color: "#2c3e50"
            elide: Text.ElideRight
            verticalAlignment: Text.AlignVCenter
        }
        MouseArea {
            anchors.fill: parent
            enabled: field.enabled
            onClicked: field.clicked()
        }
    }
}
