pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import ClothboundCore

import "Icons.js" as Icons
import "Ui.js" as Ui

// A compact 26 px rounded provenance/routing pill: "[12 px icon] Label" (or a
// 6 px status dot + trailing up/down chevron when `interactive` / `showDot`),
// tinted in positiveSoft/positiveInk (local), cloudSoft/cloudInk (cloud), or
// neutral muted (unavailable/none).
AbstractButton {
    id: pill

    // "local", "cloud", or "none" / "unavailable".
    property string where: "local"
    property bool interactive: false
    property bool showDot: false
    property bool showIcon: !showDot && (where === "local" || where === "cloud")

    readonly property bool isLocal: where === "local"
    readonly property bool isCloud: where === "cloud"
    readonly property color bgTone: isLocal ? AppTheme.positiveSoft
                                  : isCloud ? AppTheme.cloudSoft
                                  : AppTheme.fill
    readonly property color fgTone: isLocal ? AppTheme.positiveInk
                                  : isCloud ? AppTheme.cloudInk
                                  : AppTheme.ink3
    readonly property color dotTone: isLocal ? AppTheme.positive
                                   : isCloud ? AppTheme.cloud
                                   : AppTheme.ink4

    text: isLocal ? qsTr("This computer")
        : isCloud ? qsTr("Cloud AI")
        : qsTr("Unavailable")
    hoverEnabled: interactive
    focusPolicy: interactive ? Qt.TabFocus : Qt.NoFocus
    opacity: enabled ? 1 : 0.45
    implicitHeight: 26
    implicitWidth: row.implicitWidth + (interactive ? 18 : 16)
    Accessible.role: interactive ? Accessible.Button : Accessible.StaticText
    Accessible.name: text

    background: Rectangle {
        radius: Ui.radius(6, AppTheme.radius)
        color: pill.interactive && pill.pressed ? Ui.mix(pill.bgTone, AppTheme.ink1, 0.10)
             : pill.interactive && pill.hovered ? Ui.mix(pill.bgTone, AppTheme.ink1, 0.05)
             : pill.bgTone
        Behavior on color { enabled: !AppTheme.reducedMotion; ColorAnimation { duration: 100 } }

        Rectangle {
            anchors.fill: parent
            anchors.margins: -3
            visible: pill.visualFocus
            radius: Ui.radius(9, AppTheme.radius)
            color: "transparent"
            border.width: 2
            border.color: pill.palette.highlight
        }
    }

    contentItem: Item {
        Row {
            id: row
            anchors.centerIn: parent
            spacing: 6

            Rectangle {
                visible: pill.showDot
                anchors.verticalCenter: parent.verticalCenter
                width: 6
                height: 6
                radius: 3
                color: pill.dotTone
            }
            Glyph {
                visible: pill.showIcon
                anchors.verticalCenter: parent.verticalCenter
                width: 12
                height: 12
                stroke: 1.9
                path: pill.isLocal ? Icons.computer : Icons.cloud
                color: pill.fgTone
            }
            Label {
                anchors.verticalCenter: parent.verticalCenter
                text: pill.text
                color: pill.fgTone
                font.pixelSize: 12
                font.weight: Font.Medium
            }
            Glyph {
                visible: pill.interactive
                anchors.verticalCenter: parent.verticalCenter
                width: 9
                height: 9
                stroke: 2.4
                path: Icons.chevronsUpDown
                color: AppTheme.ink3
            }
        }
    }

    HoverHandler {
        enabled: pill.interactive
        cursorShape: Qt.PointingHandCursor
    }
}
