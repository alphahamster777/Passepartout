import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import MediaHelper

// CreatingRuleSet.qml's "+ Photo → Search online" picker: searches Openverse for
// CC0 / public-domain photos only (see MediaHelper::searchFreeImages — free
// to use with no attribution or other conditions), shows them as a grid of
// thumbnails, and on a tap downloads the chosen one into app storage and
// emits picked(localUrl). Same safe-search and ContentFilter checks as the
// word-set image fetch.
Popup {
    id: popup

    // The enclosing page's SafeArea margins — see AiGeneratorPopup.qml.
    property real safeTop: 0
    property real safeBottom: 0

    signal picked(string url)

    property string searchedQuery: ""
    property var results: []
    property bool searching: false
    property bool searchFailed: false
    property string downloadingUrl: ""
    property bool downloadFailed: false

    function search() {
        var query = queryField.text.trim()
        if (query === "" || popup.downloadingUrl !== "") return
        Qt.inputMethod.hide()
        popup.searchedQuery = query
        popup.results = []
        popup.searchFailed = false
        popup.downloadFailed = false
        popup.searching = true
        MediaHelper.searchFreeImages(query)
    }

    readonly property real overlayHeight: Overlay.overlay ? Overlay.overlay.height : 640
    readonly property real safeOverlayHeight: overlayHeight - safeTop - safeBottom

    anchors.centerIn: Overlay.overlay
    width: Math.min(parent.width - 32, 420)
    height: Math.min(safeOverlayHeight * 0.92, 640)
    padding: 0
    modal: true
    // Back/Escape is handled app-wide by PopupBackHandler
    // (popupBackHandler.h), as for AiGeneratorPopup.qml.
    closePolicy: Popup.NoAutoClose
    focus: true

    onOpened: queryField.forceActiveFocus()
    // A download still running when the picker closes is simply ignored
    // when it lands (downloadingUrl is cleared here).
    onClosed: {
        popup.downloadingUrl = ""
        popup.searching = false
    }

    Connections {
        target: MediaHelper
        function onFreeImagesFound(query, results, ok) {
            if (query !== popup.searchedQuery || !popup.searching) return
            popup.searching = false
            popup.searchFailed = !ok
            popup.results = results
        }
        function onFreeImageDownloaded(url) {
            if (popup.downloadingUrl === "") return
            popup.downloadingUrl = ""
            popup.picked(url)
            popup.close()
        }
        function onFreeImageDownloadFailed() {
            if (popup.downloadingUrl === "") return
            popup.downloadingUrl = ""
            popup.downloadFailed = true
        }
    }

    background: Rectangle {
        radius: 18
        color: "white"
        border.color: "#e7d5ef"
        border.width: 1
    }

    contentItem: ColumnLayout {
        spacing: 0

        // ── Header ───────────────────────────────────────────────────────
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 56
            radius: 18
            gradient: Gradient {
                GradientStop { position: 0.0; color: "#a55cc2" }
                GradientStop { position: 1.0; color: "#8e44ad" }
            }
            Rectangle {
                anchors { bottom: parent.bottom; left: parent.left; right: parent.right }
                height: 18; color: "#8e44ad"
            }
            Label {
                anchors.centerIn: parent
                text: qsTr("Public Domain Photos")
                font.pixelSize: 17; font.bold: true; color: "white"
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.margins: 14
            spacing: 10

            Label {
                Layout.fillWidth: true
                text: qsTr("Only public-domain (CC0) photos from Openverse — free to use for anything, no credit needed. English search words find the most.")
                font.pixelSize: 11
                color: "#7f8c8d"
                wrapMode: Text.WordWrap
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                TextField {
                    id: queryField
                    Layout.fillWidth: true
                    placeholderText: qsTr("e.g. staircase, open door")
                    selectByMouse: true
                    inputMethodHints: Qt.ImhNoPredictiveText
                    onAccepted: popup.search()
                }
                Button {
                    text: qsTr("Search")
                    enabled: queryField.text.trim() !== "" && !popup.searching && popup.downloadingUrl === ""
                    highlighted: true
                    Material.accent: "#9b59b6"
                    onClicked: popup.search()
                }
            }

            Label {
                Layout.fillWidth: true
                visible: text !== ""
                text: popup.searching ? qsTr("Searching…")
                    : popup.searchFailed ? qsTr("Openverse isn't answering — check your internet connection, or try again later.")
                    : popup.downloadFailed ? qsTr("Couldn't download that photo — try another one.")
                    : popup.downloadingUrl !== "" ? qsTr("Downloading…")
                    : popup.searchedQuery !== "" && popup.results.length === 0 ? qsTr("No free photos found. Try another word.")
                    : popup.results.length > 0 ? qsTr("Tap a photo to add it.")
                    : ""
                font.pixelSize: 12
                color: popup.searchFailed || popup.downloadFailed ? "#e74c3c" : "#2c3e50"
                wrapMode: Text.WordWrap
            }

            GridView {
                id: grid
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                model: popup.results
                cellWidth: width / 3
                cellHeight: cellWidth
                boundsBehavior: Flickable.StopAtBounds
                interactive: popup.downloadingUrl === ""

                delegate: Item {
                    id: cell
                    required property var modelData
                    width: grid.cellWidth
                    height: grid.cellHeight

                    Rectangle {
                        anchors.fill: parent
                        anchors.margins: 3
                        radius: 6
                        color: "#f0f4f8"
                        clip: true
                        border.width: popup.downloadingUrl === cell.modelData.url ? 3 : 0
                        border.color: "#9b59b6"

                        Image {
                            anchors.fill: parent
                            anchors.margins: parent.border.width
                            source: cell.modelData.thumbnail
                            fillMode: Image.PreserveAspectCrop
                            asynchronous: true
                            sourceSize.width: 300
                            sourceSize.height: 300
                        }
                        Label {
                            anchors { left: parent.left; bottom: parent.bottom; margins: 4 }
                            text: cell.modelData.license
                            font.pixelSize: 9
                            color: "white"
                            padding: 2
                            background: Rectangle { color: "#80000000"; radius: 3 }
                        }
                        BusyIndicator {
                            anchors.centerIn: parent
                            visible: popup.downloadingUrl === cell.modelData.url
                            running: visible
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        enabled: popup.downloadingUrl === ""
                        onClicked: {
                            popup.downloadFailed = false
                            popup.downloadingUrl = cell.modelData.url
                            MediaHelper.downloadFreeImage(cell.modelData.url, cell.modelData.thumbnail)
                        }
                    }
                }
            }

            Button {
                Layout.fillWidth: true
                text: qsTr("Cancel")
                flat: true
                onClicked: popup.close()
            }
        }
    }
}
