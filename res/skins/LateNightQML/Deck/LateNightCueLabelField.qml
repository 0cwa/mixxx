import QtQuick
import QtQuick.Controls
import "../LateNightTheme"

// The label of a cue, as shown in the menus of cues.
TextField {
    id: root

    signal closeRequested

    clip: true
    color: LateNightTheme.primaryDeckTextColor
    focus: true
    font.family: "Open Sans"
    font.pixelSize: 13
    height: 25
    leftPadding: 4
    placeholderText: "Label..."
    placeholderTextColor: "#77716c"
    selectByMouse: true
    verticalAlignment: TextInput.AlignVCenter
    width: 137

    background: Rectangle {
        border.color: LateNightTheme.isClassic ? "#f0bb2b" : "#2e2e2e"
        border.width: LateNightTheme.isClassic ? 1 : 0
        color: "#030303"
    }

    Keys.onEnterPressed: root.closeRequested()
    Keys.onEscapePressed: root.closeRequested()
    Keys.onReturnPressed: root.closeRequested()
}
