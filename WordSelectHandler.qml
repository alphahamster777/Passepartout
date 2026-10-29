import QtQuick

// Long-press selection for the theory editor's rich-text fields
// (CreatingRuleSet.qml's text blocks, TheoryTableEditor.qml's cells). The
// system's own long-press selection didn't survive the finger lifting in
// these fields on Android — the release reached the field as a tap and
// collapsed it, more often than not. This selects the word under the
// finger itself, and puts that selection back once the finger is up,
// whatever else touched it in between. TheoryFormatBar then shows the
// word's letters for picking just part of it.
TapHandler {
    id: handler

    // Same word boundaries as TheoryFormatBar.isWordChar().
    function isWordChar(c) {
        return c !== "" && !/[\s.,;:!?()\[\]{}"«»„“”…—–\/\\*•]/.test(c)
    }

    property int keepStart: -1
    property int keepEnd: -1

    function restoreSelection() {
        if (handler.keepStart >= 0)
            handler.target.select(handler.keepStart, handler.keepEnd)
    }

    longPressThreshold: 0.45
    // Passive, so ordinary taps still reach the field and place the cursor.
    gesturePolicy: TapHandler.DragThreshold

    onLongPressed: {
        var area = handler.target
        area.forceActiveFocus()
        var pos = area.positionAt(handler.point.position.x, handler.point.position.y)
        var text = area.getText(0, area.length)
        var start = pos, end = pos
        // positionAt() lands between characters — take the word on either side.
        if (!isWordChar(text.charAt(pos)) && isWordChar(text.charAt(pos - 1))) --start, --end
        while (start > 0 && isWordChar(text.charAt(start - 1))) --start
        while (end < text.length && isWordChar(text.charAt(end))) ++end
        if (start === end) {
            handler.keepStart = -1
            return
        }
        handler.keepStart = start
        handler.keepEnd = end
        area.select(start, end)
    }

    onPressedChanged: {
        if (pressed) {
            handler.keepStart = -1
        } else if (handler.keepStart >= 0) {
            Qt.callLater(handler.restoreSelection)
            restoreTimer.restart()
        }
    }

    // A second pass for anything that runs a moment after the release
    // (the keyboard opening, the system's own long-press handling).
    property Timer restoreTimer: Timer {
        interval: 200
        onTriggered: {
            handler.restoreSelection()
            handler.keepStart = -1
        }
    }
}
