import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// Shared frame of the "✨ AI ... Generator" popups in CreatingRecSet.qml and
// CreatingRuleSet.qml: header, quota line, AI disclaimer, theme field, error
// and busy rows, and the Cancel/Generate footer. Each caller adds its own
// fields (languages, counts) as children, which land between the theme
// field and the error row, and handles generateRequested(theme) itself.
//
// Strings shared by both popups are looked up under the "CreatingRecSet"
// context they were translated in before this was pulled out of it, so the
// existing .ts entries keep applying.
Popup {
    id: popup

    property string title
    property string themeCaption
    property string themePlaceholder
    readonly property alias themeText: themeField.text
    // Quota line — hidden while remaining is negative (not fetched yet).
    property int remaining: -1
    property int monthlyLimit: 0
    property string resetText
    property string errorText
    property bool generating: false
    // Extra condition on top of "not generating and a theme was entered".
    property bool canGenerate: true
    // The enclosing page's SafeArea margins — read there, not from this
    // Popup itself: positioning an item from its own SafeArea is a binding
    // loop (see Qt's SafeArea docs).
    property real safeTop: 0
    property real safeBottom: 0
    default property alias formContent: callerFields.data

    signal generateRequested(string theme)

    readonly property bool keyboardUp: Qt.inputMethod.visible
    readonly property real overlayHeight: Overlay.overlay ? Overlay.overlay.height : 640
    readonly property real safeOverlayHeight: overlayHeight - safeTop - safeBottom
    readonly property real visibleAreaHeight: keyboardUp ? safeOverlayHeight * 0.55 : safeOverlayHeight * 0.92

    // Popup supports only this one anchor line — no verticalCenterOffset
    // (assigning one crashed the app at load), so it centers on the whole
    // overlay; the height cap (visibleAreaHeight, built from the safe area)
    // is what keeps it clear of system chrome.
    anchors.centerIn: Overlay.overlay
    width: Math.min(parent.width - 32, 380)
    // Off the inner Column's implicitHeight rather than this Popup's own
    // (derived indirectly through the ScrollView), which didn't propagate
    // reliably and let the dialog grow taller than the screen. The footer
    // sits outside the ScrollView so it's always on screen.
    height: Math.min(popupColumn.implicitHeight + footer.implicitHeight, visibleAreaHeight)
    padding: 0
    modal: true
    // No automatic close: a scroll/drag starting inside the ScrollView (e.g.
    // reaching Generate past the keyboard) got misread as an outside tap and
    // threw away what the creator had typed. Back/Escape is handled app-wide
    // by PopupBackHandler (popupBackHandler.h): the first press while the
    // keyboard is up only hides the keyboard, the next one closes this.
    closePolicy: Popup.NoAutoClose
    focus: true

    // While the keyboard is up, centering would put the popup right behind
    // it — pin it near the top instead. A Binding (rather than a "y:" next
    // to anchors.centerIn) cleanly restores the centered position the moment
    // the keyboard goes back down.
    Binding {
        target: popup
        property: "y"
        value: popup.safeTop + 16
        when: popup.keyboardUp
    }

    background: Rectangle {
        radius: 18
        color: "white"
        layer.enabled: true
        border.color: "#e7d5ef"
        border.width: 1
    }

    // The busy and error rows sit at the end of the form, which on a short
    // screen is below the fold — scroll them into view when they appear.
    function scrollToEnd() {
        var flick = scrollView.contentItem as Flickable
        flick.contentY = Math.max(0, flick.contentHeight - flick.height)
    }
    // Waits a moment for the Column to lay the new row out first.
    Timer { id: scrollToEndTimer; interval: 50; onTriggered: popup.scrollToEnd() }
    onGeneratingChanged: if (generating) scrollToEndTimer.restart()
    onErrorTextChanged: if (errorText !== "") scrollToEndTimer.restart()

    contentItem: ColumnLayout {
        spacing: 0

        ScrollView {
            id: scrollView
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: availableWidth
            // ScrollView doesn't measure a positioner child's extent on its own;
            // without this nothing scrolled and the footer overflowed off-screen.
            contentHeight: popupColumn.implicitHeight

            Column {
                id: popupColumn
                width: scrollView.availableWidth

                // ── Gradient header ──────────────────────────────────────────────
                Rectangle {
                    width: parent.width
                    height: 68
                    radius: 18
                    gradient: Gradient {
                        GradientStop { position: 0.0; color: "#a55cc2" }
                        GradientStop { position: 1.0; color: "#8e44ad" }
                    }
                    Rectangle {
                        anchors { bottom: parent.bottom; left: parent.left; right: parent.right }
                        height: 18; color: "#8e44ad"
                    }
                    Column {
                        anchors.centerIn: parent
                        spacing: 2
                        Label {
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: popup.title
                            font.pixelSize: 17; font.bold: true; color: "white"
                        }
                        Label {
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: qsTranslate("CreatingRecSet", "Powered by Gemini")
                            font.pixelSize: 10; color: "#f3e5f9"
                        }
                    }
                }

                Item {
                    width: parent.width
                    implicitHeight: formColumn.implicitHeight + 36
                    height: implicitHeight

                    Column {
                        id: formColumn
                        anchors { left: parent.left; right: parent.right; top: parent.top; margins: 18 }
                        spacing: 12

                        Label {
                            width: parent.width
                            visible: popup.remaining >= 0
                            text: "🎟️ " + qsTranslate("CreatingRecSet", "%1 of %2 generations left this month — resets %3")
                                  .arg(popup.remaining)
                                  .arg(popup.monthlyLimit)
                                  .arg(popup.resetText)
                            font.pixelSize: 11
                            color: "#7f8c8d"
                            wrapMode: Text.WordWrap
                        }

                        Label {
                            width: parent.width
                            text: qsTranslate("CreatingRecSet", "AI can make mistakes. Only content suitable for all ages is generated — use 🚩 Report to flag anything inappropriate.")
                            font.pixelSize: 11
                            color: "#7f8c8d"
                            wrapMode: Text.WordWrap
                        }

                        Label {
                            width: parent.width
                            text: popup.themeCaption
                            font.pixelSize: 12; font.bold: true; color: "#2c3e50"
                        }
                        Rectangle {
                            width: parent.width
                            height: 88
                            radius: 10
                            color: "#faf6fc"
                            border.color: themeField.activeFocus ? "#9b59b6" : "#e7d5ef"
                            border.width: themeField.activeFocus ? 2 : 1

                            ScrollView {
                                anchors.fill: parent
                                anchors.margins: 6
                                clip: true
                                TextArea {
                                    id: themeField
                                    // TextArea has no maximumLength property (unlike
                                    // TextField) — enforce the cap manually. This is a
                                    // UX nicety only; the Cloud Function is what
                                    // actually enforces it (MAX_THEME_LENGTH).
                                    readonly property int maxLength: 200
                                    placeholderText: popup.themePlaceholder
                                    font.pixelSize: 14
                                    color: "#2c3e50"
                                    wrapMode: TextArea.Wrap
                                    selectByMouse: true
                                    background: null
                                    onTextChanged: if (text.length > maxLength) text = text.substring(0, maxLength)
                                }
                            }
                        }
                        Label {
                            width: parent.width
                            horizontalAlignment: Text.AlignRight
                            text: qsTranslate("CreatingRecSet", "%1/%2").arg(themeField.text.length).arg(themeField.maxLength)
                            font.pixelSize: 10
                            color: themeField.text.length >= themeField.maxLength ? "#e74c3c" : "#b8a9c2"
                        }

                        // The caller's own fields (formContent).
                        Column {
                            id: callerFields
                            width: parent.width
                            spacing: 12
                        }

                        Label {
                            width: parent.width
                            visible: popup.errorText !== ""
                            text: "⚠ " + popup.errorText
                            color: "#e74c3c"
                            font.pixelSize: 11
                            wrapMode: Text.WordWrap
                        }

                        RowLayout {
                            width: parent.width
                            visible: popup.generating
                            spacing: 8
                            BusyIndicator {
                                running: popup.generating
                                implicitWidth: 22; implicitHeight: 22
                                Material.accent: "#9b59b6"
                            }
                            Label { text: qsTranslate("CreatingRecSet", "Asking Gemini…"); font.pixelSize: 12; color: "#7f8c8d" }
                        }
                    }
                }
            }
        }

        Column {
            id: footer
            Layout.fillWidth: true

            Rectangle { width: parent.width; height: 1; color: "#ececec" }

            Row {
                width: parent.width
                ItemDelegate {
                    width: parent.width / 2
                    height: 52
                    background: Rectangle { color: parent.pressed ? "#f0f4f8" : "white"; radius: 18 }
                    contentItem: Text {
                        text: popup.generating ? qsTranslate("CreatingRecSet", "Cancel request")
                                               : qsTranslate("CreatingRecSet", "Cancel")
                        color: "#e74c3c"
                        font.pixelSize: 15; font.bold: true
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                    // The caller's onClosed aborts the in-flight request, if any.
                    onClicked: popup.close()
                }
                ItemDelegate {
                    id: generateButton
                    width: parent.width / 2
                    height: 52
                    enabled: !popup.generating && themeField.text.trim() !== "" && popup.canGenerate
                    background: Item {
                        Rectangle {
                            anchors.fill: parent
                            radius: 18
                            visible: generateButton.enabled
                            opacity: generateButton.pressed ? 0.85 : 1.0
                            gradient: Gradient {
                                GradientStop { position: 0.0; color: "#a55cc2" }
                                GradientStop { position: 1.0; color: "#8e44ad" }
                            }
                        }
                        Rectangle {
                            anchors.fill: parent
                            radius: 18
                            color: "#bbb"
                            visible: !generateButton.enabled
                        }
                    }
                    contentItem: Text {
                        text: qsTranslate("CreatingRecSet", "✨ Generate"); color: "white"
                        font.pixelSize: 15; font.bold: true
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                    onClicked: popup.generateRequested(themeField.text.trim())
                }
            }
        }
    }
}
