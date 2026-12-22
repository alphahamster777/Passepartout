import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Page {
    id: root
    signal getResults()

    // Used to size each combobox blank's wheel picker to fit its widest
    // option, rather than one fixed width for every blank.
    FontMetrics {
        id: comboWheelFontMetrics
        font.pixelSize: 17
    }
    function widestOptionWidth(options) {
        var maxW = 0
        for (var i = 0; i < options.length; ++i)
            maxW = Math.max(maxW, comboWheelFontMetrics.advanceWidth(options[i]))
        return maxW
    }

    // Sum of every visible wheel's own width (same formula as each
    // wheelFrame's Layout.preferredWidth in ComboQuestionView.qml) plus the spacing between
    // them — used to size comboWheelFlow to fit them all on one line
    // instead of stacking one per line. Deliberately not read off the
    // Flow's own implicitWidth: a Flow's implicitWidth is derived from
    // wherever it just placed its children *at its current width*, so
    // binding width to Math.min(implicitWidth, ...) is circular — it
    // bottoms out with every child wrapped onto its own line (the
    // narrowest stable point) instead of the single-line width actually
    // wanted here.
    function totalComboWheelsWidth(optionsPerGap) {
        var total = 0, visibleCount = 0
        for (var i = 0; i < optionsPerGap.length; ++i) {
            if (optionsPerGap[i].length === 0) continue // matches ComboQuestionView.qml's comboGroup "visible"
            total += Math.max(90, root.widestOptionWidth(optionsPerGap[i].concat([qsTr("null")])) + 44)
            visibleCount++
        }
        return total + Math.max(0, visibleCount - 1) * 14
    }

    // Shared "active test controller" slot — Main.qml repoints it at the
    // rule controller before pushing this page (see onStartRuleTest),
    // the same slot SpellingTest.qml/FlashCard.qml/Results.qml already read.
    property var ruleTestController: rootScope.spellingTestController
    readonly property var question: ruleTestController.currentQuestion
    readonly property bool isAnswered: ruleTestController.isAnswered

    // Text segments around each "___" gap marker — shared by "gap",
    // "combobox" and "dragdrop" question types, which differ only in the
    // per-gap widget (typed field, tap-to-choose boxes, or a drop target).
    readonly property var segments: (question.text || "").split("___")

    // The sentence broken into Flow items, one per word plus one per blank,
    // so a blank sits inline mid-sentence and the sentence wraps around it
    // word by word. (Each whole segment used to be a single wrapping Label,
    // but Flow can only wrap *between* items — a long segment became a
    // paragraph-shaped block with the blank parked beside it and the
    // segment after it, e.g. a lone "?", dropped onto its own line.)
    // Text touching a blank with no space in between — "?" in "station ___?",
    // "un" in "un___able" — is glued onto that blank's item as its
    // prefix/suffix so it can never be wrapped away from it.
    // Word items: {text, gapIndex: -1}; blank items: {gapIndex, prefix, suffix}.
    readonly property var sentenceTokens: {
        var segs = root.segments
        var tokens = []
        for (var i = 0; i < segs.length; ++i) {
            var seg = segs[i]
            var words = seg.trim() === "" ? [] : seg.trim().split(/\s+/)
            if (i > 0 && words.length > 0 && !/^\s/.test(seg))
                tokens[tokens.length - 1].suffix += words.shift()
            var hasGapAfter = i < segs.length - 1
            var prefix = ""
            if (hasGapAfter && words.length > 0 && !/\s$/.test(seg))
                prefix = words.pop()
            for (var w = 0; w < words.length; ++w)
                tokens.push({ text: words[w], gapIndex: -1, prefix: "", suffix: "" })
            if (hasGapAfter)
                tokens.push({ text: "", gapIndex: i, prefix: prefix, suffix: "" })
        }
        return tokens
    }

    property var dragdropShuffledOptions: []
    // Per blank: index into dragdropShuffledOptions placed there, or -1.
    property var dragdropPlacements: []
    property int dragdropSelectedTileIndex: -1
    // Which blank a drag is currently hovering over, tracked live via each
    // blank's DropArea onEntered/onExited (not queried once at release
    // time — see the tile's onReleased for why).
    property int dragdropHoverBlank: -1

    function shuffledCopy(arr) {
        var a = arr.slice()
        for (var i = a.length - 1; i > 0; --i) {
            var j = Math.floor(Math.random() * (i + 1))
            var tmp = a[i]; a[i] = a[j]; a[j] = tmp
        }
        return a
    }

    function resetDragdrop() {
        root.dragdropShuffledOptions = root.shuffledCopy(question.options || [])
        var placements = []
        for (var i = 0; i < root.segments.length - 1; ++i) placements.push(-1)
        root.dragdropPlacements = placements
        root.dragdropSelectedTileIndex = -1
        root.dragdropHoverBlank = -1
    }

    // Moves the tile at dragdropShuffledOptions[tileIdx] into blankIdx,
    // first vacating any other blank it already occupied (so a tile can be
    // moved from one blank straight to another, not just pool<->blank).
    function placeDragdropTile(tileIdx, blankIdx) {
        if (root.isAnswered) return
        var arr = root.dragdropPlacements.slice()
        for (var i = 0; i < arr.length; ++i)
            if (arr[i] === tileIdx) arr[i] = -1
        arr[blankIdx] = tileIdx
        root.dragdropPlacements = arr
        root.dragdropSelectedTileIndex = -1
    }

    function clearDragdropBlank(blankIdx) {
        if (root.isAnswered) return
        var arr = root.dragdropPlacements.slice()
        arr[blankIdx] = -1
        root.dragdropPlacements = arr
    }

    // Every blank has a tile. Submit waits for this, as for combobox:
    // a tile tapped (selected) but not yet placed used to get submitted
    // as an empty, wrong answer.
    function dragdropPlacementsComplete() {
        return root.dragdropPlacements.indexOf(-1) === -1
    }

    // The only blank still empty, or -1 if none or several are.
    function soleEmptyDragdropBlank() {
        var found = -1
        for (var i = 0; i < root.dragdropPlacements.length; ++i) {
            if (root.dragdropPlacements[i] !== -1) continue
            if (found !== -1) return -1
            found = i
        }
        return found
    }

    function collectDragdropAnswers() {
        var result = []
        for (var i = 0; i < root.dragdropPlacements.length; ++i) {
            var tileIdx = root.dragdropPlacements[i]
            result.push(tileIdx !== -1 ? root.dragdropShuffledOptions[tileIdx] : "")
        }
        return result
    }

    // "combobox" question: one tap-to-choose option group per blank.
    // question.optionsPerGap is [[opt,opt,...], [opt,opt,...], ...] — one
    // array per blank, in order (see CreatingRuleSet.qml's ";"/","-split
    // authoring field). Clamped to the sentence's actual "___" count —
    // Main.qml's save path already drops any group beyond that, but this
    // is a defensive backstop against an extra, uncompletable "cylinder"
    // ever getting shown (or counted toward comboSelectionsComplete()/
    // submission below) for data that somehow ends up saved anyway, e.g.
    // a hand-edited or older export.
    readonly property var comboOptionsPerGap:
        (question.optionsPerGap || []).slice(0, Math.max(0, root.segments.length - 1))
    // The value picked for each blank so far, null where unpicked. null
    // (not "") is the "unpicked" sentinel specifically so an authored
    // deliberately-blank option ("" — see CreatingRuleSet.qml's "\_"
    // marker) can still be spun to and submitted as a real, distinct pick.
    property var comboSelections: []

    // No separate "reset" pass for this one — each blank's wheel picker
    // (see ComboQuestionView.qml) always has some value centered, so
    // it registers its own current pick the moment it's created for a new
    // question, rather than needing to be told to clear a previous one.
    function setComboSelection(blankIdx, value) {
        if (root.isAnswered) return
        var arr = root.comboSelections.slice()
        arr[blankIdx] = value
        root.comboSelections = arr
    }

    // True once every blank has been spun off its implicit leading null
    // onto a real option. A blank whose own authored options include a
    // deliberate blank ("___" — see CreatingRuleSet.qml) never actually
    // sits on that null — its wheel starts right on the blank entry itself
    // (registered as "", not null — see ComboQuestionView.qml's comboGroup.wheelOptions), so
    // it's already submittable without spinning.
    function comboSelectionsComplete() {
        if (root.comboSelections.length < root.comboOptionsPerGap.length) return false
        for (var i = 0; i < root.comboOptionsPerGap.length; ++i) {
            var v = root.comboSelections[i]
            if (v === null || v === undefined) return false
        }
        return true
    }

    // { blocks: [ {kind:"text",value} | {kind:"image",value,imgHeight} |
    //             {kind:"audio",value}, ... ] } — rendered in that order.
    readonly property var theoryBlocks: ruleTestController.theory.blocks || []
    // False when the set has no explanation at all — no blocks, or only
    // blocks left empty (e.g. a text block with just whitespace) — so the
    // "View rule" link isn't offered for a popup with nothing in it.
    readonly property bool hasTheory: theoryBlocks.some(function(b) {
        return b && typeof b.value === "string" && b.value.trim() !== ""
    })

    Connections {
        target: ruleTestController
        function onCurrentQuestionChanged() { root.resetQuestion() }
    }

    Component.onCompleted: {
        // Also called directly here (not just from onCurrentQuestionChanged
        // above) because the controller's very first question is shown
        // while still on the preview screen, before this page — and its
        // Connections — exist to catch that signal. Without this, the very
        // first question's dragdrop tile pool / combo selections never got
        // initialized and appeared empty.
        root.resetQuestion()
        if (ruleTestController.testComplete)
            Qt.callLater(function() { root.getResults() })
    }

    // gapRepeater's delegate count often stays the same from one question to
    // the next (same number of gaps), and Qt Quick's Repeater reuses
    // delegate instances rather than recreating them when the count is
    // unchanged — so a previous answer would otherwise persist visually
    // into the next question. Deferred via callLater so it runs after the
    // Repeater has finished resizing for the new question's segment count.
    // Options the learner has tapped, for a multiple-choice question — a
    // question may have more than one correct answer, so this is a set of
    // indices, not one. Local until Submit is pressed, since
    // submitMCAnswer() locks the answer in immediately (like
    // submitGapAnswers() does for gaps).
    property var selectedMCIndices: []

    function toggleMCOption(idx) {
        // "singleAnswer" questions (see CreatingRuleSet.qml's "Only one
        // correct answer" toggle) behave like radio buttons — picking one
        // always replaces whatever was selected before, rather than each
        // option toggling independently.
        if (question.singleAnswer === true) {
            root.selectedMCIndices = [idx]
            return
        }
        var current = root.selectedMCIndices.slice()
        var pos = current.indexOf(idx)
        if (pos === -1) current.push(idx)
        else current.splice(pos, 1)
        root.selectedMCIndices = current
    }

    // Deferred as one unit (rather than resetting selectedMCIndices/
    // dragdrop/combo synchronously and only the gap fields via callLater)
    // so every reset reads "question" only after its own property binding —
    // and the Repeater sizes depending on it — have actually settled.
    // Reading it synchronously here after a currentQuestionChanged signal
    // isn't reliable, since a plain Connections handler isn't guaranteed to
    // run after this page's own "question" binding has re-evaluated.
    function resetQuestion() {
        Qt.callLater(function() {
            root.selectedMCIndices = []
            root.resetDragdrop()
            for (var i = 0; i < gapRepeater.count; ++i) {
                var item = gapRepeater.itemAt(i)
                if (item) item.resetField()
            }
        })
    }

    function submitAnswers() {
        if ((question.type || "gap") === "mc") {
            ruleTestController.submitMCAnswer(root.selectedMCIndices)
            return
        }
        if (question.type === "dragdrop") {
            ruleTestController.submitGapAnswers(root.collectDragdropAnswers())
            return
        }
        if (question.type === "combobox") {
            ruleTestController.submitGapAnswers(root.comboSelections)
            return
        }
        var answers = []
        for (var i = 0; i < gapRepeater.count; ++i) {
            var item = gapRepeater.itemAt(i)
            if (item && item.isGap)
                answers.push(item.fieldText)
        }
        ruleTestController.submitGapAnswers(answers)
    }

    background: Rectangle { color: "#f0f4f8" }

    // ── Header ────────────────────────────────────────────────────────────────
    header: Rectangle {
        height: 56 + SafeArea.margins.top
        color: "#2c3e50"

        RowLayout {
            anchors {
                left: parent.left; right: parent.right; bottom: parent.bottom
                leftMargin: 16; rightMargin: 16; bottomMargin: 8
            }
            height: 40
            Label {
                Layout.fillWidth: true
                // The set's own theme/title rather than the generic "Rule" —
                // falls back to that only if the name somehow comes back
                // empty (e.g. mid-load).
                text: ruleTestController.ruleSetName || qsTr("Rule")
                font.pixelSize: 18
                font.bold: true
                color: "white"
                elide: Text.ElideRight
            }
        }
    }

    // ── Theory popup — hidden behind a link that only appears after a
    // mistake, per theoryUnlocked; freely readable ahead of time on the
    // preview screen instead. Height is capped and scrollable (rather than
    // sized to content unbounded) since theory can include several images/
    // audio rows and would otherwise overflow the screen. ──────────────────
    Popup {
        id: theoryPopup
        anchors.centerIn: Overlay.overlay
        width: Math.min(parent.width - 32, 380)
        padding: 0
        modal: true
        // No close on a tap outside: Android's edge-swipe back gesture starts
        // with a touch outside the popup, which closed it and then let the
        // gesture's Back close what's beneath too (see AccountPopup.qml).
        closePolicy: Popup.NoAutoClose
        onClosed: theoryContent.stopAudio()

        background: Rectangle { radius: 16; color: "white"; layer.enabled: true }

        contentItem: Column {
            width: theoryPopup.availableWidth

            // Title bar — matches the colored-header popup style used
            // elsewhere in the app (e.g. the test-type picker).
            Rectangle {
                id: theoryPopupTitleBar
                width: parent.width
                height: 52
                color: "#2c3e50"
                radius: 16
                // Fill the bottom-half radius so corners look square at the
                // bottom, where it meets the content below.
                Rectangle {
                    anchors { bottom: parent.bottom; left: parent.left; right: parent.right }
                    height: 16; color: "#2c3e50"
                }
                Label {
                    anchors.centerIn: parent
                    text: qsTr("💡 Rule Explanation")
                    font.pixelSize: 16; font.bold: true; color: "white"
                }
            }

            Flickable {
                id: theoryFlick
                width: parent.width - 40
                anchors.horizontalCenter: parent.horizontalCenter
                topMargin: 16
                bottomMargin: 4
                // Cap to the shorter of the content's natural height or 75%
                // of the overlay minus the title/button chrome, so a short
                // theory sizes to fit and a long one scrolls instead of
                // stretching the popup off-screen.
                height: Math.min(theoryContent.implicitHeight + topMargin + bottomMargin,
                                  (Overlay.overlay ? Overlay.overlay.height * 0.75 : 480)
                                  - theoryPopupTitleBar.height - 80)
                contentWidth: width
                contentHeight: theoryContent.implicitHeight
                clip: true
                boundsBehavior: Flickable.StopAtBounds

                TheoryBlocksView {
                    id: theoryContent
                    width: theoryFlick.width
                    blocks: root.theoryBlocks
                }
            }

            Button {
                width: parent.width - 40
                anchors.horizontalCenter: parent.horizontalCenter
                topPadding: 14
                bottomPadding: 20
                text: qsTr("Cancel")
                background: Rectangle {
                    radius: 8
                    implicitHeight: 40
                    color: parent.pressed ? "#555" : "#7f8c8d"
                }
                contentItem: Text {
                    text: parent.text; color: "white"; font.pixelSize: 15; font.bold: true
                    horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
                }
                onClicked: theoryPopup.close()
            }
        }
    }

    // ── Body ──────────────────────────────────────────────────────────────────
    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 16
        spacing: 12

        // Centered right under the header — moved here from under the
        // progress bar per request.
        Label {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignHCenter
            text: qsTr("Question number %1").arg(ruleTestController.currentPosition)
            font.pixelSize: 20
            color: "#7f8c8d"
        }

        // Reveal link — invisible until the learner has made a mistake.
        Button {
            Layout.alignment: Qt.AlignRight
            visible: ruleTestController.theoryUnlocked && root.hasTheory
            flat: true
            text: qsTr("💡 View rule")
            onClicked: theoryPopup.open()
        }

        // ── Fill-in-the-gap question ─────────────────────────────────────────
        Flow {
            id: gapFlow
            Layout.fillWidth: true
            spacing: 6
            visible: (question.type || "gap") === "gap"

            Repeater {
                id: gapRepeater
                // No gaps to render for mc/combobox/dragdrop — kept at 0
                // rather than root.sentenceTokens so submitAnswers()'s
                // gap-collecting loop has nothing spurious to iterate.
                model: (question.type || "gap") === "gap" ? root.sentenceTokens : []

                // One word, or one blank with its glued prefix/suffix — see
                // root.sentenceTokens. Every item is the same height, with
                // its content vertically centered, so words line up with
                // the field on a shared line instead of hugging its top.
                Row {
                    id: gapRow
                    required property var modelData
                    readonly property bool isGap: gapRow.modelData.gapIndex >= 0
                    readonly property int gapIndex: gapRow.modelData.gapIndex
                    // Exposed so resetQuestion()/submitAnswers() can reach
                    // straight into whichever delegate the Repeater is
                    // currently showing at this slot, instead of tracking
                    // instances by hand (which breaks under delegate reuse).
                    readonly property string fieldText: gapField.text
                    function resetField() { gapField.text = "" }
                    height: 40
                    spacing: 2

                    Label {
                        text: gapRow.isGap ? gapRow.modelData.prefix : gapRow.modelData.text
                        visible: text !== ""
                        font.pixelSize: 17
                        color: "#2c3e50"
                        // Only a single word longer than the whole line
                        // ever needs this — break it rather than crop it.
                        wrapMode: Text.WrapAnywhere
                        width: Math.min(implicitWidth, gapFlow.width)
                        anchors.verticalCenter: parent.verticalCenter
                    }

                    TextField {
                        id: gapField
                        visible: gapRow.isGap
                        width: 110
                        height: 40
                        topPadding: 0
                        bottomPadding: 0
                        verticalAlignment: TextInput.AlignVCenter
                        anchors.verticalCenter: parent.verticalCenter
                        font.pixelSize: 16
                        enabled: !root.isAnswered
                        readonly property bool gapCorrect:
                            root.isAnswered && ruleTestController.lastGapResults.length > gapRow.gapIndex
                                ? ruleTestController.lastGapResults[gapRow.gapIndex] : true
                        color: !root.isAnswered ? "#2c3e50" : (gapCorrect ? "#27ae60" : "#e74c3c")
                        background: Rectangle {
                            radius: 8
                            color: "white"
                            border.color: !root.isAnswered ? "#dce1e7"
                                : (gapField.gapCorrect ? "#27ae60" : "#e74c3c")
                            border.width: root.isAnswered ? 2 : 1
                        }
                        onAccepted: if (!root.isAnswered) root.submitAnswers()
                    }

                    Label {
                        text: gapRow.modelData.suffix
                        visible: gapRow.isGap && text !== ""
                        font.pixelSize: 17
                        color: "#2c3e50"
                        anchors.verticalCenter: parent.verticalCenter
                    }
                }
            }
        }

        // ── Dropdown-choice question ──────────────────────────────────────────
        ComboQuestionView {
            test: root
        }

        // ── Drag & drop sentence-building question ───────────────────────────
        DragDropQuestionView {
            test: root
        }

        // ── Multiple-choice question ─────────────────────────────────────────
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 8
            visible: (question.type || "gap") === "mc"

            Label {
                Layout.fillWidth: true
                text: question.text || ""
                font.pixelSize: 17
                color: "#2c3e50"
                wrapMode: Text.WordWrap
            }
            Label {
                Layout.fillWidth: true
                text: question.singleAnswer === true ? qsTr("Select the correct answer.") : qsTr("Select all that apply.")
                font.pixelSize: 11
                color: "#95a5a6"
            }

            Repeater {
                model: (question.type || "gap") === "mc" ? (question.options || []) : []
                delegate: ItemDelegate {
                    id: mcOption
                    required property int index
                    required property string modelData
                    Layout.fillWidth: true
                    height: 44
                    enabled: !root.isAnswered
                    readonly property bool isSelected: root.selectedMCIndices.indexOf(mcOption.index) !== -1
                    readonly property bool isCorrectOption:
                        (question.correctIndices || []).indexOf(mcOption.index) !== -1
                    readonly property bool isWrongPick: root.isAnswered && mcOption.isSelected && !mcOption.isCorrectOption
                    contentItem: RowLayout {
                        spacing: 10
                        // Drawn rather than "☑"/"☐"/"◉"/"○" — those
                        // dingbat-block glyphs aren't in every Android font
                        // and can render as a tofu box instead of a
                        // checkbox/radio button. A "singleAnswer" question
                        // (see CreatingRuleSet.qml's "Only one correct
                        // answer" toggle) gets a fully round radio-style
                        // indicator instead of a checkbox — question.
                        // singleAnswer doesn't change once this delegate
                        // exists (a new question rebuilds this Repeater from
                        // scratch), so it's safe to read once here rather
                        // than needing a reactive binding.
                        Rectangle {
                            Layout.leftMargin: 12
                            width: 18; height: 18
                            radius: question.singleAnswer === true ? width / 2 : 3
                            color: mcOption.isSelected ? "#3498db" : "white"
                            border.color: mcOption.isSelected ? "#3498db" : "#95a5a6"
                            border.width: 2
                            Canvas {
                                anchors.fill: parent
                                visible: mcOption.isSelected
                                onPaint: {
                                    var ctx = getContext("2d")
                                    ctx.reset()
                                    if (question.singleAnswer === true) {
                                        ctx.fillStyle = "white"
                                        ctx.beginPath()
                                        ctx.arc(width / 2, height / 2, width * 0.22, 0, 2 * Math.PI)
                                        ctx.fill()
                                        return
                                    }
                                    ctx.strokeStyle = "white"
                                    ctx.lineWidth = 2
                                    ctx.lineCap = "round"
                                    ctx.lineJoin = "round"
                                    ctx.beginPath()
                                    ctx.moveTo(width * 0.22, height * 0.52)
                                    ctx.lineTo(width * 0.42, height * 0.72)
                                    ctx.lineTo(width * 0.78, height * 0.28)
                                    ctx.stroke()
                                }
                            }
                        }
                        Text {
                            Layout.fillWidth: true
                            text: mcOption.modelData
                            color: "#2c3e50"
                            font.pixelSize: 15
                            verticalAlignment: Text.AlignVCenter
                        }
                    }
                    background: Rectangle {
                        radius: 8
                        color: root.isAnswered && mcOption.isCorrectOption ? "#d4efdf"
                            : mcOption.isWrongPick ? "#fadbd8"
                            : mcOption.isSelected ? "#eaf2fb" : "white"
                        border.color: root.isAnswered && mcOption.isCorrectOption ? "#27ae60"
                            : mcOption.isWrongPick ? "#e74c3c"
                            : mcOption.isSelected ? "#3498db" : "#dce1e7"
                        border.width: (mcOption.isSelected || (root.isAnswered && mcOption.isCorrectOption) || mcOption.isWrongPick) ? 2 : 1
                    }
                    onClicked: root.toggleMCOption(mcOption.index)
                }
            }
        }

        // Correct answer(s) shown when wrong.
        Label {
            visible: root.isAnswered && !ruleTestController.lastAnswerCorrect
            Layout.fillWidth: true
            text: (question.type || "gap") === "mc"
                ? qsTr("Correct: ") + (question.correctIndices || [])
                    .map(function(i) { return (question.options || [])[i] })
                    .join(", ")
                // A blank whose correct answer is deliberately empty (see
                // the "\_" marker) would otherwise leave a bare "," in this
                // list — show "—" for it instead, same as the wheel/tile UI.
                : qsTr("Correct: ") + (question.answers || [])
                    .map(function(a) { return a !== "" ? a : "—" })
                    .join(", ")
            color: "#e74c3c"
            font.pixelSize: 14
            wrapMode: Text.WordWrap
        }

        Button {
            visible: !root.isAnswered
            enabled: ((question.type || "gap") !== "mc" || root.selectedMCIndices.length > 0)
                && ((question.type || "gap") !== "combobox" || root.comboSelectionsComplete())
                && (question.type !== "dragdrop" || root.dragdropPlacementsComplete())
            text: qsTr("Submit")
            Layout.fillWidth: true
            background: Rectangle {
                radius: 10
                color: !parent.enabled ? "#a9dfbf" : (parent.pressed ? "#1e8449" : "#27ae60")
            }
            contentItem: Text {
                text: parent.text; color: "white"; font.pixelSize: 15; font.bold: true
                horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
            }
            onClicked: root.submitAnswers()
        }

        // ── Progress bar ─────────────────────────────────────────────────────
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 4
            Label {
                text: qsTr("Correct: %1 / %2")
                    .arg(ruleTestController.correctAnswers)
                    .arg(ruleTestController.totalQuestions)
                font.pixelSize: 12
                color: "#7f8c8d"
            }
            ProgressBar {
                id: progressBar
                Layout.fillWidth: true
                from: 0
                to: ruleTestController.totalQuestions
                value: ruleTestController.correctAnswers
                background: Rectangle { radius: 4; color: "#dce1e7"; implicitHeight: 8 }
                contentItem: Item {
                    implicitHeight: 8
                    clip: true
                    Rectangle {
                        width: progressBar.visualPosition * parent.width
                        height: parent.height
                        radius: 4
                        color: "#27ae60"
                    }
                }
            }
        }

        Item { Layout.fillHeight: true }
    }

    // ── Footer ────────────────────────────────────────────────────────────────
    footer: Rectangle {
        height: 64 + SafeArea.margins.bottom
        color: "#2c3e50"

        Button {
            id: nextButton
            anchors {
                horizontalCenter: parent.horizontalCenter
                top: parent.top; topMargin: (64 - height) / 2
            }
            width: parent.width * 0.7
            height: 44
            text: ruleTestController.testComplete ? qsTr("See Results") : qsTr("Next →")
            enabled: root.isAnswered
            background: Rectangle {
                radius: 22
                color: !nextButton.enabled ? "#4a6070" : (nextButton.pressed ? "#2980b9" : "#3498db")
            }
            contentItem: Text {
                text: nextButton.text
                color: nextButton.enabled ? "white" : "#8fa7b8"
                font.pixelSize: 17; font.bold: true
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
            }
            onClicked: {
                ruleTestController.nextQuestion()
                if (ruleTestController.testComplete)
                    getResults()
            }
        }
    }
}
