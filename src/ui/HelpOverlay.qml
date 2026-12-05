pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import ClothboundCore
import "components"

import "components/Shortcuts.js" as Shortcuts
import "components/Ui.js" as Ui

// Every shortcut, shown with ?. The section for where you are comes first.
Rectangle {
    id: help

    property bool reading: false

    signal dismissed()

    color: AppTheme.scrim
    Accessible.role: Accessible.Dialog
    Accessible.name: qsTr("Keyboard shortcuts")

    TapHandler { onTapped: help.dismissed() }
    // The page underneath doesn't turn while the shortcuts are shown.
    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.NoButton
        onWheel: (wheel) => wheel.accepted = true
    }

    readonly property var librarySection: Shortcuts.library(AppTranslator.language)
    readonly property var readingSection: Shortcuts.reading(AppTranslator.language)
    readonly property var listeningSection: Shortcuts.listening(AppTranslator.language)
    readonly property var everywhere: Shortcuts.everywhere(AppTranslator.language)

    Item {
        id: cardFrame
        anchors.centerIn: parent
        width: Math.min(parent.width - 48, columns.implicitWidth + 64)
        height: Math.min(parent.height - 48, columns.implicitHeight + 56)

        Rectangle {
            anchors.fill: parent
            anchors.topMargin: 16
            anchors.margins: -6
            radius: card.radius > 0 ? card.radius + 6 : 0
            color: AppTheme.shadow
            opacity: 0.55
        }

        Rectangle {
            id: card
            anchors.fill: parent
            radius: Ui.radius(14, AppTheme.radius)
            color: AppTheme.raised
            border.width: 1
            border.color: Ui.tint(AppTheme.ink1, 0.10)

            TapHandler {}

            Flickable {
                anchors.fill: parent
                anchors.leftMargin: 32
                anchors.rightMargin: 32
                anchors.topMargin: 28
                anchors.bottomMargin: 28
                contentWidth: columns.implicitWidth
                contentHeight: columns.implicitHeight
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
                ScrollBar.horizontal: ScrollBar { policy: ScrollBar.AsNeeded }

                Grid {
                    id: columns
                    columns: help.width >= 960 ? 2 : 1
                    columnSpacing: 48
                    rowSpacing: 24

                    // Each column is a few sections; the ones for where you are come first.
                    Repeater {
                        model: {
                            const readingSec = { title: qsTr("Reading"), items: help.readingSection }
                            const listeningSec = { title: qsTr("Listening"), items: help.listeningSection }
                            const librarySec = { title: qsTr("Library"), items: help.librarySection.concat(help.everywhere) }
                            return help.reading ? [[readingSec], [listeningSec, librarySec]] : [[librarySec], [readingSec, listeningSec]]
                        }
                        delegate: Column {
                            id: column
                            required property var modelData
                            spacing: 22

                            Repeater {
                                model: column.modelData
                                delegate: Column {
                                    id: section
                                    required property var modelData
                                    spacing: 9

                                    Label {
                                        text: section.modelData.title
                                        color: AppTheme.ink1
                                        font.pixelSize: 15
                                        font.weight: Font.DemiBold
                                        bottomPadding: 6
                                    }
                                    Repeater {
                                        model: section.modelData.items
                                        delegate: Row {
                                            id: shortcutRow
                                            required property var modelData
                                            spacing: 18
                                            // The keys, as tactile keycaps, set right against their action.
                                            Item {
                                                width: 176
                                                height: Math.max(24, keyBadges.height)
                                                Row {
                                                    id: keyBadges
                                                    anchors.right: parent.right
                                                    anchors.verticalCenter: parent.verticalCenter
                                                    spacing: 4
                                                    Repeater {
                                                        model: shortcutRow.modelData.keys.split(/\s{2,}/)
                                                        delegate: KeyHint {
                                                            id: keyCap
                                                            required property string modelData
                                                            text: keyCap.modelData
                                                            keycap: true
                                                        }
                                                    }
                                                }
                                            }
                                            Label {
                                                topPadding: 3
                                                width: Math.min(implicitWidth, Math.max(180, help.width - 280))
                                                text: shortcutRow.modelData.action
                                                color: AppTheme.ink2
                                                font.pixelSize: 13
                                                wrapMode: Text.Wrap
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
