import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// A labeled +/- count control for the AI generator popups: "Number of
// words" in CreatingRecSet.qml, one per question type in CreatingRuleSet.qml.
RowLayout {
    id: countRow
    property alias label: countLabel.text
    property alias value: countSpin.value
    property alias from: countSpin.from
    property alias to: countSpin.to
    // Property aliases (value, above) proxy the underlying property
    // itself, including its own valueChanged, but not a differently-
    // named signal like the inner SpinBox's valueModified — forwarded
    // explicitly so callers can persist only user-driven changes, not
    // the initial value binding settling in.
    signal valueModified()
    width: parent ? parent.width : implicitWidth
    spacing: 10

    Label {
        id: countLabel
        font.pixelSize: 12; color: "#2c3e50"
        Layout.fillWidth: true
    }
    SpinBox {
        id: countSpin
        from: 0; to: 20
        onValueModified: countRow.valueModified()
        editable: true
        font.pixelSize: 14
        implicitWidth: 140
        implicitHeight: 40

        contentItem: TextInput {
            anchors {
                left: parent.left; leftMargin: 36
                right: parent.right; rightMargin: 36
                verticalCenter: parent.verticalCenter
            }
            text: countSpin.textFromValue(countSpin.value, countSpin.locale)
            font: countSpin.font
            color: "#2c3e50"
            horizontalAlignment: Qt.AlignHCenter
            verticalAlignment: Qt.AlignVCenter
            readOnly: !countSpin.editable
            validator: countSpin.validator
            inputMethodHints: Qt.ImhDigitsOnly
        }
        up.indicator: Rectangle {
            x: countSpin.width - width
            width: 36
            height: countSpin.height
            radius: 8
            color: countSpin.up.pressed ? "#7d3c98" : "#9b59b6"
            Text { text: "+"; anchors.centerIn: parent; color: "white"; font.pixelSize: 16; font.bold: true }
        }
        down.indicator: Rectangle {
            x: 0
            width: 36
            height: countSpin.height
            radius: 8
            color: countSpin.down.pressed ? "#7d3c98" : "#9b59b6"
            Text { text: "−"; anchors.centerIn: parent; color: "white"; font.pixelSize: 16; font.bold: true }
        }
        background: Rectangle {
            radius: 8
            color: "#faf6fc"
            border.color: "#e7d5ef"
        }
    }
}
