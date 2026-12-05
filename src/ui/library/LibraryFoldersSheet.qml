pragma ComponentBehavior: Bound

import ClothboundCore
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../components"

import "../components/Icons.js" as Icons
import "../components/Ui.js" as Ui

// Watched-Folder Manager modal sheet for LibraryView.
FocusScope {
    id: sheet

    property bool open: false
    property var toastHost: null

    readonly property string refreshIcon: "M19 12 A7 7 0 1 1 16.95 7.05 M19 4.5 V8.5 H15"

    signal closed()

    function folderBasename(path) {
        if (!path)
            return ""
        const trimmed = path.endsWith("/") && path.length > 1 ? path.slice(0, -1) : path
        const idx = trimmed.lastIndexOf("/")
        return idx >= 0 ? trimmed.slice(idx + 1) : trimmed
    }

    function show() {
        sheet.open = true
        sheet.forceActiveFocus()
    }
    function close() {
        if (!sheet.open)
            return
        sheet.open = false
        sheet.closed()
    }

    anchors.fill: parent
    visible: sheet.open
    Accessible.role: Accessible.Dialog
    Accessible.name: qsTr("Watched folders")
    Keys.onEscapePressed: sheet.close()

    Rectangle {
        anchors.fill: parent
        color: AppTheme.scrim
        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.AllButtons
            onPressed: sheet.close()
            onWheel: (wheel) => wheel.accepted = true
        }
    }

    Rectangle {
        anchors.centerIn: parent
        width: Math.min(sheet.width - 48, 540)
        height: Math.min(sheet.height - 64, foldersCol.implicitHeight + 48)
        radius: Ui.radius(14, AppTheme.radius)
        color: AppTheme.raised
        border.color: Ui.tint(AppTheme.ink1, 0.10)

        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.AllButtons
            onWheel: (wheel) => wheel.accepted = true
        }

        ColumnLayout {
            id: foldersCol
            anchors.fill: parent
            anchors.margins: 24
            spacing: 14

            RowLayout {
                Layout.fillWidth: true
                Glyph { Layout.preferredWidth: 20; Layout.preferredHeight: 20; path: Icons.folder; color: AppTheme.accentInk }
                Label {
                    Layout.fillWidth: true
                    text: qsTr("Watched folders")
                    color: AppTheme.ink1
                    font.family: "Literata"
                    font.pixelSize: 20
                    font.weight: Font.Medium
                }
                IconButton {
                    glyph: Icons.close
                    tip: qsTr("Close (Esc)")
                    onClicked: sheet.close()
                }
            }

            Label {
                Layout.fillWidth: true
                text: qsTr("Clothbound scans these folders for EPUB and PDF books automatically. Book files are never modified.")
                color: AppTheme.ink3
                font.pixelSize: 13
                wrapMode: Text.Wrap
            }

            Label {
                Layout.fillWidth: true
                Layout.topMargin: 8
                Layout.bottomMargin: 8
                visible: AppLibrary.folders.length === 0
                text: qsTr("No watched folders yet. Add a folder to keep your library in sync automatically.")
                color: AppTheme.ink3
                font.pixelSize: 13
                wrapMode: Text.Wrap
            }

            ListView {
                id: foldersList
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(260, foldersList.contentHeight)
                visible: AppLibrary.folders.length > 0
                clip: true
                spacing: 6
                boundsBehavior: Flickable.StopAtBounds
                pixelAligned: true
                model: AppLibrary.folders
                Accessible.role: Accessible.List
                Accessible.name: qsTr("Watched folders list")
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
                SmoothWheel { stepSize: 105 }

                delegate: Rectangle {
                    id: folderRow
                    required property string modelData
                    width: foldersList.width
                    height: 54
                    radius: Ui.radius(8, AppTheme.radius)
                    color: Ui.tint(AppTheme.ink1, 0.04)
                    border.color: Ui.tint(AppTheme.ink1, 0.08)

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 12
                        anchors.rightMargin: 8
                        spacing: 10

                        Glyph { Layout.preferredWidth: 18; Layout.preferredHeight: 18; path: Icons.folder; color: AppTheme.ink2 }

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 1
                            Label {
                                Layout.fillWidth: true
                                text: sheet.folderBasename(folderRow.modelData)
                                textFormat: Text.PlainText
                                color: AppTheme.ink1
                                font.pixelSize: 13
                                font.weight: Font.Medium
                                elide: Text.ElideRight
                            }
                            Label {
                                Layout.fillWidth: true
                                text: folderRow.modelData
                                textFormat: Text.PlainText
                                color: AppTheme.ink3
                                font.pixelSize: 11
                                elide: Text.ElideMiddle
                            }
                        }

                        IconButton {
                            glyph: Icons.trash
                            tone: AppTheme.ink2
                            tip: qsTr("Stop watching folder (files stay on disk)")
                            onClicked: {
                                const p = folderRow.modelData
                                AppLibrary.removeFolder(p)
                                if (sheet.toastHost)
                                    sheet.toastHost.show(qsTr("Stopped watching “%1”").arg(sheet.folderBasename(p)))
                            }
                        }
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.topMargin: 6
                spacing: 8

                TextButton {
                    primary: true
                    glyph: Icons.plus
                    text: qsTr("Add folder…")
                    onClicked: AppPicker.chooseFolders()
                }
                TextButton {
                    glyph: Icons.book
                    text: qsTr("Add books…")
                    onClicked: AppPicker.chooseBooks()
                }
                Item { Layout.fillWidth: true }
                TextButton {
                    glyph: sheet.refreshIcon
                    enabled: !AppLibrary.scanning
                    text: AppLibrary.scanning ? qsTr("Scanning…") : qsTr("Rescan")
                    onClicked: AppLibrary.rescan()
                }
            }
        }
    }
}
