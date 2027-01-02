import QtQuick
import Mixxx 1.0 as Mixxx
import "../LateNightTheme"

// The options that hotcues and memory cues have in common, as shown at the
// bottom of their menus.
Column {
    id: root

    required property Mixxx.Cue cue

    signal closeRequested

    bottomPadding: 14
    spacing: 8
    width: 184

    Item {
        height: 16
        visible: root.cue?.isLoop ?? false
        width: parent.width

        Image {
            anchors.verticalCenter: parent.verticalCenter
            height: 14
            source: LateNightTheme.lateNightButton(root.cue?.activeLoop ? "btn__menu_checkbox_checked.svg" : "btn__menu_checkbox.svg")
            sourceSize: Qt.size(28, 28)
            width: 14
        }
        Text {
            anchors.verticalCenter: parent.verticalCenter
            color: LateNightTheme.primaryDeckTextColor
            font.family: "Open Sans"
            font.pixelSize: 13
            text: qsTr("Start loop automatically")
            x: 20
        }
        MouseArea {
            anchors.fill: parent

            onClicked: root.cue.activeLoop = !root.cue.activeLoop
        }
    }
    Rectangle {
        border.color: "#000000"
        border.width: 1
        color: copyArea.pressed ? LateNightTheme.cueMenuCheckedColor : "#1e1e20"
        height: 24
        width: parent.width

        Text {
            anchors.centerIn: parent
            color: LateNightTheme.primaryDeckTextColor
            font.family: "Open Sans"
            font.pixelSize: 13
            text: root.cue?.isMemoryCue ? qsTr("Copy to free hotcue") : qsTr("Copy to memory cue")
        }
        MouseArea {
            id: copyArea

            anchors.fill: parent

            onClicked: {
                root.cue.copy();
                root.closeRequested();
            }
        }
    }
}
