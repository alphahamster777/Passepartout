import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import LanguageHelper

// Scrollable flag + native-name language list, shared by SetDirMenu.qml's
// interface-language picker and CreatingRecSet.qml/CreatingRuleSet.qml's
// card and AI-generator language pickers. The caller owns what a pick means:
// set `title`/`currentId` before open(), handle languagePicked(languageId).
Popup {
    id: picker

    property string title
    property var entries: LanguageHelper.sortedLanguageEntries()
    property int currentId: -1
    signal languagePicked(int languageId)

    anchors.centerIn: Overlay.overlay
    width: Math.min(parent.width - 32, 340)
    padding: 0
    modal: true
    // No close on a tap outside, as for AiGeneratorPopup.qml: Android's
    // edge-swipe back gesture starts with a touch outside the popup, which
    // closed it and then let the gesture's Back close the popup beneath too.
    // Back/Escape is handled app-wide by PopupBackHandler (popupBackHandler.h).
    closePolicy: Popup.NoAutoClose
    focus: true

    // Scroll to the currently selected language after the popup has opened.
    onOpened: Qt.callLater(function() {
        for (var i = 0; i < picker.entries.length; ++i) {
            if (picker.entries[i].id === picker.currentId) {
                var itemH = 52
                var targetY = i * itemH
                var center = targetY - (langFlick.height - itemH) / 2
                langFlick.contentY = Math.max(0,
                    Math.min(center, Math.max(0, langFlick.contentHeight - langFlick.height)))
                break
            }
        }
    })

    background: Rectangle { radius: 14; color: "white"; layer.enabled: true }

    contentItem: Column {
        // Several entries in this list are RTL languages (Hebrew, Arabic,
        // Urdu, Persian) — keep flag/name/checkmark in a fixed left-to-right
        // order regardless, so layout doesn't mirror on top of the name
        // Label's own RTL text shaping (handled by its horizontalAlignment).
        LayoutMirroring.enabled: false
        LayoutMirroring.childrenInherit: true
        Rectangle {
            width: picker.availableWidth
            height: 52
            color: "#2c3e50"
            radius: 14
            Rectangle {
                anchors { bottom: parent.bottom; left: parent.left; right: parent.right }
                height: 14; color: "#2c3e50"
            }
            Label {
                anchors.centerIn: parent
                text: picker.title
                font.pixelSize: 16; font.bold: true; color: "white"
            }
        }

        Flickable {
            id: langFlick
            width: picker.availableWidth
            height: Math.min(langCol.implicitHeight,
                             (Overlay.overlay ? Overlay.overlay.height * 0.65 : 380) - 52 - 52)
            contentHeight: langCol.implicitHeight
            clip: true

            Column {
                id: langCol
                width: langFlick.width

                Repeater {
                    model: picker.entries
                    delegate: ItemDelegate {
                        width: langCol.width
                        height: 52
                        required property var modelData

                        readonly property bool isCurrent: modelData.id === picker.currentId

                        background: Rectangle {
                            color: isCurrent ? "#eaf4fb"
                                 : parent.pressed ? "#f0f4f8" : "white"
                            Rectangle {
                                anchors { bottom: parent.bottom; left: parent.left; right: parent.right }
                                height: 1; color: "#ececec"
                            }
                        }
                        contentItem: RowLayout {
                            anchors { fill: parent; leftMargin: 16; rightMargin: 12 }
                            spacing: 10
                            // The bundled flag image (see LanguageHelper::
                            // flagImageSource's comment for why not emoji
                            // text); the emoji glyph only as a fallback
                            // where there's no image.
                            Item {
                                implicitWidth: 24; implicitHeight: 20
                                Image {
                                    anchors.fill: parent
                                    visible: modelData.flagImage !== ""
                                    source: modelData.flagImage
                                    fillMode: Image.PreserveAspectFit
                                }
                                Label {
                                    anchors.centerIn: parent
                                    visible: modelData.flagImage === ""
                                    text: modelData.flag
                                    font.pixelSize: 20
                                }
                            }
                            Label {
                                Layout.fillWidth: true
                                // Each language's own name for itself
                                // (e.g. "Français", "Deutsch") — except for
                                // "Not selected" itself, which isn't a
                                // language: displayName() would return its
                                // untranslated English literal, unlike
                                // modelData.name here, which is properly
                                // tr()'d (see LanguageHelper::
                                // sortedLanguageEntries()).
                                text: modelData.id === LanguageHelper.NotSelected
                                    ? modelData.name
                                    : LanguageHelper.displayName(modelData.id)
                                color: isCurrent ? "#3498db" : "#2c3e50"
                                font.pixelSize: 15
                                font.bold: isCurrent
                                horizontalAlignment: Text.AlignLeft
                                verticalAlignment: Text.AlignVCenter
                            }
                            Label {
                                visible: isCurrent
                                text: "✓"
                                color: "#3498db"
                                font.pixelSize: 14
                            }
                        }
                        onClicked: {
                            picker.languagePicked(modelData.id)
                            picker.close()
                        }
                    }
                }
            }
        }

        Rectangle { width: picker.availableWidth; height: 1; color: "#ececec" }
        ItemDelegate {
            width: picker.availableWidth
            height: 50
            background: Rectangle { color: parent.pressed ? "#f0f4f8" : "white"; radius: 14 }
            contentItem: Text {
                // Looked up under the context this string was translated in
                // before the popup was pulled out of CreatingRecSet.qml, so
                // the existing .ts entries keep applying.
                text: qsTranslate("CreatingRecSet", "Cancel"); color: "#e74c3c"
                font.pixelSize: 15; font.bold: true
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
            }
            onClicked: picker.close()
        }
    }
}
