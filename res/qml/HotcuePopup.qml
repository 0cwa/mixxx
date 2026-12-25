import "." as Skin
import Mixxx 1.0 as Mixxx
import QtQuick 2.12
import QtQuick.Controls 2.12
import QtQuick.Layouts
import "Theme"

Popup {
    id: root

    required property Hotcue hotcue
    property Mixxx.Cue cue: null

    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    dim: false
    focus: true
    modal: true

    onClosed: root.cue = null
    onOpened: {
        const player = Mixxx.PlayerManager.getPlayer(root.hotcue.group);
        root.cue = player?.currentTrack?.getHotcue(root.hotcue.hotcueNumber) ?? null;
    }

    background: BorderImage {
        id: backgroundImage

        anchors.fill: parent
        horizontalTileMode: BorderImage.Stretch
        source: Theme.imgPopupBackground
        verticalTileMode: BorderImage.Stretch

        border {
            bottom: 10
            left: 20
            right: 20
            top: 10
        }
    }
    enter: Transition {
        NumberAnimation {
            duration: 100
            from: 0
            properties: "opacity"
            to: 1
        }
    }
    exit: Transition {
        NumberAnimation {
            duration: 100
            from: 1
            properties: "opacity"
            to: 0
        }
    }

    contentItem: ColumnLayout {
        spacing: 5

        Grid {
            id: colorGrid

            columns: 4
            spacing: 2

            Repeater {
                model: Mixxx.Config.hotcueColorPalette

                Rectangle {
                    required property color modelData

                    color: modelData
                    height: 24
                    width: 24

                    MouseArea {
                        anchors.fill: parent

                        onClicked: {
                            root.hotcue.setColor(parent.color);
                            root.close();
                        }
                    }
                }
            }
        }
        CheckBox {
            checked: root.cue?.activeLoop ?? false
            text: qsTr("Active loop")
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
        Skin.Button {
            Layout.fillWidth: true
            activeColor: Theme.deckActiveColor
            text: qsTr("To memory cue")
            visible: root.cue !== null

            onClicked: {
                if (root.cue) {
                    root.cue.copy();
                }
                root.close();
            }
        }
        Skin.Button {
            id: clearButton

            Layout.fillWidth: true
            activeColor: Theme.deckActiveColor
            text: qsTr("Clear")

            onPressed: root.hotcue.clear = 1
            onReleased: root.hotcue.clear = 0
        }
    }
}
