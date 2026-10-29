import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// The letters of the word around the cursor, for selecting part of it — see
// TheoryFormatBar.qml, which tracks the word. Placed below the field it
// belongs to: appearing above it shifted the field under the finger that
// had just touched it, and lifting the finger then moved the selection.
ColumnLayout {
    id: picker

    // The TheoryFormatBar of the same field.
    property var formatBar: null

    visible: picker.formatBar !== null && picker.formatBar.active && picker.formatBar.word !== ""
    spacing: 2

    Label {
        text: qsTr("Tap two letters to select part of the word:")
        font.pixelSize: 11
        color: "#7f8c8d"
    }
    Flow {
        Layout.fillWidth: true
        spacing: 3
        Repeater {
            model: picker.formatBar ? picker.formatBar.word.length : 0
            delegate: ToolButton {
                id: letterButton
                required property int index
                readonly property int position: picker.formatBar.wordStart + index
                readonly property bool selected: picker.formatBar.target !== null
                    && position >= picker.formatBar.target.selectionStart && position < picker.formatBar.target.selectionEnd
                implicitWidth: 30; implicitHeight: 34
                padding: 0
                focusPolicy: Qt.NoFocus
                background: Rectangle {
                    radius: 6
                    color: letterButton.selected ? "#9b59b6" : "#f3eaf7"
                    border.width: picker.formatBar.anchorLetter === letterButton.index ? 2 : 0
                    border.color: "#6c3483"
                }
                contentItem: Text {
                    text: picker.formatBar.word.charAt(letterButton.index)
                    font.pixelSize: 16
                    color: letterButton.selected ? "white" : "#2c3e50"
                    horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
                }
                onClicked: picker.formatBar.tapLetter(letterButton.index)
            }
        }
    }
}
