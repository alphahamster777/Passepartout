import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import QtQuick.Dialogs
import QtMultimedia
import LanguageHelper
import AppController
import MediaHelper
import FirebaseAiHelper

Page {
    id: page
    signal creatingRecSetCancel()
    signal creatingRecSetSave()
    signal requestCameraCapture(int cardIndex)
    property alias recSetModelRef: recSetModel
    property alias recSetName: topTextField.text
    property int recSetIdx: -1
    property string folderPath: ""
    property int activeCardIndex: -1
    property int selectedCardIndex: 0
    property bool autoMedia: false
    property string currentPlayingPath: ""
    property int recordingCardIndex: -1   // card currently being recorded into
    property int pendingRecordCardIndex: -1  // waiting for mic permission
    property int pendingCameraCardIndex: -1  // waiting for camera permission
    property int langPickerCardIndex: -1     // card whose language is being picked
    property bool langPickerIsFrom: true     // true = word/expr language, false = hint language
    property int langPickerCurrentId: -1    // enum value of the currently selected language
    // Captured from the last card just before it's removed (see the Remove
    // button below), so that removing every word and then adding a new one
    // still starts from the languages that were in use, instead of "+ Add
    // word"'s own recSetModel.count > 0 fallback having nothing left in the
    // model to copy from and resetting to NotSelected.
    property int lastUsedLanguageFrom: LanguageHelper.NotSelected
    property int lastUsedLanguageTo: LanguageHelper.NotSelected
    property bool titleError: false
    property string titleErrorMessage: ""
    property string aiError: ""
    // What the AI generator produced this session (JSON) and for which theme
    // — drives aiContentNotice's "🚩 Report" banner (a Google Play
    // requirement for AI-generated content). Empty until something is
    // generated; only the latest generation is kept.
    property string aiGeneratedContent: ""
    property string aiGeneratedTheme: ""
    readonly property QtObject aiBackend: FirebaseAiHelper
    readonly property bool aiGenerating: page.aiBackend.generating

    // "in 12d 4h" / "in 3h 20m" / "in 45m" / "soon" from an ISO 8601 UTC
    // instant — the quota now resets monthly, so this needs to read
    // sensibly across day-scale gaps too, not just hours/minutes.
    function formatResetTime(isoString) {
        if (!isoString) return ""
        var resetDate = new Date(isoString)
        if (isNaN(resetDate.getTime())) return ""
        var diffMs = resetDate.getTime() - Date.now()
        if (diffMs <= 0) return qsTr("soon")
        var days = Math.floor(diffMs / 86400000)
        var hours = Math.floor((diffMs % 86400000) / 3600000)
        var mins = Math.floor((diffMs % 3600000) / 60000)
        if (days > 0) return qsTr("in %1d %2h").arg(days).arg(hours)
        return hours > 0 ? qsTr("in %1h %2m").arg(hours).arg(mins) : qsTr("in %1m").arg(mins)
    }
    // "card" = languagePickerPopup edits recSetModel[langPickerCardIndex]; "aiFrom"/"aiTo" = it edits the AI dialog's own selection instead.
    property string langPickerTarget: "card"
    // Remembers the last-used word language across sessions (see
    // AppController::lastWordLanguage's own comment — shared with manual,
    // non-AI word entry below); a clean launch reads back its own default
    // of English. Hint language already gets this behavior for free from
    // defaultMeaningLanguage, which also defaults a fresh launch to the
    // interface language.
    property int aiFromLanguageId: AppController.lastWordLanguage
    property int aiToLanguageId: AppController.defaultMeaningLanguage
    readonly property var langEntries: LanguageHelper.sortedLanguageEntries()

    background: Rectangle { color: "#f0f4f8" }

    // ── Audio player ──────────────────────────────────────────────────────────
    MediaPlayer {
        id: audioPlayer
        audioOutput: AudioOutput {}
        onPlaybackStateChanged: {
            if (playbackState === MediaPlayer.StoppedState)
                page.currentPlayingPath = ""
        }
    }

    // ── Audio recorder ────────────────────────────────────────────────────────
    CaptureSession {
        id: recSession
        audioInput: AudioInput { id: recAudioInput }
        recorder: MediaRecorder {
            id: audioRecorder
            onRecorderStateChanged: {
                if (recorderState === MediaRecorder.StoppedState) {
                    var path = audioRecorder.actualLocation.toString()
                    if (path !== "" && page.recordingCardIndex >= 0) {
                        if (!path.startsWith("file://"))
                            path = "file://" + path
                        recSetModel.set(page.recordingCardIndex, { audioPath: path })
                        page.recordingCardIndex = -1
                    }
                }
            }
        }
    }

    function importFromPath(path) {
        var result
        if (path.endsWith(".xml"))
            result = AppController.recSetManager.readSetFromXml(path)
        else
            result = AppController.recSetManager.readSetFromZip(path)
        if (!result || !result.name) return
        topTextField.text = result.name
        recSetModel.clear()
        var wordList = result.words
        for (var i = 0; i < wordList.length; i++)
            recSetModel.append(wordList[i])
        page.selectedCardIndex = Math.max(0, recSetModel.count - 1)
    }

    function startRecording(cardIndex) {
        page.recordingCardIndex = cardIndex
        var dest = MediaHelper.newRecordingPath()
        audioRecorder.outputLocation = "file://" + dest
        audioRecorder.record()
    }

    // Fires off an image fetch for every existing card that has a word but no
    // image yet — used when Auto-fetch is switched on for a set that already
    // has words in it, not just words typed afterward.
    function fetchMissingImagesForAllCards() {
        for (var i = 0; i < recSetModel.count; i++) {
            var w = recSetModel.get(i)
            if (w.expression && w.expression.trim() !== "" && w.imagePath === "")
                MediaHelper.fetchImageUrl(w.expression.trim(), i, w.languageFrom)
        }
    }

    // ── MediaHelper signal handlers ───────────────────────────────────────────
    Connections {
        target: MediaHelper
        function onImageFetched(cardIndex, url) {
            if (cardIndex >= 0 && cardIndex < recSetModel.count)
                recSetModel.set(cardIndex, { imagePath: url })
        }
        function onMicrophonePermissionGranted() {
            if (page.pendingRecordCardIndex >= 0) {
                page.startRecording(page.pendingRecordCardIndex)
                page.pendingRecordCardIndex = -1
            }
        }
        function onCameraPermissionGranted() {
            if (page.pendingCameraCardIndex >= 0) {
                page.requestCameraCapture(page.pendingCameraCardIndex)
                page.pendingCameraCardIndex = -1
            }
        }
    }

    // ── AI backend signal handlers ─────────────────────────────────────────────
    Connections {
        target: page.aiBackend
        function onWordSetGenerated(words) {
            // Replace the single blank starter card, if nothing else was typed.
            if (recSetModel.count === 1) {
                var only = recSetModel.get(0)
                if (only.expression === "" && only.hint === "")
                    recSetModel.remove(0)
            }
            for (var i = 0; i < words.length; i++)
                recSetModel.append(words[i])
            page.aiGeneratedTheme = aiGeneratorPopup.themeText.trim()
            page.aiGeneratedContent = JSON.stringify(words)
            if (topTextField.text.trim() === "")
                topTextField.text = aiGeneratorPopup.themeText.trim()
            if (page.autoMedia)
                page.fetchMissingImagesForAllCards()
            page.selectedCardIndex = Math.max(0, recSetModel.count - 1)
            page.aiError = ""
            aiGeneratorPopup.close()
        }
        function onGenerationFailed(error) {
            page.aiError = error
        }
    }

    // ── File dialogs ──────────────────────────────────────────────────────────
    FileDialog {
        id: imagePickerDialog
        title: qsTr("Select Image")
        nameFilters: ["Images (*.jpg *.jpeg *.png *.gif *.bmp *.webp)"]
        onAccepted: {
            if (page.activeCardIndex >= 0)
                recSetModel.set(page.activeCardIndex, { imagePath: selectedFile.toString() })
        }
    }

    FileDialog {
        id: audioPickerDialog
        title: qsTr("Select Audio")
        nameFilters: ["Audio (*.mp3 *.ogg *.wav *.m4a *.aac *.flac *.opus)"]
        onAccepted: {
            if (page.activeCardIndex >= 0)
                recSetModel.set(page.activeCardIndex, { audioPath: selectedFile.toString() })
        }
    }

    FileDialog {
        id: importDialog
        title: qsTr("Import Word Set")
        nameFilters: ["Passepartout Set (*.ppset)", "XML files (*.xml)", "All files (*)"]
        onAccepted: page.importFromPath(selectedFile.toString())
    }

    // ── Language picker popup ─────────────────────────────────────────────────
    LanguagePickerPopup {
        id: languagePickerPopup
        title: page.langPickerIsFrom ? qsTr("Word Language") : qsTr("Hint Language")
        entries: page.langEntries
        currentId: page.langPickerCurrentId
        onLanguagePicked: (languageId) => {
            if (page.langPickerTarget === "aiFrom") {
                page.aiFromLanguageId = languageId
                AppController.lastWordLanguage = languageId
            } else if (page.langPickerTarget === "aiTo") {
                page.aiToLanguageId = languageId
                AppController.defaultMeaningLanguage = languageId
            } else {
                var cardIdx = page.langPickerCardIndex
                if (cardIdx >= 0) {
                    if (page.langPickerIsFrom) {
                        recSetModel.set(cardIdx, { languageFrom: languageId })
                        // Same "only a brand-new set" rule as the
                        // hint language below.
                        if (page.recSetIdx === -1)
                            AppController.lastWordLanguage = languageId
                    } else {
                        recSetModel.set(cardIdx, { languageTo: languageId })
                        // Only a brand-new set's hint language sticks as the
                        // new default for future sets — changing it while
                        // editing an existing set is just editing that set.
                        if (page.recSetIdx === -1)
                            AppController.defaultMeaningLanguage = languageId
                    }
                }
            }
        }
    }

    // ── AI generator popup ───────────────────────────────────────────────────
    AiGeneratorPopup {
        id: aiGeneratorPopup
        title: qsTr("✨ AI Word Set Generator")
        themeCaption: qsTr("🎯 Theme")
        themePlaceholder: qsTr("Describe the set you want — e.g. \"kitchen items you'd find in a French household\" or \"business travel phrases for a conference\"…")
        remaining: FirebaseAiHelper.remaining
        monthlyLimit: FirebaseAiHelper.monthlyLimit
        resetText: page.formatResetTime(FirebaseAiHelper.resetAt)
        errorText: page.aiError
        generating: page.aiGenerating
        safeTop: page.SafeArea.margins.top
        safeBottom: page.SafeArea.margins.bottom
        // Closing while a request is in flight (Cancel, Escape, the Android
        // back gesture) must abort it — otherwise the dialog just
        // disappears while Gemini keeps "generating" forever in the background,
        // and reopening it shows a stuck, unresponsive Generate button.
        onClosed: if (page.aiGenerating) page.aiBackend.cancelGeneration()
        onOpened: FirebaseAiHelper.refreshQuota()
        onGenerateRequested: (theme) => {
            page.aiError = ""
            page.aiBackend.generateWordSet(theme, page.aiFromLanguageId,
                                            page.aiToLanguageId, aiCountSpin.value)
        }

        RowLayout {
            width: parent.width
            spacing: 10
            AiLanguageField {
                caption: "🗣️ " + qsTr("Word language")
                languageId: page.aiFromLanguageId
                onClicked: {
                    page.langPickerTarget = "aiFrom"
                    page.langPickerIsFrom = true
                    page.langPickerCurrentId = page.aiFromLanguageId
                    languagePickerPopup.open()
                }
            }
            AiLanguageField {
                caption: "💡 " + qsTr("Hint language")
                languageId: page.aiToLanguageId
                onClicked: {
                    page.langPickerTarget = "aiTo"
                    page.langPickerIsFrom = false
                    page.langPickerCurrentId = page.aiToLanguageId
                    languagePickerPopup.open()
                }
            }
        }

        AiCountSpin {
            id: aiCountSpin
            label: qsTr("🔢 Number of words")
            from: 1
            value: AppController.aiWordSetWordCount
            // Not valueChanged — that would also fire (and persist) while
            // the value binding above is just settling to its initial read.
            onValueModified: AppController.aiWordSetWordCount = value
        }
    }

    // ── Header ────────────────────────────────────────────────────────────────
    header: ToolBar {
        height: 56 + SafeArea.margins.top
        background: Rectangle { color: "#2c3e50" }

        RowLayout {
            anchors {
                left: parent.left; right: parent.right; bottom: parent.bottom
                leftMargin: 8; rightMargin: 8
            }
            height: 56
            spacing: 4

            Button {
                implicitWidth: 76
                implicitHeight: 36
                text: qsTr("✨ AI")
                background: Rectangle {
                    radius: 8
                    color: parent.pressed ? "#7d3c98" : "#9b59b6"
                }
                contentItem: Text {
                    text: parent.text
                    color: "white"
                    font.pixelSize: 13
                    font.bold: true
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
                onClicked: {
                    page.aiError = ""
                    aiGeneratorPopup.open()
                }
            }

            Label {
                Layout.fillWidth: true
                text: page.recSetIdx === -1 ? qsTr("New Word Set") : qsTr("Edit Word Set")
                font.pixelSize: 18
                font.bold: true
                color: "white"
                horizontalAlignment: Text.AlignHCenter
            }

            Button {
                implicitWidth: 76
                implicitHeight: 36
                text: qsTr("Import")
                background: Rectangle {
                    radius: 8
                    color: parent.pressed ? "#1a6ca8" : "#3498db"
                }
                contentItem: Text {
                    text: parent.text
                    color: "white"
                    font.pixelSize: 13
                    font.bold: true
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
                onClicked: importDialog.open()
            }
        }
    }

    // ── Body ──────────────────────────────────────────────────────────────────
    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 12
        spacing: 10

        TextField {
            id: topTextField
            Layout.fillWidth: true
            Layout.topMargin: 10
            font.pixelSize: 17
            placeholderText: qsTr("Set title…")
            // Default Material Outlined container, so the floating
            // placeholder sits in a gap on the border instead of the border
            // running through it. Same as CreatingRuleSet.qml's title field.
            Material.accent: page.titleError ? "#e74c3c" : "#3498db"
            onTextChanged: page.titleError = false
        }

        Label {
            visible: page.titleError && page.titleErrorMessage !== ""
            text: page.titleErrorMessage
            color: "#e74c3c"
            font.pixelSize: 11
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }

        // ── Auto-fetch toggle ─────────────────────────────────────────────────
        Rectangle {
            Layout.fillWidth: true
            height: 42
            radius: 8
            color: "white"
            border.color: "#dce1e7"

            RowLayout {
                anchors { fill: parent; leftMargin: 12; rightMargin: 12 }
                spacing: 10

                Label {
                    text: qsTr("Auto-fetch images")
                    font.pixelSize: 13
                    color: "#2c3e50"
                    Layout.fillWidth: true
                }

                Switch {
                    id: autoMediaSwitch
                    checked: page.autoMedia
                    onCheckedChanged: {
                        page.autoMedia = checked
                        if (checked)
                            page.fetchMissingImagesForAllCards()
                    }
                }
            }
        }

        AiContentNotice {
            id: aiContentNotice
            Layout.fillWidth: true
            kind: "wordSet"
            theme: page.aiGeneratedTheme
            content: page.aiGeneratedContent
        }

        ScrollView {
            id: scrollView
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true

            ColumnLayout {
                id: rowsColumn
                width: scrollView.width
                height: implicitHeight
                spacing: 10

                ListModel { id: recSetModel }

                Repeater {
                    model: recSetModel
                    delegate: Rectangle {
                        id: cardRect
                        Layout.fillWidth: true
                        width: rowsColumn.width
                        Layout.preferredHeight: cardColumn.implicitHeight + 24
                        implicitHeight: cardColumn.implicitHeight + 24

                        radius: 10
                        color: "white"
                        border.color: page.selectedCardIndex === index ? "#3498db" : "#dce1e7"
                        border.width: page.selectedCardIndex === index ? 2 : 1

                        // Blue top accent bar
                        Rectangle {
                            width: parent.width; height: 3
                            radius: 10
                            color: "#3498db"
                            anchors.top: parent.top
                        }

                        ColumnLayout {
                            id: cardColumn
                            anchors { left: parent.left; right: parent.right; top: parent.top; margins: 12 }
                            spacing: 10

                            // ── Card header: word number + tap-to-select ──────
                            Rectangle {
                                Layout.fillWidth: true
                                height: 24
                                color: "transparent"

                                RowLayout {
                                    anchors.fill: parent
                                    Label {
                                        text: qsTr("Word") + " " + (index + 1)
                                        font.pixelSize: 11
                                        color: "#95a5a6"
                                        Layout.fillWidth: true
                                    }
                                    Label {
                                        visible: page.selectedCardIndex === index
                                        text: qsTr("selected")
                                        font.pixelSize: 10
                                        color: "#3498db"
                                    }
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    onClicked: page.selectedCardIndex = index
                                }
                            }

                            // ── Word / Term ───────────────────────────────────
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 6
                                Label {
                                    text: qsTr("Word / Term")
                                    font.pixelSize: 12
                                    font.bold: true
                                    color: "#2c3e50"
                                    Layout.fillWidth: true
                                }
                                Rectangle {
                                    implicitWidth: 138; implicitHeight: 30
                                    radius: 6
                                    color: "#f0f4f8"
                                    border.color: "#dce1e7"; border.width: 1
                                    RowLayout {
                                        anchors { fill: parent; leftMargin: 8; rightMargin: 6 }
                                        spacing: 2
                                        Label {
                                            Layout.fillWidth: true
                                            text: languageFrom >= 0 ? LanguageHelper.displayName(languageFrom)
                                                                    : qsTr("Not selected")
                                            font.pixelSize: 11; color: "#2c3e50"
                                            elide: Text.ElideRight
                                            verticalAlignment: Text.AlignVCenter
                                        }
                                        // Label { text: "▾"; font.pixelSize: 10; color: "#7f8c8d" }
                                    }
                                    MouseArea {
                                        anchors.fill: parent
                                        onClicked: {
                                            page.langPickerTarget = "card"
                                            page.langPickerCardIndex = index
                                            page.langPickerIsFrom = true
                                            page.langPickerCurrentId = languageFrom
                                            languagePickerPopup.open()
                                        }
                                    }
                                }
                            }
                            TextField {
                                id: exprField
                                Layout.fillWidth: true
                                placeholderText: qsTr("Enter word...")
                                text: expression
                                font.pixelSize: 15
                                background: Rectangle {
                                    radius: 6; color: "#f7f9fb"
                                    border.color: exprField.activeFocus ? "#3498db" : "#e0e6ed"
                                }
                                leftPadding: 10
                                onActiveFocusChanged: if (activeFocus) page.selectedCardIndex = index
                                onEditingFinished: {
                                    recSetModel.set(index, { expression: exprField.text })
                                    if (page.autoMedia && exprField.text.trim() !== "" && imagePath === "")
                                        MediaHelper.fetchImageUrl(exprField.text.trim(), index, languageFrom)
                                }
                            }

                            // ── Hint / meaning ──────────────────────────
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 6
                                Label {
                                    text: qsTr("Hint / meaning")
                                    font.pixelSize: 12
                                    font.bold: true
                                    color: "#2c3e50"
                                    Layout.fillWidth: true
                                }
                                Rectangle {
                                    implicitWidth: 138; implicitHeight: 30
                                    radius: 6
                                    color: "#f0f4f8"
                                    border.color: "#dce1e7"; border.width: 1
                                    RowLayout {
                                        anchors { fill: parent; leftMargin: 8; rightMargin: 6 }
                                        spacing: 2
                                        Label {
                                            Layout.fillWidth: true
                                            text: languageTo >= 0 ? LanguageHelper.displayName(languageTo)
                                                                  : qsTr("Not selected")
                                            font.pixelSize: 11; color: "#2c3e50"
                                            elide: Text.ElideRight
                                            verticalAlignment: Text.AlignVCenter
                                        }
                                        // Label { text: "▾"; font.pixelSize: 10; color: "#7f8c8d" }
                                    }
                                    MouseArea {
                                        anchors.fill: parent
                                        onClicked: {
                                            page.langPickerTarget = "card"
                                            page.langPickerCardIndex = index
                                            page.langPickerIsFrom = false
                                            page.langPickerCurrentId = languageTo
                                            languagePickerPopup.open()
                                        }
                                    }
                                }
                            }
                            TextField {
                                id: hintField
                                Layout.fillWidth: true
                                placeholderText: qsTr("Hint, definition...")
                                text: hint
                                font.pixelSize: 15
                                background: Rectangle {
                                    radius: 6; color: "#f7f9fb"
                                    border.color: hintField.activeFocus ? "#3498db" : "#e0e6ed"
                                }
                                leftPadding: 10
                                onActiveFocusChanged: if (activeFocus) page.selectedCardIndex = index
                                onEditingFinished: recSetModel.set(index, { hint: hintField.text })
                            }

                            // ── Example usage ────────────────────────────────
                            Label {
                                text: qsTr("Example usage")
                                font.pixelSize: 12
                                font.bold: true
                                color: "#2c3e50"
                            }
                            TextField {
                                id: exampleUsageField
                                Layout.fillWidth: true
                                placeholderText: qsTr("Example sentence using the word...")
                                text: exampleUsage
                                font.pixelSize: 15
                                background: Rectangle {
                                    radius: 6; color: "#f7f9fb"
                                    border.color: exampleUsageField.activeFocus ? "#3498db" : "#e0e6ed"
                                }
                                leftPadding: 10
                                onActiveFocusChanged: if (activeFocus) page.selectedCardIndex = index
                                onEditingFinished: recSetModel.set(index, { exampleUsage: exampleUsageField.text })
                            }

                            // ── Image preview — height adapts to aspect ratio ──
                            Image {
                                id: imagePreview
                                visible: imagePath !== ""
                                source: imagePath
                                Layout.fillWidth: true
                                Layout.preferredHeight: (sourceSize.width > 0 && cardColumn.width > 0)
                                    ? Math.min(cardColumn.width * sourceSize.height / sourceSize.width, 260)
                                    : 0
                                fillMode: Image.PreserveAspectFit
                            }

                            // ── Image & Audio boxes ───────────────────────────
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8

                                // Image box
                                Rectangle {
                                    Layout.fillWidth: true
                                    height: 96
                                    radius: 8
                                    color: "#f7f9fb"
                                    border.color: "#c8d6e5"
                                    border.width: 1

                                    MouseArea {
                                        anchors.fill: parent
                                        onClicked: {
                                            page.selectedCardIndex = index
                                            page.activeCardIndex   = index
                                            imagePickerDialog.open()
                                        }
                                    }

                                    ColumnLayout {
                                        anchors.fill: parent
                                        anchors.margins: 8
                                        spacing: 4

                                        Label {
                                            text: imagePath !== "" ? qsTr("Change image") : qsTr("Add image")
                                            font.pixelSize: 11
                                            color: imagePath !== "" ? "#27ae60" : "#95a5a6"
                                            Layout.fillWidth: true
                                            horizontalAlignment: Text.AlignHCenter
                                        }

                                        RowLayout {
                                            Layout.fillWidth: true
                                            spacing: 4

                                            // Auto-fetch button
                                            Button {
                                                visible: imagePath === "" && page.autoMedia && exprField.text.trim() !== ""
                                                Layout.fillWidth: true
                                                implicitHeight: 38
                                                text: qsTr("Fetch")
                                                font.pixelSize: 10
                                                background: Rectangle {
                                                    radius: 19
                                                    color: parent.pressed ? "#2980b9" : "#3498db"
                                                }
                                                contentItem: Item {
                                                    anchors.fill: parent
                                                    Text {
                                                        anchors.centerIn: parent
                                                        text: parent.parent.text
                                                        color: "white"
                                                        font.pixelSize: 10
                                                    }
                                                }
                                                onClicked: {
                                                    page.activeCardIndex = index
                                                    MediaHelper.fetchImageUrl(exprField.text.trim(), index, languageFrom)
                                                }
                                            }

                                            // Camera button
                                            Button {
                                                Layout.fillWidth: true
                                                implicitHeight: 38
                                                text: qsTr("Camera")
                                                font.pixelSize: 10
                                                background: Rectangle {
                                                    radius: 19
                                                    color: parent.pressed ? "#7f5b00" : "#f39c12"
                                                }
                                                contentItem: Item {
                                                    anchors.fill: parent
                                                    Text {
                                                        anchors.centerIn: parent
                                                        text: parent.parent.text
                                                        color: "white"
                                                        font.pixelSize: 10
                                                    }
                                                }
                                                onClicked: {
                                                    page.activeCardIndex = index
                                                    if (MediaHelper.hasCameraPermission()) {
                                                        page.requestCameraCapture(index)
                                                    } else {
                                                        page.pendingCameraCardIndex = index
                                                        MediaHelper.requestCameraPermission()
                                                    }
                                                }
                                            }
                                        }
                                    }

                                    // Remove image button
                                    Rectangle {
                                        visible: imagePath !== ""
                                        width: 24; height: 24
                                        radius: 12
                                        color: "#e74c3c"
                                        anchors { top: parent.top; right: parent.right; margins: 4 }
                                        Text {
                                            text: "x"; color: "white"; font.pixelSize: 14; font.bold: true
                                            anchors.centerIn: parent
                                            horizontalAlignment: Text.AlignHCenter
                                            verticalAlignment: Text.AlignVCenter
                                        }
                                        MouseArea {
                                            anchors.fill: parent
                                            onClicked: recSetModel.set(index, { imagePath: "" })
                                        }
                                    }
                                }

                                // Audio box
                                Rectangle {
                                    Layout.fillWidth: true
                                    height: 96
                                    radius: 8
                                    color: "#f7f9fb"
                                    border.color: "#c8d6e5"
                                    border.width: 1

                                    MouseArea {
                                        anchors.fill: parent
                                        onClicked: {
                                            page.selectedCardIndex = index
                                            page.activeCardIndex   = index
                                            audioPickerDialog.open()
                                        }
                                    }

                                    ColumnLayout {
                                        anchors.fill: parent
                                        anchors.margins: 8
                                        spacing: 4

                                        Label {
                                            text: {
                                                if (audioPath === "") return qsTr("Add audio")
                                                var parts = audioPath.split("/")
                                                var name = parts[parts.length - 1]
                                                return name.length > 16 ? name.substring(0, 14) + "…" : name
                                            }
                                            font.pixelSize: 11
                                            color: audioPath !== "" ? "#27ae60" : "#95a5a6"
                                            Layout.fillWidth: true
                                            horizontalAlignment: Text.AlignHCenter
                                            wrapMode: Text.NoWrap
                                        }

                                        // One 32px slot — Play or TTS+Rec, never both
                                        Item {
                                            Layout.fillWidth: true
                                            implicitHeight: 38

                                            // Play / Stop (when audio file exists)
                                            Button {
                                                visible: audioPath !== ""
                                                anchors.fill: parent

                                                readonly property bool isPlaying:
                                                    audioPlayer.playbackState === MediaPlayer.PlayingState &&
                                                    page.currentPlayingPath === audioPath

                                                text: isPlaying ? qsTr("■ Stop") : qsTr("▶ Play")
                                                font.pixelSize: 10

                                                background: Rectangle {
                                                    radius: 19
                                                    color: parent.isPlaying
                                                        ? (parent.pressed ? "#c0392b" : "#e74c3c")
                                                        : (parent.pressed ? "#1a6ca8" : "#3498db")
                                                }
                                                contentItem: Item {
                                                    anchors.fill: parent
                                                    Text {
                                                        anchors.centerIn: parent
                                                        text: parent.parent.text
                                                        color: "white"
                                                        font.pixelSize: 10
                                                    }
                                                }
                                                onClicked: {
                                                    if (isPlaying) {
                                                        audioPlayer.stop()
                                                        page.currentPlayingPath = ""
                                                    } else {
                                                        audioPlayer.stop()
                                                        page.currentPlayingPath = audioPath
                                                        audioPlayer.source = audioPath
                                                        audioPlayer.play()
                                                    }
                                                }
                                            }

                                            // TTS + Rec (when no audio file)
                                            RowLayout {
                                                visible: audioPath === ""
                                                anchors.fill: parent
                                                spacing: 6

                                                // TTS preview
                                                Button {
                                                    visible: exprField.text.trim() !== ""
                                                    Layout.fillWidth: true
                                                    implicitHeight: 38

                                                    readonly property bool isSpeakingThis:
                                                        MediaHelper.speaking &&
                                                        page.currentPlayingPath === ("tts://" + expression)

                                                    text: isSpeakingThis ? qsTr("■") : qsTr("▶ TTS")
                                                    font.pixelSize: 10

                                                    background: Rectangle {
                                                        radius: 19
                                                        color: parent.isSpeakingThis
                                                            ? (parent.pressed ? "#c0392b" : "#e74c3c")
                                                            : (parent.pressed ? "#7f5b00" : "#f39c12")
                                                    }
                                                    contentItem: Item {
                                                        anchors.fill: parent
                                                        Text {
                                                            anchors.centerIn: parent
                                                            text: parent.parent.text
                                                            color: "white"
                                                            font.pixelSize: 10
                                                        }
                                                    }
                                                    onClicked: {
                                                        var key = "tts://" + expression
                                                        if (isSpeakingThis) {
                                                            MediaHelper.stopSpeaking()
                                                            page.currentPlayingPath = ""
                                                        } else {
                                                            MediaHelper.stopSpeaking()
                                                            audioPlayer.stop()
                                                            page.currentPlayingPath = key
                                                            MediaHelper.speak(exprField.text.trim(), languageFrom)
                                                        }
                                                    }
                                                }

                                                // Microphone record button
                                                Button {
                                                    Layout.fillWidth: true
                                                    implicitHeight: 38

                                                    readonly property bool isRecordingThis:
                                                        audioRecorder.recorderState === MediaRecorder.RecordingState &&
                                                        page.recordingCardIndex === index

                                                    text: isRecordingThis ? qsTr("⬛ Stop") : qsTr("● Rec")
                                                    font.pixelSize: 10

                                                    background: Rectangle {
                                                        radius: 19
                                                        color: parent.isRecordingThis
                                                            ? (parent.pressed ? "#c0392b" : "#e74c3c")
                                                            : (parent.pressed ? "#1a3a00" : "#27ae60")
                                                    }
                                                    contentItem: Item {
                                                        anchors.fill: parent
                                                        Text {
                                                            anchors.centerIn: parent
                                                            text: parent.parent.text
                                                            color: "white"
                                                            font.pixelSize: 10
                                                        }
                                                    }
                                                    onClicked: {
                                                        if (isRecordingThis) {
                                                            audioRecorder.stop()
                                                        } else {
                                                            if (audioRecorder.recorderState === MediaRecorder.RecordingState)
                                                                audioRecorder.stop()
                                                            if (MediaHelper.hasMicrophonePermission()) {
                                                                page.startRecording(index)
                                                            } else {
                                                                page.pendingRecordCardIndex = index
                                                                MediaHelper.requestMicrophonePermission()
                                                            }
                                                        }
                                                    }
                                                }
                                            }
                                        }
                                    }

                                    // Remove audio
                                    Rectangle {
                                        visible: audioPath !== ""
                                        width: 24; height: 24
                                        radius: 12
                                        color: "#e74c3c"
                                        anchors { top: parent.top; right: parent.right; margins: 4 }
                                        Text {
                                            text: "x"; color: "white"; font.pixelSize: 14; font.bold: true
                                            anchors.centerIn: parent
                                            horizontalAlignment: Text.AlignHCenter
                                            verticalAlignment: Text.AlignVCenter
                                        }
                                        MouseArea {
                                            anchors.fill: parent
                                            onClicked: {
                                                if (page.currentPlayingPath === audioPath)
                                                    audioPlayer.stop()
                                                recSetModel.set(index, { audioPath: "" })
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }

            Component.onCompleted: {
                recSetModel.append({
                    // Same "last used, else English" / "last used, else
                    // interface language" split as the AI dialog's own
                    // defaults — this row only survives for a genuinely new
                    // set; editing an existing one clears and reloads this
                    // model right after (see Main.qml's onEditRecSet).
                    languageFrom: AppController.lastWordLanguage,
                    languageTo:   AppController.defaultMeaningLanguage,
                    expression: "", hint: "", audioPath: "", imagePath: "", exampleUsage: ""
                })
                page.selectedCardIndex = 0
            }
        }

        // ── Add / Remove ──────────────────────────────────────────────────────
        RowLayout {
            spacing: 8

            Button {
                text: qsTr("+ Add word")
                Layout.fillWidth: true
                background: Rectangle { radius: 8; color: parent.pressed ? "#2980b9" : "#3498db" }
                contentItem: Text {
                    text: parent.text; color: "white"; font: parent.font
                    horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
                }
                onClicked: {
                    // Falls back to whatever the set's words used last, if
                    // none remain right now to copy from directly (see
                    // lastUsedLanguageFrom/To's own comment above).
                    var lastLangFrom = page.lastUsedLanguageFrom
                    var lastLangTo   = page.lastUsedLanguageTo
                    if (recSetModel.count > 0) {
                        var last = recSetModel.get(recSetModel.count - 1)
                        lastLangFrom = last.languageFrom
                        lastLangTo   = last.languageTo
                    }
                    recSetModel.append({
                        languageFrom: lastLangFrom,
                        languageTo:   lastLangTo,
                        expression: "", hint: "", audioPath: "", imagePath: "", exampleUsage: ""
                    })
                    page.selectedCardIndex = recSetModel.count - 1
                }
            }

            Button {
                text: qsTr("Remove")
                enabled: recSetModel.count > 0
                Layout.fillWidth: true
                background: Rectangle {
                    radius: 8
                    color: parent.enabled ? (parent.pressed ? "#c0392b" : "#e74c3c") : "#bbb"
                }
                contentItem: Text {
                    text: parent.text; color: "white"; font: parent.font
                    horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
                }
                onClicked: {
                    var idx = page.selectedCardIndex
                    if (idx >= 0 && idx < recSetModel.count) {
                        var removed = recSetModel.get(idx)
                        if (page.currentPlayingPath !== "" &&
                                removed.audioPath === page.currentPlayingPath)
                            audioPlayer.stop()
                        // Remember this pair before the model can go empty —
                        // see lastUsedLanguageFrom/To's own comment above.
                        if (recSetModel.count === 1) {
                            page.lastUsedLanguageFrom = removed.languageFrom
                            page.lastUsedLanguageTo   = removed.languageTo
                        }
                        recSetModel.remove(idx)
                        page.selectedCardIndex = Math.min(idx, recSetModel.count - 1)
                    }
                }
            }
        }
    }

    // ── Footer ────────────────────────────────────────────────────────────────
    footer: Rectangle {
        height: footerRow.implicitHeight + 24 + SafeArea.margins.bottom
        color: "#2c3e50"

        RowLayout {
            id: footerRow
            anchors {
                left: parent.left; right: parent.right; top: parent.top
                leftMargin: 16; rightMargin: 16; topMargin: 12
            }
            spacing: 12

            Button {
                text: qsTr("Save")
                Layout.fillWidth: true
                background: Rectangle { radius: 8; color: parent.pressed ? "#1e8449" : "#27ae60" }
                contentItem: Text {
                    text: parent.text; color: "white"; font.pixelSize: 16; font.bold: true
                    horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
                }
                onClicked: {
                    if (topTextField.text.trim() === "") {
                        page.titleErrorMessage = qsTr("Title is required")
                        page.titleError = true
                    } else {
                        creatingRecSetSave()
                    }
                }
            }

            Button {
                text: qsTr("Cancel")
                Layout.fillWidth: true
                background: Rectangle { radius: 8; color: parent.pressed ? "#555" : "#7f8c8d" }
                contentItem: Text {
                    text: parent.text; color: "white"; font.pixelSize: 16
                    horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
                }
                onClicked: creatingRecSetCancel()
            }
        }
    }
}
