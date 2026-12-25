import "." as Skin
import Mixxx 1.0 as Mixxx
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "Theme"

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
    margins: 0
    modal: true
    padding: 12
    width: 210

    background: Rectangle {
        border.color: Theme.midGray
        border.width: 1
        color: Theme.backgroundColor
        radius: 4
    }

    contentItem: ColumnLayout {
        spacing: 8

        RowLayout {
            Layout.fillWidth: true
            spacing: 6

            Label {
                Layout.fillWidth: true
                color: Theme.textColor
                font.bold: true
                font.pixelSize: 13
                text: root.cue?.isLoop ? qsTr("Memory loop") : qsTr("Memory cue")
            }
            Label {
                color: Theme.lightGray3
                font.pixelSize: 12
                text: root.cue ? root.formatTime(root.cue.startSeconds) : ""
            }
        }

        TextField {
            id: labelInput

            Layout.fillWidth: true
            color: Theme.white
            placeholderText: qsTr("Label")
            selectByMouse: true

            background: Rectangle {
                border.color: labelInput.activeFocus ? Theme.accentColor : Theme.midGray
                border.width: 1
                color: Theme.darkGray
                radius: 2
            }

            onAccepted: root.close()
            onTextEdited: {
                if (root.cue) {
                    root.cue.label = text;
                }
            }
        }

        Grid {
            id: colorGrid

            Layout.alignment: Qt.AlignHCenter
            columns: 4
            spacing: 4

            Repeater {
                model: Mixxx.Config.hotcueColorPalette

                Rectangle {
                    required property color modelData

                    border.color: root.cue && Qt.colorEqual(root.cue.color, modelData) ? Theme.white : "transparent"
                    border.width: 2
                    color: modelData
                    height: 24
                    radius: 2
                    width: 40

                    MouseArea {
                        anchors.fill: parent

                        onClicked: {
                            if (root.cue) {
                                root.cue.color = parent.color;
                            }
                            root.close();
                        }
                    }
                }
            }
        }

        CheckBox {
            Layout.fillWidth: true
            checked: root.cue?.activeLoop ?? false
            text: qsTr("Start loop automatically")
            visible: root.cue?.isLoop ?? false

            contentItem: Text {
                color: Theme.textColor
                font.pixelSize: 12
                leftPadding: parent.indicator.width + parent.spacing
                text: parent.text
                verticalAlignment: Text.AlignVCenter
            }

            onToggled: {
                if (root.cue) {
                    root.cue.activeLoop = checked;
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 6

            Skin.Button {
                Layout.fillWidth: true
                activeColor: Theme.deckActiveColor
                implicitHeight: 24
                text: qsTr("Copy to hotcue")

                onClicked: {
                    if (root.cue) {
                        root.cue.copy();
                    }
                    root.close();
                }
            }
            Skin.Button {
                activeColor: Theme.red
                implicitHeight: 24
                implicitWidth: 58
                text: qsTr("Delete")

                onClicked: {
                    if (root.cue) {
                        root.cue.remove();
                    }
                    root.close();
                }
            }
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
