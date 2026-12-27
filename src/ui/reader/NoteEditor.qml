pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ClothboundCore
import "../components"

import "../components/Ui.js" as Ui

// A note on a highlight: the words it's about, and what you thought.
// Ctrl+Enter keeps it; Escape leaves it as it was.
FocusScope {
    id: editor

    property bool open: false
    property Item bounds: parent
    property var look
    property int markId: 0
    property string markUuid: ""
    property string originalNote: ""
    property bool stale: false
    property bool removed: false
    property bool saveFailed: false
    property string quote: ""

    signal closed()

    Accessible.role: Accessible.Dialog
    Accessible.name: qsTr("Note editor")

    function show(id) {
        const mark = AppMarks.mark(id)
        if (!mark || !mark.id)
            return
        editor.markId = id
        editor.markUuid = mark.uuid
        editor.originalNote = String(mark.note || "")
        editor.stale = false
        editor.removed = false
        editor.saveFailed = false
        editor.quote = String(mark.text || "")
        input.text = editor.originalNote
        inputScroll.contentY = 0
        editor.open = true
        input.forceActiveFocus()
        input.cursorPosition = input.length
    }
    function save() {
        if (!editor.open || editor.stale)
            return
        AppMarks.setNote(editor.markId, input.text)
        if (AppMarks.mark(editor.markId).note !== input.text.trim()) {
            editor.saveFailed = true
            return
        }
        editor.close()
    }
    // Leave a draft available to copy if sync removes the mark or changes
    // the note underneath it. Ctrl+Enter and Keep share the same guard.
    Connections {
        target: AppMarks
        enabled: editor.open
        function onChanged() {
            const mark = AppMarks.mark(editor.markId)
            editor.removed = !mark.id || mark.uuid !== editor.markUuid
            editor.stale = editor.removed || mark.note !== editor.originalNote
        }
    }
    function close() {
        if (!editor.open)
            return
        editor.open = false
        editor.closed()
    }

    visible: editor.open
    width: Math.min(bounds ? bounds.width - 48 : 520, 520)
    height: Math.min(bounds ? Math.max(220, bounds.height - 48) : 520, column.implicitHeight + 36)

    // Soft elevation shadow.
    Rectangle {
        z: -2
        anchors.fill: parent
        anchors.leftMargin: -4
        anchors.rightMargin: -4
        anchors.topMargin: 10
        anchors.bottomMargin: -16
        radius: cardBg.radius > 0 ? cardBg.radius + 4 : 0
        color: "black"
        opacity: (editor.look && editor.look.dark) ? 0.42 : 0.14
    }
    Rectangle {
        z: -1
        anchors.fill: parent
        anchors.topMargin: 4
        anchors.bottomMargin: -6
        radius: cardBg.radius
        color: "black"
        opacity: (editor.look && editor.look.dark) ? 0.30 : 0.08
    }

    Rectangle {
        id: cardBg
        anchors.fill: parent
        radius: Ui.radius(12, AppTheme.radius)
        color: editor.look ? editor.look.popover : AppTheme.overlay
        border.width: 1
        border.color: editor.look ? editor.look.line : AppTheme.separator
        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.AllButtons
            onWheel: (wheel) => { wheel.accepted = true }
        }
    }

    ColumnLayout {
        id: column
        x: 18
        y: 18
        width: parent.width - 36
        spacing: 12

        Label {
            Layout.fillWidth: true
            text: "“" + editor.quote + "”"
            color: editor.look ? editor.look.muted : AppTheme.ink3
            font.family: "Literata"
            font.italic: true
            font.pixelSize: 14
            wrapMode: Text.Wrap
            maximumLineCount: 4
            elide: Text.ElideRight
        }
        Rectangle {
            Layout.fillWidth: true
            readonly property real maxEditorHeight: Math.max(120, Math.min(320, (editor.bounds ? editor.bounds.height : 640) - 240))
            implicitHeight: Math.min(maxEditorHeight, Math.max(108, input.implicitHeight + 20))
            radius: Ui.radius(7, AppTheme.radius)
            color: Ui.tint(editor.look ? editor.look.fg : AppTheme.ink1, 0.05)
            border.width: input.activeFocus ? 1.5 : 1
            border.color: input.activeFocus
                          ? (editor.look ? editor.look.link : AppTheme.accentInk)
                          : (editor.look ? editor.look.line : AppTheme.separator)
            clip: true

            Flickable {
                id: inputScroll
                anchors.fill: parent
                anchors.margins: 10
                clip: true
                contentWidth: width
                contentHeight: input.implicitHeight
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                TextEdit {
                    id: input
                    width: inputScroll.width
                    height: Math.max(inputScroll.height, implicitHeight)
                    color: editor.look ? editor.look.fg : AppTheme.ink1
                    selectionColor: Ui.tint(editor.look ? editor.look.link : AppTheme.accentInk, 0.4)
                    selectedTextColor: editor.look ? editor.look.fg : AppTheme.ink1
                    font.pixelSize: 13
                    wrapMode: TextEdit.Wrap
                    Accessible.role: Accessible.EditableText
                    Accessible.name: qsTr("Note text")
                    onCursorRectangleChanged: {
                        if (cursorRectangle.y < inputScroll.contentY)
                            inputScroll.contentY = cursorRectangle.y
                        else if (cursorRectangle.y + cursorRectangle.height > inputScroll.contentY + inputScroll.height)
                            inputScroll.contentY = cursorRectangle.y + cursorRectangle.height - inputScroll.height
                    }
                    Keys.onPressed: (event) => {
                        if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter) && (event.modifiers & Qt.ControlModifier)) {
                            editor.save()
                            event.accepted = true
                        } else if (event.key === Qt.Key_Escape) {
                            editor.close()
                            event.accepted = true
                        }
                    }
                    Label {
                        visible: !input.text
                        text: qsTr("What you thought…")
                        color: editor.look ? editor.look.muted : AppTheme.ink3
                        font.pixelSize: 13
                    }
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Row {
                Layout.fillWidth: true
                spacing: 6
                KeyHint {
                    visible: !editor.stale && !editor.saveFailed
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("Ctrl ↵")
                    keycap: true
                }
                Label {
                    anchors.verticalCenter: parent.verticalCenter
                    text: editor.removed ? qsTr("Highlight removed")
                          : editor.stale || editor.saveFailed ? qsTr("Could not save notes") : qsTr("to keep it")
                    color: editor.look ? editor.look.muted : AppTheme.ink3
                    font.pixelSize: 12
                }
            }
            TextButton {
                ghost: true
                look: editor.look
                text: qsTr("Cancel")
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("Cancel note")
                onClicked: editor.close()
            }
            TextButton {
                primary: true
                look: editor.look
                text: editor.stale ? qsTr("Copy") : qsTr("Keep")
                Accessible.role: Accessible.Button
                Accessible.name: editor.stale ? qsTr("Copy") : qsTr("Save note")
                onClicked: {
                    if (editor.stale)
                        AppReader.copyText(input.text)
                    else
                        editor.save()
                }
            }
        }
    }
}
