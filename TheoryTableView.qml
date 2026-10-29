import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "TheoryFormat.js" as TheoryFormat

// A theory "table" block, laid out like a textbook grammar table: the
// first row is a header on an orange-to-red band, the rest are white cells
// with thin borders, all columns equally wide. Cells take the same formatting
// as text blocks. The borders are this Rectangle's own color showing
// through the 1px spacing between cells.
Rectangle {
    id: table

    property string value: ""
    property int textPixelSize: 14

    readonly property var rows: TheoryFormat.parseTable(value)

    implicitHeight: rowsColumn.implicitHeight + 2
    color: "#dfe3e6"

    Column {
        id: rowsColumn
        x: 1; y: 1
        width: table.width - 2
        spacing: 1

        Repeater {
            model: table.rows
            delegate: Rectangle {
                id: rowDelegate
                required property var modelData
                required property int index
                readonly property bool isHeader: index === 0
                width: rowsColumn.width
                height: cellsRow.implicitHeight
                color: table.color

                Rectangle {
                    anchors.fill: parent
                    visible: rowDelegate.isHeader
                    gradient: Gradient {
                        orientation: Gradient.Horizontal
                        GradientStop { position: 0.0; color: "#ee6a24" }
                        GradientStop { position: 1.0; color: "#d7261e" }
                    }
                }

                RowLayout {
                    id: cellsRow
                    width: parent.width
                    // The header's gaps show its own gradient underneath,
                    // so it reads as one unbroken band.
                    spacing: 1

                    Repeater {
                        model: rowDelegate.modelData
                        delegate: Rectangle {
                            id: cell
                            required property string modelData
                            // Equal preferred widths + fillWidth share the
                            // row evenly, whatever the cells contain.
                            Layout.fillWidth: true
                            Layout.preferredWidth: 1
                            Layout.fillHeight: true
                            implicitHeight: cellLabel.implicitHeight + 20
                            color: rowDelegate.isHeader ? "transparent" : "white"

                            Label {
                                id: cellLabel
                                x: 10; y: 10
                                width: cell.width - 20
                                text: TheoryFormat.styledText(cell.modelData)
                                textFormat: Text.StyledText
                                wrapMode: Text.WordWrap
                                color: rowDelegate.isHeader ? "white" : "#2c3e50"
                                font.bold: rowDelegate.isHeader
                                font.pixelSize: table.textPixelSize
                            }
                        }
                    }
                }
            }
        }
    }
}
