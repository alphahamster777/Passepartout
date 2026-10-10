import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtMultimedia

// A rule set's explanation — text/photo/audio blocks in the exact order the
// creator arranged them in (see RuleSet::getTheory() for the block shape).
// Shared by RuleSetPreview.qml and RuleTest.qml's theory popup. Plays one
// audio block at a time with its own player; call stopAudio() when the view
// is hidden without being destroyed.
ColumnLayout {
    id: view

    property var blocks: []
    property string playingPath: ""
    // Text block font size; 0 keeps the style's default Label size (what
    // RuleTest.qml's theory popup has always used).
    property int textPixelSize: 0

    function stopAudio() { player.stop() }

    spacing: 10

    // Never shown — only reads back the style's default Label font size.
    Label { id: defaultLabel; visible: false }

    MediaPlayer {
        id: player
        audioOutput: AudioOutput {}
        onPlaybackStateChanged: {
            if (playbackState === MediaPlayer.StoppedState)
                view.playingPath = ""
        }
    }

    // A single delegate with visible-toggled children, rather than a Loader
    // swapping components — Loader's implicit resize-to-item behavior
    // doesn't respect Layout.* size hints on the loaded item, which left
    // images collapsed to 0x0 and invisible.
    Repeater {
        model: view.blocks
        delegate: Item {
            id: blockDelegate
            required property var modelData
            Layout.fillWidth: true
            implicitHeight: blockDelegate.modelData.kind === "image" ? (blockDelegate.modelData.imgHeight || 200)
                : blockDelegate.modelData.kind === "audio" ? blockAudioRow.implicitHeight
                : blockTextLabel.implicitHeight

            Label {
                id: blockTextLabel
                visible: blockDelegate.modelData.kind === "text"
                width: blockDelegate.width
                text: blockDelegate.modelData.value || ""
                color: "#2c3e50"
                font.pixelSize: view.textPixelSize > 0 ? view.textPixelSize : defaultLabel.font.pixelSize
                wrapMode: Text.WordWrap
            }
            Rectangle {
                visible: blockDelegate.modelData.kind === "image"
                width: blockDelegate.width
                height: blockDelegate.modelData.imgHeight || 200
                radius: 8
                color: "#f0f4f8"
                clip: true
                Image {
                    anchors.fill: parent
                    source: blockDelegate.modelData.value || ""
                    fillMode: Image.PreserveAspectFit
                    autoTransform: true
                }
            }
            RowLayout {
                id: blockAudioRow
                visible: blockDelegate.modelData.kind === "audio"
                width: blockDelegate.width
                spacing: 8
                ToolButton {
                    text: view.playingPath === blockDelegate.modelData.value ? "■" : "▶"
                    onClicked: {
                        if (view.playingPath === blockDelegate.modelData.value) {
                            player.stop()
                            view.playingPath = ""
                        } else {
                            player.source = blockDelegate.modelData.value
                            player.play()
                            view.playingPath = blockDelegate.modelData.value
                        }
                    }
                }
                Label {
                    // Translated under RuleTest, where this string lived
                    // before being pulled out.
                    text: qsTranslate("RuleTest", "Audio clip")
                    font.pixelSize: 13
                    color: "#2c3e50"
                }
            }
        }
    }
}
