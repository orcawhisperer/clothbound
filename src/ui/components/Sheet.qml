pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import ClothboundCore

import "Icons.js" as Icons
import "Ui.js" as Ui

// A centred modal card over a dimmed window: a title, an optional close
// button, and content. Esc or a click outside closes it (unless `closable`
// is false). Content goes inside, below the title.
FocusScope {
    id: sheet

    property bool open: false
    property string title
    property string glyph
    property bool closable: true
    property real cardWidth: 560
    property real cardRadius: 14
    property real maxHeight: height - 96
    property alias card: card
    default property alias content: body.data

    signal closed()

    function show() { open = true; forceActiveFocus() }
    function close() { if (!open) return; open = false; closed() }

    anchors.fill: parent
    property real reveal: open ? 1 : 0
    Behavior on reveal {
        NumberAnimation {
            duration: AppTheme.reducedMotion ? 110 : (sheet.open ? 230 : 165)
            easing.type: sheet.open ? Easing.OutCubic : Easing.InCubic
        }
    }
    visible: reveal > 0.005
    opacity: reveal
    Accessible.role: Accessible.Dialog
    Accessible.name: title
    Keys.onEscapePressed: if (sheet.closable) sheet.close()

    Rectangle {
        anchors.fill: parent
        color: AppTheme.scrim
        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.AllButtons
            onClicked: if (sheet.closable) sheet.close()
            onWheel: (wheel) => wheel.accepted = true
        }
    }

    Rectangle {
        id: card
        anchors.centerIn: parent
        anchors.verticalCenterOffset: AppTheme.reducedMotion ? 0 : Math.round((1 - sheet.reveal) * 10)
        width: Math.min(sheet.cardWidth, sheet.width - 48)
        height: Math.min(sheet.maxHeight, titleRow.height + body.childrenRect.height + 24)
        radius: Ui.radius(sheet.cardRadius, AppTheme.radius)
        color: AppTheme.raised
        border.width: 1
        border.color: Ui.tint(AppTheme.ink1, AppTheme.light ? 0.12 : 0.09)
        scale: AppTheme.reducedMotion ? 1.0 : (0.965 + 0.035 * sheet.reveal)
        // Clicks on the card stay on the card.
        MouseArea { anchors.fill: parent; acceptedButtons: Qt.AllButtons }

        Rectangle {
            z: -1
            anchors.fill: parent
            anchors.topMargin: 14
            anchors.margins: -6
            radius: parent.radius > 0 ? parent.radius + 6 : 0
            color: sheet.palette.shadow
            opacity: 0.5
        }

        Item {
            id: titleRow
            width: parent.width
            height: sheet.title !== "" || sheet.closable ? 56 : 12
            Row {
                anchors.left: parent.left
                anchors.leftMargin: 22
                anchors.verticalCenter: parent.verticalCenter
                spacing: 9
                Glyph {
                    visible: sheet.glyph !== ""
                    anchors.verticalCenter: parent.verticalCenter
                    width: 18
                    height: 18
                    path: sheet.glyph
                    color: sheet.palette.link
                }
                Label {
                    anchors.verticalCenter: parent.verticalCenter
                    text: sheet.title
                    font.pixelSize: 16
                    font.weight: Font.DemiBold
                }
            }
            IconButton {
                visible: sheet.closable
                anchors.right: parent.right
                anchors.rightMargin: 12
                anchors.verticalCenter: parent.verticalCenter
                width: 28
                height: 28
                glyph: Icons.close
                tip: qsTr("Close (Esc)")
                onClicked: sheet.close()
            }
        }

        Item {
            id: body
            anchors.top: titleRow.bottom
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.leftMargin: 22
            anchors.rightMargin: 22
            anchors.bottomMargin: 20
        }
    }
}
