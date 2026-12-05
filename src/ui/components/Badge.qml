pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import ClothboundCore

import "Ui.js" as Ui

// Where something runs or came from: green on this computer, amber cloud, or
// muted when unavailable. `where` is "local", "cloud", or "none";
// `showDot` adds a 6 px status dot ahead of the label.
Rectangle {
    id: badge

    property string where: "local"
    property string text: where === "local" ? qsTr("On this computer")
                        : where === "cloud" ? qsTr("Cloud AI") : ""
    property bool filled: true
    property bool showDot: false

    readonly property color tone: where === "local" ? AppTheme.positive
                                : where === "cloud" ? AppTheme.cloud : palette.mid
    readonly property color fillTone: where === "local" ? AppTheme.positiveSoft
                                    : where === "cloud" ? AppTheme.cloudSoft
                                    : Ui.tint(palette.windowText, 0.08)
    readonly property color inkTone: where === "local" ? AppTheme.positiveInk
                                   : where === "cloud" ? AppTheme.cloudInk : palette.mid

    implicitWidth: row.implicitWidth + (filled ? 16 : 0)
    implicitHeight: 20
    radius: height / 2
    color: filled ? fillTone : "transparent"
    Accessible.name: text

    Row {
        id: row
        anchors.centerIn: parent
        spacing: 6
        Rectangle {
            visible: badge.showDot
            anchors.verticalCenter: parent.verticalCenter
            width: 6
            height: 6
            radius: 3
            color: badge.tone
        }
        Label {
            anchors.verticalCenter: parent.verticalCenter
            text: badge.text
            color: badge.filled ? badge.inkTone : badge.tone
            font.pixelSize: 11
            font.weight: Font.DemiBold
        }
    }
}
