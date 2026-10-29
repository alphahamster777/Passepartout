import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// The Bold / Italic / • List bar over a rich-text theory field — a text
// block in CreatingRuleSet.qml or a table cell in TheoryTableEditor.qml.
// `target` is the TextArea it acts on, which provides applyFormat(action)
// ("bold" | "italic" | "list"); the buttons only work while it has focus.
//
// Selecting part of a word with touch handles is fiddly, so while the
// cursor is in a word, a WordLetterPicker (placed *below* the field, so the
// field never moves under the finger that just touched it) shows its
// letters: tap one letter to select it, then another to select everything
// from the first to the second, and format that. The word tracking lives
// here; the picker only displays it.
ColumnLayout {
    id: bar

    property var target: null
    readonly property bool active: target !== null && target.activeFocus

    // The word around the cursor, in target's plain-text positions.
    property int wordStart: -1
    property int wordEnd: -1
    property string word: ""
    // The letter tapped first, waiting for the second tap; -1 if none.
    property int anchorLetter: -1

    spacing: 2

    function isWordChar(c) {
        return c !== "" && !/[\s.,;:!?()\[\]{}"«»„“”…—–\/\\*•]/.test(c)
    }

    function refreshWord() {
        if (!bar.active) {
            bar.word = ""
            return
        }
        var t = bar.target
        // A selection made from the letter buttons stays inside the word.
        if (t.selectionStart !== t.selectionEnd && bar.word !== ""
                && t.selectionStart >= bar.wordStart && t.selectionEnd <= bar.wordEnd)
            return
        var text = t.getText(0, t.length)
        var pos = t.selectionStart !== t.selectionEnd ? t.selectionStart : t.cursorPosition
        var start = pos, end = pos
        while (start > 0 && isWordChar(text.charAt(start - 1))) --start
        while (end < text.length && isWordChar(text.charAt(end))) ++end
        bar.anchorLetter = -1
        if (end - start < 2) {
            bar.word = ""
            return
        }
        bar.wordStart = start
        bar.wordEnd = end
        bar.word = text.substring(start, end)
    }

    function tapLetter(i) {
        var t = bar.target
        if (bar.anchorLetter < 0) {
            bar.anchorLetter = i
            t.select(bar.wordStart + i, bar.wordStart + i + 1)
        } else {
            t.select(bar.wordStart + Math.min(bar.anchorLetter, i),
                     bar.wordStart + Math.max(bar.anchorLetter, i) + 1)
            bar.anchorLetter = -1
        }
    }

    onActiveChanged: refreshWord()
    onTargetChanged: refreshWord()
    Connections {
        target: bar.target
        ignoreUnknownSignals: true
        function onCursorPositionChanged() { bar.refreshWord() }
        function onSelectionStartChanged() { bar.refreshWord() }
    }

    RowLayout {
        spacing: 2
        Repeater {
            model: [
                { label: qsTranslate("CreatingRuleSet", "Bold"), bold: true, italic: false, action: "bold" },
                { label: qsTranslate("CreatingRuleSet", "Italic"), bold: false, italic: true, action: "italic" },
                { label: "• " + qsTranslate("CreatingRuleSet", "List"), bold: false, italic: false, action: "list" }
            ]
            delegate: ToolButton {
                id: formatButton
                required property var modelData
                implicitHeight: 32
                leftPadding: 8; rightPadding: 8
                // Keeps the field focused, and so its selection intact.
                focusPolicy: Qt.NoFocus
                enabled: bar.active
                contentItem: Text {
                    text: formatButton.modelData.label
                    font.bold: formatButton.modelData.bold
                    font.italic: formatButton.modelData.italic
                    font.pixelSize: 13
                    color: formatButton.enabled ? "#2c3e50" : "#c7cdd2"
                    horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
                }
                onClicked: {
                    bar.target.applyFormat(formatButton.modelData.action)
                    bar.anchorLetter = -1
                }
            }
        }
    }
}
