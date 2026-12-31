import ".." as Skin
import Mixxx 1.0 as Mixxx
import QtQuick 2.12
import QtQuick.Controls 2.12
import QtQuick.Layouts
import "../Theme"

Rectangle {
    id: root

    required property string group

    color: Theme.deckBeatjumpBackgroundColor

    Label {
        id: titleLabel

        anchors.horizontalCenter: parent.horizontalCenter
        anchors.top: parent.top
        color: Theme.deckBeatjumpLabelColor
        text: qsTr("Memory")
    }

    Mixxx.ControlProxy {
        id: prevGotoControl

        group: root.group
        key: "memory_cue_goto_prev"
    }
    Mixxx.ControlProxy {
        id: prevCallControl

        group: root.group
        key: "memory_cue_call_prev"
    }
    Mixxx.ControlProxy {
        id: nextGotoControl

        group: root.group
        key: "memory_cue_goto_next"
    }
    Mixxx.ControlProxy {
        id: nextCallControl

        group: root.group
        key: "memory_cue_call_next"
    }

    GridLayout {
        anchors {
            bottom: parent.bottom
            bottomMargin: 8
            left: parent.left
            leftMargin: 6
            right: parent.right
            rightMargin: 6
            top: titleLabel.bottom
            topMargin: 4
        }
        columnSpacing: 4
        columns: 2
        rowSpacing: 4

        Skin.Button {
            Layout.fillHeight: true
            Layout.fillWidth: true
            activeColor: Theme.deckActiveColor
            text: "\u25C0"

            onPressed: prevGotoControl.value = 1
            onReleased: prevGotoControl.value = 0

            MouseArea {
                acceptedButtons: Qt.RightButton
                anchors.fill: parent

                onPressed: prevCallControl.value = 1
                onReleased: prevCallControl.value = 0
            }
        }
        Skin.Button {
            Layout.fillHeight: true
            Layout.fillWidth: true
            activeColor: Theme.deckActiveColor
            text: "\u25B6"

            onPressed: nextGotoControl.value = 1
            onReleased: nextGotoControl.value = 0

            MouseArea {
                acceptedButtons: Qt.RightButton
                anchors.fill: parent

                onPressed: nextCallControl.value = 1
                onReleased: nextCallControl.value = 0
            }
        }
        Skin.ControlButton {
            Layout.fillHeight: true
            Layout.fillWidth: true
            activeColor: Theme.deckActiveColor
            group: root.group
            key: "memory_cue_set"
            text: "+"
        }
        Skin.ControlButton {
            Layout.fillHeight: true
            Layout.fillWidth: true
            activeColor: Theme.deckActiveColor
            group: root.group
            key: "memory_cue_delete"
            text: "\u2212"
        }
    }
}
