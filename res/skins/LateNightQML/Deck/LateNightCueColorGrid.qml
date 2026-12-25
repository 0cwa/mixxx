pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import Mixxx 1.0 as Mixxx
import "../LateNightTheme"

// The hotcue color palette, as shown in the menus of cues.
GridLayout {
    id: root

    required property color selectedColor

    signal colorSelected(color newColor)

    columnSpacing: 11
    columns: 3
    height: 138
    rowSpacing: 12
    width: 137

    Repeater {
        model: Mixxx.Config.hotcueColorPalette

        delegate: Item {
            required property color modelData

            Layout.preferredHeight: 38
            Layout.preferredWidth: 38

            Rectangle {
                anchors.fill: parent
                anchors.margins: 1
                color: parent.modelData
            }
            BorderImage {
                anchors.fill: parent
                source: LateNightTheme.isPaleMoon ? LateNightTheme.lateNightButton(root.selectedColor.toString().toLowerCase() === parent.modelData.toString().toLowerCase() && LateNightTheme.isPaleMoon ? "btn_colorpicker_active.svg" : "btn_colorpicker.svg") : ""
                visible: LateNightTheme.isPaleMoon

                border {
                    bottom: 2
                    left: 2
                    right: 2
                    top: 2
                }
            }
            Rectangle {
                anchors.fill: parent
                border.color: "#060606"
                border.width: 1
                color: "transparent"
                visible: LateNightTheme.isClassic
            }
            Text {
                anchors.centerIn: parent
                color: "white"
                font.bold: true
                font.pixelSize: 23
                style: Text.Outline
                styleColor: "#222222"
                text: "✓"
                visible: parent.modelData.toString().toLowerCase() === root.selectedColor.toString().toLowerCase()
            }
            MouseArea {
                anchors.fill: parent

                onClicked: root.colorSelected(parent.modelData)
            }
        }
    }
}
