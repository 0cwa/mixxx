pragma ComponentBehavior: Bound

import Mixxx 1.0 as Mixxx
import QtQuick
import QtQuick.Shapes

// Shows the memory cues of a track as a line with a triangle at the top.
Item {
    id: root

    required property string group
    property color labelColor: "white"
    property int labelPixelSize: 10
    property color outlineColor: "#80000000"
    required property var track

    signal menuRequested(var cue, real cueX)

    Mixxx.ControlProxy {
        id: trackSamplesProxy

        group: root.group
        key: "track_samples"
    }
    Repeater {
        model: root.track?.memoryCuesModel ?? null

        delegate: Item {
            id: marker

            required property color cueColor
            // There are two samples per frame
            readonly property real cueX: hasPosition ? Math.round(root.width * startPosition * 2 / trackSamplesProxy.value) : 0
            readonly property bool hasPosition: startPosition !== undefined && trackSamplesProxy.value > 0
            required property int index
            required property bool isActiveLoop
            required property var startPosition

            height: root.height
            visible: hasPosition
            width: 11
            x: cueX - 5

            Rectangle {
                color: marker.cueColor
                height: parent.height
                width: 1
                x: 5
            }
            Shape {
                preferredRendererType: Shape.CurveRenderer

                ShapePath {
                    fillColor: marker.cueColor
                    startX: 0.5
                    startY: 0
                    strokeColor: root.outlineColor
                    strokeWidth: 1

                    PathLine {
                        x: 10.5
                        y: 0
                    }
                    PathLine {
                        x: 5.5
                        y: 8
                    }
                    PathLine {
                        x: 0.5
                        y: 0
                    }
                }
            }
            Text {
                color: root.labelColor
                font.bold: true
                font.pixelSize: root.labelPixelSize
                text: "↻"
                visible: marker.isActiveLoop
                x: 12
            }
            MouseArea {
                acceptedButtons: Qt.RightButton
                anchors.fill: parent

                onClicked: root.menuRequested(root.track.getMemoryCue(marker.index), marker.cueX)
            }
        }
    }
}
