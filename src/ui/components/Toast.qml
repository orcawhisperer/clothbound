pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import ClothboundCore

import "Ui.js" as Ui

// A short message at the bottom of the window, with an optional action (Undo)
// and an optional keycap hint ("Enter"). Goes away by itself; Ctrl+Z runs the
// action while it shows.
Rectangle {
    id: toast

    property string message
    property string actionText
    property var action: null
    property string hint: ""

    // Supports:
    //   show(text)
    //   show(text, undoFn[, hintText])
    //   show(text, label, callback[, hintText])
    //   show(text, "", hintText)
    function show(text, a, b, c) {
        message = text
        if (typeof a === "function") {
            actionText = qsTr("Undo")
            action = a
            hint = (typeof b === "string") ? b : ""
        } else {
            actionText = a || ""
            action = (typeof b === "function") ? b : null
            hint = (typeof b === "string") ? b : ((typeof c === "string") ? c : "")
        }
        shown = true
        timer.restart()
    }
    function hide() { shown = false }
    function runAction() {
        if (!shown || !action)
            return false
        const callback = action
        hide()
        callback()
        return true
    }

    property bool shown: false
    property real bottomClearance: 28

    anchors.horizontalCenter: parent ? parent.horizontalCenter : undefined
    y: (parent ? parent.height : 0) - (shown || AppTheme.reducedMotion ? height + bottomClearance : -height)
    Behavior on y {
        enabled: !AppTheme.reducedMotion
        NumberAnimation { duration: 280; easing.type: Easing.OutQuart }
    }
    opacity: shown ? 1 : 0
    Behavior on opacity {
        enabled: !AppTheme.reducedMotion
        NumberAnimation { duration: AppTheme.reducedMotion ? 0 : 160 }
    }
    visible: opacity > 0
    z: 50
    Accessible.role: Accessible.AlertMessage
    Accessible.name: message

    width: Math.min(row.implicitWidth + 28, Math.max(120, (parent ? parent.width : 480) - 48))
    height: 42
    radius: Ui.radius(12, AppTheme.radius)
    color: AppTheme.overlay
    border.width: 1
    border.color: Ui.tint(AppTheme.ink1, 0.08)

    // Soft floating elevation shadow.
    Rectangle {
        z: -1
        anchors.fill: parent
        anchors.topMargin: 8
        anchors.margins: -3
        radius: toast.radius > 0 ? toast.radius + 3 : 0
        color: AppTheme.shadow
        opacity: 0.45
    }

    Timer {
        id: timer
        interval: 5000
        onTriggered: toast.hide()
    }

    Row {
        id: row
        anchors.centerIn: parent
        spacing: 12
        Label {
            anchors.verticalCenter: parent.verticalCenter
            width: Math.min(implicitWidth, Math.max(80, (toast.parent ? toast.parent.width : 480) - 200))
            text: toast.message
            textFormat: Text.PlainText
            color: AppTheme.ink1
            font.pixelSize: 13
            elide: Text.ElideMiddle
        }
        AbstractButton {
            visible: toast.actionText !== ""
            anchors.verticalCenter: parent.verticalCenter
            hoverEnabled: true
            focusPolicy: Qt.NoFocus
            Accessible.role: Accessible.Button
            Accessible.name: toast.actionText
            contentItem: Label {
                text: toast.actionText
                color: AppTheme.accentInk
                font.pixelSize: 13
                font.weight: Font.DemiBold
            }
            background: Item {}
            onClicked: toast.runAction()
            HoverHandler { cursorShape: Qt.PointingHandCursor }
        }
        KeyHint {
            visible: toast.hint !== ""
            anchors.verticalCenter: parent.verticalCenter
            text: toast.hint
            keycap: true
        }
    }
}
