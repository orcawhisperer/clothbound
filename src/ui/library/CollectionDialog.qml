pragma ComponentBehavior: Bound

import ClothboundCore
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../components"

import "../components/Ui.js" as Ui

// Create / Rename Collection modal dialog for LibraryView.
FocusScope {
    id: dialog

    property bool open: false
    property int editingId: 0
    property var toastHost: null

    signal created(int collectionId, string name)
    signal renamed(int collectionId, string name)
    signal closed()

    function showCreate() {
        dialog.editingId = 0
        colNameInput.text = ""
        dialog.open = true
        colNameInput.forceActiveFocus()
    }
    function showRename(id, currentName) {
        dialog.editingId = id
        colNameInput.text = currentName || ""
        dialog.open = true
        colNameInput.forceActiveFocus()
        colNameInput.selectAll()
    }
    function close() {
        if (!dialog.open)
            return
        dialog.open = false
        dialog.closed()
    }
    function submit() {
        const name = colNameInput.text.trim()
        if (name === "")
            return
        if (dialog.editingId > 0) {
            if (AppLibrary.renameCollection(dialog.editingId, name)) {
                if (dialog.toastHost)
                    dialog.toastHost.show(qsTr("Renamed collection to “%1”").arg(name))
                dialog.renamed(dialog.editingId, name)
            }
        } else {
            const id = AppLibrary.createCollection(name)
            if (id > 0) {
                if (dialog.toastHost)
                    dialog.toastHost.show(qsTr("Created collection “%1”").arg(name))
                dialog.created(id, name)
            }
        }
        dialog.close()
    }

    anchors.fill: parent
    visible: dialog.open
    Accessible.role: Accessible.Dialog
    Accessible.name: dialog.editingId > 0 ? qsTr("Rename collection") : qsTr("New collection")
    Keys.onEscapePressed: dialog.close()

    Rectangle {
        anchors.fill: parent
        color: AppTheme.scrim
        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.AllButtons
            onPressed: dialog.close()
            onWheel: (wheel) => wheel.accepted = true
        }
    }

    Rectangle {
        anchors.centerIn: parent
        width: Math.min(dialog.width - 48, 380)
        height: dialogCol.implicitHeight + 40
        radius: Ui.radius(14, AppTheme.radius)
        color: AppTheme.raised
        border.color: Ui.tint(AppTheme.ink1, 0.10)

        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.AllButtons
            onWheel: (wheel) => wheel.accepted = true
        }

        ColumnLayout {
            id: dialogCol
            anchors.fill: parent
            anchors.margins: 20
            spacing: 12

            Label {
                text: dialog.editingId > 0 ? qsTr("Rename collection") : qsTr("New collection")
                color: AppTheme.ink1
                font.pixelSize: 15
                font.weight: Font.DemiBold
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 36
                radius: Ui.radius(7, AppTheme.radius)
                color: Ui.tint(AppTheme.ink1, 0.06)
                border.width: 1.5
                border.color: AppTheme.accent

                TextInput {
                    id: colNameInput
                    anchors.fill: parent
                    anchors.leftMargin: 12
                    anchors.rightMargin: 12
                    verticalAlignment: TextInput.AlignVCenter
                    color: AppTheme.ink1
                    font.pixelSize: 13
                    selectByMouse: true
                    Accessible.role: Accessible.EditableText
                    Accessible.name: qsTr("Collection name")
                    Keys.onReturnPressed: dialog.submit()
                    Keys.onEnterPressed: dialog.submit()
                    Keys.onEscapePressed: dialog.close()
                    Text {
                        anchors.fill: parent
                        verticalAlignment: Text.AlignVCenter
                        visible: colNameInput.text === ""
                        text: qsTr("e.g. Favorites, Science Fiction…")
                        color: AppTheme.ink4
                        font: colNameInput.font
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                TextButton {
                    ghost: true
                    text: qsTr("Cancel")
                    onClicked: dialog.close()
                }
                TextButton {
                    primary: true
                    enabled: colNameInput.text.trim() !== ""
                    text: dialog.editingId > 0 ? qsTr("Save") : qsTr("Create")
                    onClicked: dialog.submit()
                }
            }
        }
    }
}
