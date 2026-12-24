import QtQuick
import QtQuick.Controls
import Mixxx 1.0 as Mixxx
import "../LateNightTheme"

// The menu of a memory cue. Memory cues have no number and no controls, unlike
// hotcues. See LateNightHotcuePopup for those.
Popup {
    id: root

    property Mixxx.Cue cue: null
    required property string group

    function formatTime(seconds) {
        const minutes = Math.floor(seconds / 60);
        return minutes + ":" + (seconds - minutes * 60).toFixed(2).padStart(5, "0");
    }
    function openForCue(newCue) {
        root.cue = newCue;
        root.open();
    }

    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    dim: false
    focus: true
    height: 234 + cueOptions.height
    // Stay inside the window
    margins: 0
    modal: true
    padding: 0
    width: 224

    background: Rectangle {
        border.color: "#4b4b4b"
        border.width: 2
        color: "#141416"
    }
    contentItem: FocusScope {
        anchors.fill: parent
        focus: true

        Text {
            color: LateNightTheme.primaryDeckTextColor
            font.family: "Open Sans"
            font.pixelSize: 14
            text: root.cue?.isLoop ? qsTr("Memory loop") : qsTr("Memory cue")
            x: 20
            y: 22
        }
        Text {
            anchors.right: labelInput.right
            anchors.rightMargin: -11
            color: LateNightTheme.primaryDeckTextColor
            font.family: "Open Sans"
            font.pixelSize: 14
            text: root.cue ? root.formatTime(root.cue.startSeconds) : ""
            y: 22
        }
        LateNightCueLabelField {
            id: labelInput

            x: 20
            y: 52

            onCloseRequested: root.close()
            onTextEdited: {
                if (root.cue) {
                    root.cue.label = text;
                }
            }
        }
        LateNightCueColorGrid {
            selectedColor: root.cue?.color ?? "transparent"
            x: 20
            y: 84

            onColorSelected: newColor => {
                root.cue.color = newColor;
                root.close();
            }
        }
        LateNightCueMenuButton {
            deleteButton: true
            iconSize: 18
            iconSource: LateNightTheme.lateNightButton("btn__delete.svg")
            x: 176
            y: 19

            onClicked: {
                root.cue.remove();
                root.close();
            }
        }
        LateNightCueOptions {
            id: cueOptions

            cue: root.cue
            x: 20
            y: 234

            onCloseRequested: root.close()
        }
    }

    onClosed: root.cue = null
    onOpened: {
        labelInput.text = root.cue?.label ?? "";
        labelInput.forceActiveFocus(Qt.PopupFocusReason);
        labelInput.selectAll();
    }

    Connections {
        function onTrackChanged() {
            root.close();
        }

        target: Mixxx.PlayerManager.getPlayer(root.group)
    }
}
