import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// RuleTest.qml's "combobox" (dropdown-choice) question: each blank gets
// its own wheel of options below the sentence, and the sentence's blanks
// are read-only placeholders showing the current pick. Strings stay in the
// "RuleTest" translation context they were translated in.
ColumnLayout {
    id: comboView

    // The RuleTest.qml page this question is shown on — its current
    // question, answer state and the per-type helpers it keeps.
    required property var test

    Layout.fillWidth: true
    spacing: 12
    visible: comboView.test.question.type === "combobox"

    Flow {
        id: comboSegFlow
        Layout.fillWidth: true
        spacing: 6

        Repeater {
            model: comboView.test.question.type === "combobox" ? comboView.test.sentenceTokens : []

            // See RuleTest.qml's "gap" Flow delegate — same word-by-word layout.
            delegate: Row {
                id: comboRow
                required property var modelData
                readonly property bool isGap: comboRow.modelData.gapIndex >= 0
                readonly property int gapIndex: comboRow.modelData.gapIndex
                height: 36
                spacing: 2

                Label {
                    text: comboRow.isGap ? comboRow.modelData.prefix : comboRow.modelData.text
                    visible: text !== ""
                    font.pixelSize: 17
                    color: "#2c3e50"
                    wrapMode: Text.WrapAnywhere
                    width: Math.min(implicitWidth, comboSegFlow.width)
                    anchors.verticalCenter: parent.verticalCenter
                }

                Rectangle {
                    id: comboBlank
                    visible: comboRow.isGap
                    anchors.verticalCenter: parent.verticalCenter
                    // null (not yet spun) is kept distinct from ""
                    // (spun to a deliberately-blank option) so the
                    // preview can tell "not answered" from "answered
                    // with nothing" — see RuleTest.qml's comboSelections.
                    readonly property var picked:
                        comboView.test.comboSelections.length > comboRow.gapIndex ? comboView.test.comboSelections[comboRow.gapIndex] : null
                    readonly property bool hasPick: picked !== null && picked !== undefined
                    readonly property bool gapCorrect:
                        comboView.test.isAnswered && comboView.test.ruleTestController.lastGapResults.length > comboRow.gapIndex
                            ? comboView.test.ruleTestController.lastGapResults[comboRow.gapIndex] : true
                    width: Math.max(70, comboBlankLabel.implicitWidth + 24)
                    height: 36
                    radius: 8
                    color: hasPick ? "#eaf2fb" : "#f7f9fb"
                    border.width: 2
                    border.color: comboView.test.isAnswered
                        ? (gapCorrect ? "#27ae60" : "#e74c3c")
                        : "#dce1e7"

                    Label {
                        id: comboBlankLabel
                        anchors.centerIn: parent
                        // A pick of "" (deliberately blank — see
                        // CreatingRuleSet.qml's "___" marker) shows
                        // nothing here, same as its slot on the
                        // cylinder — only the not-yet-spun "___"
                        // placeholder below is actually drawn.
                        text: !comboBlank.hasPick ? "___" : comboBlank.picked
                        font.pixelSize: 14
                        color: comboBlank.hasPick ? "#2c3e50" : "#b0b8c1"
                    }
                }

                Label {
                    text: comboRow.modelData.suffix
                    visible: comboRow.isGap && text !== ""
                    font.pixelSize: 17
                    color: "#2c3e50"
                    anchors.verticalCenter: parent.verticalCenter
                }
            }
        }
    }

    Label {
        Layout.fillWidth: true
        text: qsTranslate("RuleTest", "Spin the wheel to choose each blank's word.")
        font.pixelSize: 11
        color: "#95a5a6"
    }

    // One wheel picker per blank, side by side — width follows the
    // longest option in that particular blank's list so a wheel of
    // short words (e.g. "a, an") isn't as wide as one full of long
    // ones (e.g. "unbelievably, undeniably"). Wrapped in a
    // full-width Item so the Flow itself can shrink to its actual
    // content width and sit horizontally centered rather than
    // hugging the left edge — Flow alone has no "centered" content
    // alignment, only "positioned from the top-left, wrap when it
    // doesn't fit."
    Item {
        Layout.fillWidth: true
        implicitHeight: comboWheelFlow.implicitHeight

        Flow {
            id: comboWheelFlow
            anchors.horizontalCenter: parent.horizontalCenter
            width: Math.min(
                comboView.test.question.type === "combobox" ? comboView.test.totalComboWheelsWidth(comboView.test.comboOptionsPerGap) : 0,
                parent.width)
            spacing: 14

            Repeater {
                model: comboView.test.question.type === "combobox" ? comboView.test.comboOptionsPerGap : []

            delegate: ColumnLayout {
                id: comboGroup
                required property int index
                required property var modelData
                spacing: 6
                visible: comboGroup.modelData.length > 0
                // If this blank's own authored options already
                // include a deliberate blank ("___" — see
                // CreatingRuleSet.qml), that entry already serves as
                // the wheel's "nothing chosen" row (rendered as an
                // empty slot — see the PathView delegate below) —
                // prepending a second, separate null placeholder on
                // top would show two rows for the same idea. So
                // only wheels with no authored blank get one
                // prepended; a wheel that already has one starts
                // sitting right on it, already answered (registered
                // as "", not null), submittable without spinning.
                readonly property bool hasAuthoredBlank: comboGroup.modelData.indexOf("") !== -1
                readonly property var wheelOptions: comboGroup.hasAuthoredBlank
                    ? comboGroup.modelData
                    : [null].concat(comboGroup.modelData)
                // Where the wheel starts: right on the authored
                // blank if there is one (wherever it was typed in
                // the option list), otherwise the leading null.
                readonly property int initialIndex: comboGroup.hasAuthoredBlank
                    ? comboGroup.modelData.indexOf("") : 0

                Label {
                    Layout.alignment: Qt.AlignHCenter
                    visible: comboView.test.comboOptionsPerGap.length > 1
                    text: qsTranslate("RuleTest", "Blank %1").arg(comboGroup.index + 1)
                    font.pixelSize: 11
                    font.bold: true
                    color: "#95a5a6"
                }

                // The "cylinder": a vertically-snapping wheel of
                // options, the centered one being the current pick.
                Rectangle {
                    id: wheelFrame
                    // Includes the word "null" itself — every wheel
                    // shows it somewhere (the unspun placeholder or
                    // the crossed-out authored blank, see
                    // wheelOptions above), so a narrow wheel of
                    // short options (e.g. "a, an") must still be
                    // wide enough for it to fit without clipping.
                    Layout.preferredWidth: Math.max(90,
                        comboView.test.widestOptionWidth(comboGroup.modelData.concat([qsTranslate("RuleTest", "null")])) + 44)
                    Layout.preferredHeight: 128
                    radius: 14
                    color: "white"
                    border.color: comboView.test.isAnswered
                        ? (comboWheelCorrect ? "#27ae60" : "#e74c3c")
                        : "#dce1e7"
                    border.width: 2
                    clip: true

                    readonly property bool comboWheelCorrect:
                        comboView.test.ruleTestController.lastGapResults.length > comboGroup.index
                            ? comboView.test.ruleTestController.lastGapResults[comboGroup.index] : true

                    // Highlight band marking the centered/selected row.
                    Rectangle {
                        anchors.centerIn: parent
                        width: parent.width
                        height: 34
                        radius: 8
                        color: "#eaf2fb"
                    }
                    // Top/bottom fade so the wheel reads as a
                    // cylinder curving away rather than a flat list.
                    Rectangle {
                        anchors { top: parent.top; left: parent.left; right: parent.right }
                        height: 40
                        gradient: Gradient {
                            GradientStop { position: 0.0; color: "#ffffff" }
                            GradientStop { position: 1.0; color: "#00ffffff" }
                        }
                    }
                    Rectangle {
                        anchors { bottom: parent.bottom; left: parent.left; right: parent.right }
                        height: 40
                        gradient: Gradient {
                            GradientStop { position: 0.0; color: "#00ffffff" }
                            GradientStop { position: 1.0; color: "#ffffff" }
                        }
                    }

                    PathView {
                        id: comboWheel
                        anchors.fill: parent
                        model: comboGroup.wheelOptions
                        interactive: !comboView.test.isAnswered
                        pathItemCount: 5
                        preferredHighlightBegin: 0.5
                        preferredHighlightEnd: 0.5
                        highlightRangeMode: PathView.StrictlyEnforceRange
                        path: Path {
                            startX: wheelFrame.width / 2; startY: -17
                            PathLine { x: wheelFrame.width / 2; y: wheelFrame.height + 17 }
                        }
                        delegate: Item {
                            required property int index
                            // "var", not "string" — a plain string
                            // property would coerce both the
                            // unspun-placeholder null and the
                            // authored blank ("") to the same JS
                            // value, making them indistinguishable
                            // below. Keeping it "var" preserves the
                            // difference between the two.
                            required property var modelData
                            width: comboWheel.width
                            height: 34
                            Text {
                                anchors.centerIn: parent
                                // Both the not-yet-spun placeholder
                                // (null) and an authored blank ("")
                                // read as the word "null" — the
                                // blank one struck through, since
                                // spinning to it is a real, already-
                                // submittable pick of "nothing"
                                // rather than an unset default.
                                text: (modelData === null || modelData === "") ? qsTranslate("RuleTest", "null") : modelData
                                font.strikeout: modelData === ""
                                font.pixelSize: PathView.isCurrentItem ? 17 : 14
                                font.bold: PathView.isCurrentItem
                                color: PathView.isCurrentItem ? "#2c3e50" : "#b0b8c1"
                                Behavior on font.pixelSize { NumberAnimation { duration: 120 } }
                            }
                        }
                        // A picker always shows some value centered —
                        // register it the moment this blank's wheel
                        // appears (a new comboView.test.question replaces this whole
                        // Repeater's model, recreating every wheel),
                        // and again on every spin. Starts on
                        // initialIndex — the leading null for a
                        // normal wheel (registers null, so it isn't
                        // submittable until spun away from), or
                        // right on the authored blank for one that
                        // has one (registers "", already submittable
                        // — see comboGroup.hasAuthoredBlank above).
                        onCurrentIndexChanged: comboView.test.setComboSelection(
                            comboGroup.index, comboGroup.wheelOptions[currentIndex])
                        Component.onCompleted: {
                            if (comboGroup.initialIndex !== 0)
                                comboWheel.currentIndex = comboGroup.initialIndex
                            comboView.test.setComboSelection(
                                comboGroup.index, comboGroup.wheelOptions[comboWheel.currentIndex])
                        }
                    }
                }
            }
        }
        }
    }
}
