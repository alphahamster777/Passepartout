import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// RuleTest.qml's "dragdrop" (sentence-building) question: numbered blanks
// in the sentence as drop targets, and a pool of tiles below to drag (or
// tap, then tap a blank) into them. Strings stay in the "RuleTest"
// translation context they were translated in.
ColumnLayout {
    id: dragDropView

    // The RuleTest.qml page this question is shown on — its current
    // question, answer state and the per-type helpers it keeps.
    required property var test

    Layout.fillWidth: true
    spacing: 12
    visible: dragDropView.test.question.type === "dragdrop"

    // The sentence, with each numbered blank shown as a drop target.
    Flow {
        id: ddSegFlow
        Layout.fillWidth: true
        spacing: 6

        Repeater {
            id: ddBlankRepeater
            model: dragDropView.test.question.type === "dragdrop" ? dragDropView.test.sentenceTokens : []

            // See the "gap" Flow's delegate further up — same
            // word-by-word layout.
            delegate: Row {
                id: ddRow
                required property var modelData
                readonly property bool isBlank: ddRow.modelData.gapIndex >= 0
                height: 36
                spacing: 2

                Label {
                    text: ddRow.isBlank ? ddRow.modelData.prefix : ddRow.modelData.text
                    visible: text !== ""
                    font.pixelSize: 17
                    color: "#2c3e50"
                    wrapMode: Text.WrapAnywhere
                    width: Math.min(implicitWidth, ddSegFlow.width)
                    anchors.verticalCenter: parent.verticalCenter
                }

                // Blank / drop target — tap a selected tile's target
                // here, drag a tile onto it, tap a filled blank to
                // send its tile back to the pool, or drag a filled
                // blank's tile straight out to another blank (or
                // back to the pool) to change your mind mid-answer.
                Rectangle {
                    id: ddBlank
                    visible: ddRow.isBlank
                    anchors.verticalCenter: parent.verticalCenter
                    readonly property int blankIndex: ddRow.modelData.gapIndex
                    readonly property int placedTile:
                        dragDropView.test.dragdropPlacements.length > ddBlank.blankIndex ? dragDropView.test.dragdropPlacements[ddBlank.blankIndex] : -1
                    readonly property bool gapCorrect:
                        dragDropView.test.isAnswered && dragDropView.test.ruleTestController.lastGapResults.length > ddBlank.blankIndex
                            ? dragDropView.test.ruleTestController.lastGapResults[ddBlank.blankIndex] : true
                    width: Math.max(70, ddBlankLabel.implicitWidth + 24)
                    height: 36
                    radius: 8
                    color: ddBlank.placedTile !== -1 ? "#eaf2fb" : "#f7f9fb"
                    border.width: 2
                    border.color: dragDropView.test.isAnswered
                        ? (ddBlank.gapCorrect ? "#27ae60" : "#e74c3c")
                        : (dragDropView.test.dragdropHoverBlank === ddBlank.blankIndex ? "#3498db" : "#dce1e7")

                    Label {
                        id: ddBlankLabel
                        anchors.centerIn: parent
                        // Hidden while its tile is draggable (see
                        // placedTileDrag below), which shows the
                        // same text itself so there's no doubling.
                        visible: !placedTileDrag.visible
                        text: {
                            if (ddBlank.placedTile === -1) return ""
                            var tile = dragDropView.test.dragdropShuffledOptions[ddBlank.placedTile]
                            return tile !== "" ? tile : "—"
                        }
                        font.pixelSize: 14
                        color: "#2c3e50"
                    }

                    DropArea {
                        anchors.fill: parent
                        keys: ["x-pp-ddtile"]
                        enabled: !dragDropView.test.isAnswered
                        // Tracked live as the drag moves (rather than
                        // queried once at release time) — whether
                        // containsDrag has already reset to false by
                        // the moment the release handler runs isn't
                        // something to rely on.
                        onEntered: dragDropView.test.dragdropHoverBlank = ddBlank.blankIndex
                        onExited: if (dragDropView.test.dragdropHoverBlank === ddBlank.blankIndex) dragDropView.test.dragdropHoverBlank = -1
                    }

                    MouseArea {
                        anchors.fill: parent
                        // Only handles the "empty blank, place the
                        // selected pool tile" tap — a filled blank's
                        // tap-to-clear and drag both live on
                        // placedTileDrag above it once occupied.
                        enabled: !dragDropView.test.isAnswered && ddBlank.placedTile === -1
                        onClicked: {
                            if (dragDropView.test.dragdropSelectedTileIndex !== -1)
                                dragDropView.test.placeDragdropTile(dragDropView.test.dragdropSelectedTileIndex, ddBlank.blankIndex)
                        }
                    }

                    // The tile currently occupying this blank,
                    // draggable exactly like a pool tile so it can
                    // be grabbed straight out to another blank or
                    // back to the pool, without first tapping to
                    // clear it.
                    Rectangle {
                        id: placedTileDrag
                        visible: ddBlank.placedTile !== -1 && !dragDropView.test.isAnswered
                        // width/height (not anchors.fill) — an
                        // active anchor would re-assert x/y every
                        // frame and fight drag.target below,
                        // pinning the tile in place instead of
                        // letting it move with the pointer.
                        width: ddBlank.width
                        height: ddBlank.height
                        radius: 8
                        color: placedTileDragArea.drag.active ? "#d6eaf8" : "transparent"
                        border.width: placedTileDragArea.drag.active ? 2 : 0
                        border.color: "#3498db"
                        z: placedTileDragArea.drag.active ? 100 : 0

                        Drag.active: placedTileDragArea.drag.active
                        Drag.source: placedTileDrag
                        Drag.hotSpot.x: width / 2
                        Drag.hotSpot.y: height / 2
                        Drag.keys: ["x-pp-ddtile"]

                        Label {
                            anchors.centerIn: parent
                            text: ddBlankLabel.text
                            font.pixelSize: 14
                            color: "#2c3e50"
                        }

                        MouseArea {
                            id: placedTileDragArea
                            anchors.fill: parent
                            drag.target: placedTileDrag
                            property bool wasDragging: false
                            onPressed: wasDragging = false
                            onPositionChanged: if (drag.active) wasDragging = true
                            onReleased: {
                                if (wasDragging) {
                                    if (dragDropView.test.dragdropHoverBlank !== -1 && dragDropView.test.dragdropHoverBlank !== ddBlank.blankIndex)
                                        dragDropView.test.placeDragdropTile(ddBlank.placedTile, dragDropView.test.dragdropHoverBlank)
                                    else if (dragDropView.test.dragdropHoverBlank === -1)
                                        dragDropView.test.clearDragdropBlank(ddBlank.blankIndex)
                                    // else: dropped back on its own
                                    // blank — leave it in place.
                                    dragDropView.test.dragdropHoverBlank = -1
                                }
                                // Unlike the pool's Flow (which
                                // repositions its children itself),
                                // nothing repositions this overlay
                                // after a drag — reset it to fill
                                // its blank again; if the tile moved
                                // or got cleared this instance is
                                // hidden anyway, so the reset is a
                                // no-op in that case.
                                placedTileDrag.x = 0
                                placedTileDrag.y = 0
                            }
                            onClicked: dragDropView.test.clearDragdropBlank(ddBlank.blankIndex)
                        }
                    }
                }

                Label {
                    text: ddRow.modelData.suffix
                    visible: ddRow.isBlank && text !== ""
                    font.pixelSize: 17
                    color: "#2c3e50"
                    anchors.verticalCenter: parent.verticalCenter
                }
            }
        }
    }

    Label {
        Layout.fillWidth: true
        text: qsTranslate("RuleTest", "Drag a tile onto a blank, or tap a tile then tap a blank to place it.")
        font.pixelSize: 11
        color: "#95a5a6"
        wrapMode: Text.WordWrap
    }

    // The pool of draggable/tappable tiles — placed tiles disappear
    // from here until their blank is cleared again.
    Flow {
        Layout.fillWidth: true
        spacing: 8

        Repeater {
            model: dragDropView.test.question.type === "dragdrop" ? dragDropView.test.dragdropShuffledOptions : []

            delegate: Rectangle {
                id: tileDelegate
                required property int index
                required property string modelData
                readonly property int tileIndex: tileDelegate.index
                visible: dragDropView.test.dragdropPlacements.indexOf(tileDelegate.index) === -1
                width: tileLabel.implicitWidth + 24
                height: 40
                radius: 8
                color: dragDropView.test.dragdropSelectedTileIndex === tileDelegate.tileIndex ? "#d6eaf8" : "white"
                border.color: dragDropView.test.dragdropSelectedTileIndex === tileDelegate.tileIndex ? "#3498db" : "#dce1e7"
                border.width: 2
                // Above its Flow siblings and the blanks above it
                // while actively being dragged, so it's never drawn
                // underneath something else mid-drag.
                z: tileDragArea.drag.active ? 100 : 0

                Drag.active: tileDragArea.drag.active
                Drag.source: tileDelegate
                Drag.hotSpot.x: width / 2
                Drag.hotSpot.y: height / 2
                Drag.keys: ["x-pp-ddtile"]

                Label {
                    id: tileLabel
                    anchors.centerIn: parent
                    text: tileDelegate.modelData !== "" ? tileDelegate.modelData : "—"
                    font.pixelSize: 14
                    color: "#2c3e50"
                }

                MouseArea {
                    id: tileDragArea
                    anchors.fill: parent
                    enabled: !dragDropView.test.isAnswered
                    drag.target: tileDelegate
                    // Set the instant an actual drag starts (well
                    // before release), rather than checking
                    // drag.active synchronously inside onReleased —
                    // whether that property has already flipped
                    // back to false by the time onReleased's
                    // handler runs isn't something to rely on.
                    property bool wasDragging: false
                    // Where Flow had this tile before the drag
                    // started, so a drop that misses every blank can
                    // snap it back there — Flow itself won't: it only
                    // repositions children on add/remove/resize/
                    // visibility change, not continuously, so
                    // nothing re-settles a tile whose x/y a drag left
                    // sitting in the middle of the row.
                    property real startX: 0
                    property real startY: 0
                    onPressed: {
                        wasDragging = false
                        startX = tileDelegate.x
                        startY = tileDelegate.y
                    }
                    onPositionChanged: if (drag.active) wasDragging = true
                    onReleased: {
                        // A plain tap (no real drag) never "drops"
                        // the tile; see onClicked below.
                        var placed = wasDragging && dragDropView.test.dragdropHoverBlank !== -1
                        if (placed)
                            dragDropView.test.placeDragdropTile(tileDelegate.tileIndex, dragDropView.test.dragdropHoverBlank)
                        dragDropView.test.dragdropHoverBlank = -1
                        // A successful placement hides this tile (see
                        // its "visible" binding above) and Flow
                        // reflows what's left, so there's nothing to
                        // restore here in that case.
                        if (!placed) {
                            tileDelegate.x = tileDragArea.startX
                            tileDelegate.y = tileDragArea.startY
                        }
                    }
                    onClicked: {
                        // With only one blank left there's nowhere else
                        // for the tile to go — place it straight away
                        // rather than making the tap only select it.
                        var soleBlank = dragDropView.test.soleEmptyDragdropBlank()
                        if (soleBlank !== -1) {
                            dragDropView.test.placeDragdropTile(tileDelegate.tileIndex, soleBlank)
                            return
                        }
                        dragDropView.test.dragdropSelectedTileIndex =
                            (dragDropView.test.dragdropSelectedTileIndex === tileDelegate.tileIndex) ? -1 : tileDelegate.tileIndex
                    }
                }
            }
        }
    }
}
