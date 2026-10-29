import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "TheoryFormat.js" as TheoryFormat

// CreatingRuleSet.qml's editor for a theory "table" block — a grid of cell
// fields shaped like the rendered table (TheoryTableView.qml), a Bold /
// Italic / • List bar for the cell being edited (cells show formatting, not
// marks, like the text blocks — see theoryTextFormat.h), plus Rows/Columns
// − + buttons that remove the last or add one more. Emits tableEdited()
// with the new JSON value; the owner writes it back into its block model.
//
// The grid's Repeaters are driven by plain row/column counts rather than
// the parsed array, and a cell is only committed on editingFinished — so
// committing one cell (which round-trips through the model and re-parses
// `value`) doesn't rebuild the grid and steal focus from the cell the
// creator just tapped into.
ColumnLayout {
    id: editor

    property string value: ""
    signal tableEdited(string value)

    readonly property var rows: TheoryFormat.parseTable(value)
    readonly property int rowCount: rows.length
    readonly property int columnCount: rows[0].length

    function copyRows() {
        return editor.rows.map(function(row) { return row.slice() })
    }

    // The cell the format bar acts on — the last one tapped into.
    property var activeCell: null

    spacing: 6

    TheoryFormatBar {
        id: cellFormatBar
        Layout.fillWidth: true
        target: editor.activeCell
    }

    Rectangle {
        Layout.fillWidth: true
        implicitHeight: grid.implicitHeight + 2
        radius: 4
        color: "#dfe3e6"

        Column {
            id: grid
            x: 1; y: 1
            width: parent.width - 2
            spacing: 1

            Repeater {
                model: editor.rowCount
                delegate: RowLayout {
                    id: rowDelegate
                    required property int index
                    readonly property int row: index
                    width: grid.width
                    spacing: 1

                    Repeater {
                        model: editor.columnCount
                        delegate: TextArea {
                            id: cellField
                            required property int index
                            Layout.fillWidth: true
                            Layout.preferredWidth: 1
                            Layout.fillHeight: true
                            textFormat: TextEdit.RichText
                            wrapMode: TextArea.Wrap
                            // See CreatingRuleSet.qml's blockTextArea.
                            selectByMouse: Qt.platform.os !== "android" && Qt.platform.os !== "ios"
                            font.pixelSize: 13
                            font.bold: rowDelegate.row === 0
                            color: rowDelegate.row === 0 ? "white" : "#2c3e50"
                            leftPadding: 6; rightPadding: 6; topPadding: 6; bottomPadding: 6
                            background: Rectangle {
                                color: rowDelegate.row === 0 ? "#e2481f" : "white"
                                border.width: cellField.activeFocus ? 2 : 0
                                border.color: "#9b59b6"
                            }

                            // Same load/save cycle as CreatingRuleSet.qml's
                            // text blocks.
                            readonly property string storedValue: editor.rows[rowDelegate.row][index]
                            function loadCell() {
                                if (storedValue !== cellFormatter.markup())
                                    cellFormatter.setMarkup(storedValue)
                            }
                            function saveCell() {
                                var markup = cellFormatter.markup()
                                if (markup !== editor.rows[rowDelegate.row][index]) {
                                    var updated = editor.copyRows()
                                    updated[rowDelegate.row][index] = markup
                                    editor.tableEdited(JSON.stringify(updated))
                                }
                                return markup
                            }
                            function applyFormat(action) {
                                if (action === "bold")
                                    cellFormatter.toggleBold(selectionStart, selectionEnd)
                                else if (action === "italic")
                                    cellFormatter.toggleItalic(selectionStart, selectionEnd)
                                else
                                    cellFormatter.toggleBullets(selectionStart, selectionEnd)
                                saveCell()
                            }
                            onStoredValueChanged: loadCell()
                            Component.onCompleted: loadCell()
                            onActiveFocusChanged: if (activeFocus) editor.activeCell = cellField
                            // Re-load so anything pasted in shows as saved.
                            onEditingFinished: cellFormatter.setMarkup(saveCell())

                            WordSelectHandler {}

                            TheoryTextFormatter {
                                id: cellFormatter
                                document: cellField.textDocument
                            }
                        }
                    }
                }
            }
        }
    }

    WordLetterPicker {
        Layout.fillWidth: true
        formatBar: cellFormatBar
    }

    // "Rows  − +        Columns  − +" — removing takes the last row/column.
    RowLayout {
        Layout.fillWidth: true
        spacing: 2

        Label { text: qsTr("Rows"); font.pixelSize: 12; color: "#2c3e50" }
        TableSizeButton {
            text: "−"
            enabled: editor.rowCount > 1
            onClicked: {
                var updated = editor.copyRows()
                updated.pop()
                editor.tableEdited(JSON.stringify(updated))
            }
        }
        TableSizeButton {
            text: "+"
            onClicked: {
                var updated = editor.copyRows()
                updated.push(new Array(editor.columnCount).fill(""))
                editor.tableEdited(JSON.stringify(updated))
            }
        }

        Item { Layout.fillWidth: true }

        Label { text: qsTr("Columns"); font.pixelSize: 12; color: "#2c3e50" }
        TableSizeButton {
            text: "−"
            enabled: editor.columnCount > 1
            onClicked: {
                var updated = editor.copyRows()
                updated.forEach(function(row) { row.pop() })
                editor.tableEdited(JSON.stringify(updated))
            }
        }
        TableSizeButton {
            text: "+"
            onClicked: {
                var updated = editor.copyRows()
                updated.forEach(function(row) { row.push("") })
                editor.tableEdited(JSON.stringify(updated))
            }
        }
    }

    component TableSizeButton: ToolButton {
        id: sizeButton
        implicitWidth: 36; implicitHeight: 36
        contentItem: Text {
            text: sizeButton.text
            font.pixelSize: 20
            font.bold: true
            color: sizeButton.enabled ? "#9b59b6" : "#c7cdd2"
            horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
        }
    }
}
