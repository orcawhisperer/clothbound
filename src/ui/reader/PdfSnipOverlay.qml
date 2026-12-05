pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import ClothboundCore
import "../components"

import "../components/Icons.js" as Icons
import "../components/Ui.js" as Ui

// Visual "Snip & Explain" drag-region selector overlay for PDFs:
// frosted 4-pane cutout highlighting the selected region, floating
// action bar (Explain / Copy LaTeX / Extract Table / Ask + custom prompt),
// and Escape / right-click cancellation.
Item {
    id: snipOverlay

    property Item viewportItem: null
    property var look: null
    property bool snipMode: false

    property bool dragging: false
    property bool hasRect: false
    property bool actionBarOpen: false
    property bool promptOpen: false
    property real startX: 0
    property real startY: 0
    property rect box: Qt.rect(0, 0, 0, 0)
    property int targetPage: -1
    property rect normBox: Qt.rect(0, 0, 0, 0)

    readonly property color scrimColor: snipOverlay.look && snipOverlay.look.dark
                                        ? Qt.rgba(6 / 255, 7 / 255, 10 / 255, 0.44)
                                        : Qt.rgba(16 / 255, 15 / 255, 13 / 255, 0.30)
    readonly property color accentColor: snipOverlay.look ? snipOverlay.look.link : AppTheme.accent

    signal regionDragged(real rx, real ry, real rw, real rh)
    signal actionSubmitted(int page, real nx, real ny, real nw, real nh, string action, string customPrompt)
    signal cancelRequested()

    visible: snipOverlay.snipMode
    Accessible.role: Accessible.Dialog
    Accessible.name: qsTr("Snip region selector")

    function resetRect() {
        snipOverlay.dragging = false
        snipOverlay.hasRect = false
        snipOverlay.actionBarOpen = false
        snipOverlay.promptOpen = false
        snipOverlay.box = Qt.rect(0, 0, 0, 0)
        snipOverlay.targetPage = -1
        snipOverlay.normBox = Qt.rect(0, 0, 0, 0)
        snipPromptInput.text = ""
    }

    function setResolvedRegion(pageIndex, screenRect, normalizedRect) {
        snipOverlay.box = screenRect
        snipOverlay.targetPage = pageIndex
        snipOverlay.normBox = normalizedRect
        snipOverlay.hasRect = true
        snipOverlay.promptOpen = false
        snipOverlay.actionBarOpen = true
        snipBar.place()
    }

    // Match a dragged screen box against visible PdfPageTile items and lock
    // onto the page with the largest overlap.
    function resolveAgainst(surfaceItem, pageTiles, rx, ry, rw, rh) {
        if (!surfaceItem || !pageTiles || !pageTiles.length) {
            snipOverlay.resetRect()
            return
        }
        let bestTile = null
        let bestIx1 = 0
        let bestIy1 = 0
        let bestIx2 = 0
        let bestIy2 = 0
        let bestArea = 36
        for (let i = 0; i < pageTiles.length; ++i) {
            const p = pageTiles[i] as PdfPageTile
            if (!p)
                continue
            const tl = p.mapFromItem(surfaceItem, rx, ry)
            const br = p.mapFromItem(surfaceItem, rx + rw, ry + rh)
            const ix1 = Math.max(0, Math.min(p.width, Math.min(tl.x, br.x)))
            const iy1 = Math.max(0, Math.min(p.height, Math.min(tl.y, br.y)))
            const ix2 = Math.max(0, Math.min(p.width, Math.max(tl.x, br.x)))
            const iy2 = Math.max(0, Math.min(p.height, Math.max(tl.y, br.y)))
            const area = (ix2 - ix1) * (iy2 - iy1)
            if (area > bestArea) {
                bestArea = area
                bestTile = p
                bestIx1 = ix1
                bestIy1 = iy1
                bestIx2 = ix2
                bestIy2 = iy2
            }
        }
        if (!bestTile) {
            snipOverlay.resetRect()
            return
        }
        const nx1 = Math.max(0, Math.min(1, bestTile.toPageX(bestIx1)))
        const ny1 = Math.max(0, Math.min(1, bestTile.toPageY(bestIy1)))
        const nx2 = Math.max(nx1, Math.min(1, bestTile.toPageX(bestIx2)))
        const ny2 = Math.max(ny1, Math.min(1, bestTile.toPageY(bestIy2)))
        if (nx2 - nx1 <= 0.002 || ny2 - ny1 <= 0.002) {
            snipOverlay.resetRect()
            return
        }
        const stl = bestTile.mapToItem(surfaceItem, bestIx1, bestIy1)
        const sbr = bestTile.mapToItem(surfaceItem, bestIx2, bestIy2)
        const bx = Math.round(stl.x)
        const by = Math.round(stl.y)
        const bw = Math.max(12, Math.round(sbr.x) - bx)
        const bh = Math.max(12, Math.round(sbr.y) - by)
        snipOverlay.setResolvedRegion(bestTile.page, Qt.rect(bx, by, bw, bh), Qt.rect(nx1, ny1, nx2 - nx1, ny2 - ny1))
    }

    function placeBar() {
        if (snipOverlay.actionBarOpen)
            snipBar.place()
    }

    function triggerAction(action, customPrompt) {
        if (snipOverlay.targetPage < 0 || snipOverlay.normBox.width <= 0.0005 || snipOverlay.normBox.height <= 0.0005) {
            snipOverlay.cancelRequested()
            return
        }
        const page = snipOverlay.targetPage
        const nx = snipOverlay.normBox.x
        const ny = snipOverlay.normBox.y
        const nw = snipOverlay.normBox.width
        const nh = snipOverlay.normBox.height
        const promptText = customPrompt ? String(customPrompt) : ""
        snipOverlay.cancelRequested()
        snipOverlay.actionSubmitted(page, nx, ny, nw, nh, action, promptText)
    }

    onWidthChanged: snipOverlay.placeBar()
    onHeightChanged: snipOverlay.placeBar()

    // Translucent scrim: full-surface before drag, 4-rectangle frosted cutout
    // during/after drag so the snipped region shines at 100% full brightness.
    Rectangle {
        visible: !snipOverlay.hasRect
        anchors.fill: parent
        color: snipOverlay.scrimColor
    }
    Rectangle {
        visible: snipOverlay.hasRect
        x: 0
        y: 0
        width: snipOverlay.width
        height: Math.max(0, snipOverlay.box.y)
        color: snipOverlay.scrimColor
    }
    Rectangle {
        visible: snipOverlay.hasRect
        x: 0
        y: snipOverlay.box.y + snipOverlay.box.height
        width: snipOverlay.width
        height: Math.max(0, snipOverlay.height - (snipOverlay.box.y + snipOverlay.box.height))
        color: snipOverlay.scrimColor
    }
    Rectangle {
        visible: snipOverlay.hasRect
        x: 0
        y: snipOverlay.box.y
        width: Math.max(0, snipOverlay.box.x)
        height: snipOverlay.box.height
        color: snipOverlay.scrimColor
    }
    Rectangle {
        visible: snipOverlay.hasRect
        x: snipOverlay.box.x + snipOverlay.box.width
        y: snipOverlay.box.y
        width: Math.max(0, snipOverlay.width - (snipOverlay.box.x + snipOverlay.box.width))
        height: snipOverlay.box.height
        color: snipOverlay.scrimColor
    }

    // Crosshair drag surface covering the reading stage while in snip mode.
    MouseArea {
        id: snipDrag
        anchors.fill: parent
        z: 1
        hoverEnabled: true
        preventStealing: true
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        cursorShape: Qt.CrossCursor
        onWheel: (wheel) => { wheel.accepted = true }
        onPressed: (event) => {
            if (snipOverlay.viewportItem)
                snipOverlay.viewportItem.forceActiveFocus()
            if (event.button === Qt.RightButton) {
                snipOverlay.cancelRequested()
                return
            }
            snipOverlay.actionBarOpen = false
            snipOverlay.promptOpen = false
            snipOverlay.dragging = true
            snipOverlay.hasRect = false
            snipOverlay.startX = Math.max(0, Math.min(snipOverlay.width, event.x))
            snipOverlay.startY = Math.max(0, Math.min(snipOverlay.height, event.y))
            snipOverlay.box = Qt.rect(snipOverlay.startX, snipOverlay.startY, 0, 0)
        }
        onPositionChanged: (event) => {
            if (!snipOverlay.dragging)
                return
            const cx = Math.max(0, Math.min(snipOverlay.width, event.x))
            const cy = Math.max(0, Math.min(snipOverlay.height, event.y))
            const rx = Math.round(Math.min(snipOverlay.startX, cx))
            const ry = Math.round(Math.min(snipOverlay.startY, cy))
            const rw = Math.round(Math.abs(cx - snipOverlay.startX))
            const rh = Math.round(Math.abs(cy - snipOverlay.startY))
            snipOverlay.box = Qt.rect(rx, ry, rw, rh)
            snipOverlay.hasRect = rw >= 6 && rh >= 6
        }
        onReleased: (event) => {
            if (event.button === Qt.RightButton || !snipOverlay.dragging)
                return
            snipOverlay.dragging = false
            if (!snipOverlay.hasRect || snipOverlay.box.width < 14 || snipOverlay.box.height < 14) {
                snipOverlay.resetRect()
                return
            }
            snipOverlay.regionDragged(snipOverlay.box.x, snipOverlay.box.y, snipOverlay.box.width, snipOverlay.box.height)
        }
    }

    // Crisp accent frame & L-shaped corner markers around the un-dimmed cutout.
    Item {
        id: cutoutFrame
        z: 2
        visible: snipOverlay.hasRect
        x: snipOverlay.box.x
        y: snipOverlay.box.y
        width: snipOverlay.box.width
        height: snipOverlay.box.height
        readonly property real arm: Math.min(12, Math.max(6, Math.min(cutoutFrame.width, cutoutFrame.height) / 3))

        Rectangle {
            anchors.fill: parent
            anchors.margins: -1
            color: "transparent"
            border.width: 1
            border.color: Qt.rgba(1, 1, 1, 0.55)
        }
        Rectangle {
            anchors.fill: parent
            color: "transparent"
            border.width: 1.5
            border.color: snipOverlay.accentColor
        }

        // Top-left corner marker
        Rectangle { x: -1; y: -1; width: cutoutFrame.arm; height: 2.5; radius: 1; color: snipOverlay.accentColor }
        Rectangle { x: -1; y: -1; width: 2.5; height: cutoutFrame.arm; radius: 1; color: snipOverlay.accentColor }
        // Top-right corner marker
        Rectangle { x: cutoutFrame.width - cutoutFrame.arm + 1; y: -1; width: cutoutFrame.arm; height: 2.5; radius: 1; color: snipOverlay.accentColor }
        Rectangle { x: cutoutFrame.width - 1.5; y: -1; width: 2.5; height: cutoutFrame.arm; radius: 1; color: snipOverlay.accentColor }
        // Bottom-left corner marker
        Rectangle { x: -1; y: cutoutFrame.height - 1.5; width: cutoutFrame.arm; height: 2.5; radius: 1; color: snipOverlay.accentColor }
        Rectangle { x: -1; y: cutoutFrame.height - cutoutFrame.arm + 1; width: 2.5; height: cutoutFrame.arm; radius: 1; color: snipOverlay.accentColor }
        // Bottom-right corner marker
        Rectangle { x: cutoutFrame.width - cutoutFrame.arm + 1; y: cutoutFrame.height - 1.5; width: cutoutFrame.arm; height: 2.5; radius: 1; color: snipOverlay.accentColor }
        Rectangle { x: cutoutFrame.width - 1.5; y: cutoutFrame.height - cutoutFrame.arm + 1; width: 2.5; height: cutoutFrame.arm; radius: 1; color: snipOverlay.accentColor }
    }

    // Unobtrusive top hint pill.
    Rectangle {
        id: snipHintPill
        z: 3
        anchors.top: parent.top
        anchors.topMargin: 16
        anchors.horizontalCenter: parent.horizontalCenter
        height: 34
        width: Math.min(snipOverlay.width - 32, snipHintRow.implicitWidth + 24)
        radius: Ui.radius(17, AppTheme.radius)
        color: Qt.rgba(26 / 255, 25 / 255, 23 / 255, 0.92)
        border.width: 1
        border.color: Qt.rgba(1, 1, 1, 0.12)
        opacity: (snipBar.visible && snipBar.y < 66) ? 0.0 : 1.0
        visible: snipHintPill.opacity > 0.01
        Behavior on opacity { NumberAnimation { duration: AppTheme.reducedMotion ? 0 : 120; easing.type: Easing.OutCubic } }

        Row {
            id: snipHintRow
            anchors.centerIn: parent
            spacing: 8
            Glyph {
                anchors.verticalCenter: parent.verticalCenter
                width: 14
                height: 14
                stroke: 1.9
                path: "M4 8.5 V5.5 Q4 4 5.5 4 H8.5 M15.5 4 H18.5 Q20 4 20 5.5 V8.5 M20 15.5 V18.5 Q20 20 18.5 20 H15.5 M8.5 20 H5.5 Q4 20 4 18.5 V15.5 M12 9 V15 M9 12 H15"
                color: "#F2EFE9"
            }
            Label {
                anchors.verticalCenter: parent.verticalCenter
                text: qsTr("Drag over an equation, chart, or table · Esc to cancel")
                color: "#F2EFE9"
                font.pixelSize: 12
                font.weight: Font.Medium
                elide: Text.ElideRight
                width: Math.min(implicitWidth, snipOverlay.width - 78)
            }
        }
    }

    // Sleek floating Snip Action Bar anchored beside the cutout (strictly viewport-clamped).
    Rectangle {
        id: snipBar
        z: 4
        visible: snipOverlay.actionBarOpen && snipOverlay.hasRect
        width: Math.min(Math.max(snipOverlay.promptOpen ? 360 : 0, snipBarRow.implicitWidth + 14), Math.max(220, snipOverlay.width - 24))
        height: snipOverlay.promptOpen ? 84 : 40
        radius: Ui.radius(12, AppTheme.radius)
        color: snipOverlay.look ? snipOverlay.look.popover : "#FDFAF3"
        border.width: 1
        border.color: snipOverlay.look && snipOverlay.look.dark ? Qt.rgba(1, 1, 1, 0.11) : (snipOverlay.look ? snipOverlay.look.line : "#D8D2C6")
        transformOrigin: Item.Top
        Accessible.role: Accessible.ToolBar
        Accessible.name: qsTr("Snip actions")

        onVisibleChanged: {
            if (snipBar.visible) {
                snipBar.place()
                if (!AppTheme.reducedMotion) {
                    snipBarAnim.restart()
                } else {
                    snipBar.opacity = 1
                    snipBar.scale = 1
                }
            }
        }
        onWidthChanged: if (snipBar.visible) snipBar.place()
        onHeightChanged: if (snipBar.visible) snipBar.place()

        ParallelAnimation {
            id: snipBarAnim
            NumberAnimation { target: snipBar; property: "opacity"; from: 0.0; to: 1.0; duration: 120; easing.type: Easing.OutCubic }
            NumberAnimation { target: snipBar; property: "scale"; from: 0.96; to: 1.0; duration: 130; easing.type: Easing.OutCubic }
        }

        function place() {
            const margin = 12
            const w = snipBar.width
            const h = snipBar.height
            const maxX = Math.max(margin, snipOverlay.width - w - margin)
            const maxY = Math.max(margin, snipOverlay.height - h - margin)
            const cx = snipOverlay.box.x + snipOverlay.box.width / 2
            snipBar.x = Math.max(margin, Math.min(maxX, cx - w / 2))
            const below = snipOverlay.box.y + snipOverlay.box.height + 10
            const above = snipOverlay.box.y - h - 10
            if (below + h <= snipOverlay.height - margin)
                snipBar.y = Math.max(margin, below)
            else if (above >= margin)
                snipBar.y = Math.min(maxY, above)
            else
                snipBar.y = Math.max(margin, Math.min(maxY, snipOverlay.box.y + snipOverlay.box.height - h - 10))
        }

        // Layered elevation shadow matching SelectionBar.
        Rectangle {
            z: -2
            anchors.fill: parent
            anchors.leftMargin: -4
            anchors.rightMargin: -4
            anchors.topMargin: 8
            anchors.bottomMargin: -14
            radius: snipBar.radius > 0 ? snipBar.radius + 4 : 0
            color: "black"
            opacity: snipOverlay.look && snipOverlay.look.dark ? 0.36 : 0.12
        }
        Rectangle {
            z: -1
            anchors.fill: parent
            anchors.topMargin: 3
            anchors.bottomMargin: -5
            radius: snipBar.radius
            color: "black"
            opacity: snipOverlay.look && snipOverlay.look.dark ? 0.28 : 0.08
        }

        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.AllButtons
            onWheel: (wheel) => { wheel.accepted = true }
        }

        component SnipAction: AbstractButton {
            id: snipBtn
            property bool accent: false
            property bool muted: false
            property string iconPath: ""
            anchors.verticalCenter: parent.verticalCenter
            implicitHeight: 28
            implicitWidth: snipBtnRow.implicitWidth + 16
            hoverEnabled: true
            focusPolicy: Qt.NoFocus
            Accessible.role: Accessible.Button
            Accessible.name: snipBtn.text
            HoverHandler { cursorShape: Qt.PointingHandCursor }
            background: Rectangle {
                radius: Ui.radius(7, AppTheme.radius)
                color: snipBtn.accent
                       ? (snipBtn.pressed ? Ui.tint(snipOverlay.accentColor, 0.24)
                          : snipBtn.hovered ? Ui.tint(snipOverlay.accentColor, 0.18)
                          : Ui.tint(snipOverlay.accentColor, 0.12))
                       : (snipBtn.pressed ? Ui.tint(snipOverlay.look ? snipOverlay.look.fg : "#26221D", 0.14)
                          : snipBtn.hovered ? Ui.tint(snipOverlay.look ? snipOverlay.look.fg : "#26221D", 0.08)
                          : "transparent")
                Behavior on color { enabled: !AppTheme.reducedMotion; ColorAnimation { duration: 90 } }
            }
            contentItem: Item {
                Row {
                    id: snipBtnRow
                    anchors.centerIn: parent
                    spacing: 5
                    Glyph {
                        visible: snipBtn.iconPath !== ""
                        anchors.verticalCenter: parent.verticalCenter
                        width: 13
                        height: 13
                        stroke: 1.9
                        path: snipBtn.iconPath
                        color: snipBtn.accent ? snipOverlay.accentColor : (snipOverlay.look ? snipOverlay.look.fg : "#26221D")
                    }
                    Label {
                        anchors.verticalCenter: parent.verticalCenter
                        text: snipBtn.text
                        color: snipBtn.accent ? snipOverlay.accentColor
                               : snipBtn.muted ? (snipOverlay.look ? snipOverlay.look.muted : "#6E665A")
                               : (snipOverlay.look ? snipOverlay.look.fg : "#26221D")
                        font.pixelSize: 13
                        font.weight: snipBtn.accent ? Font.DemiBold : Font.Medium
                    }
                }
            }
        }

        Column {
            anchors.fill: parent
            spacing: 0

            Flickable {
                id: snipBarScroll
                width: parent.width - 12
                x: 6
                height: 40
                clip: true
                interactive: snipBarScroll.contentWidth > snipBarScroll.width
                contentWidth: snipBarRow.implicitWidth
                contentHeight: snipBarScroll.height
                boundsBehavior: Flickable.StopAtBounds

                Row {
                    id: snipBarRow
                    x: Math.max(0, (snipBarScroll.width - snipBarRow.width) / 2)
                    y: (40 - snipBarRow.height) / 2
                    spacing: 2

                    SnipAction {
                        accent: true
                        iconPath: Icons.sparkle
                        text: qsTr("Explain")
                        onClicked: snipOverlay.triggerAction("explain", "")
                    }
                    SnipAction {
                        text: qsTr("Copy LaTeX")
                        onClicked: snipOverlay.triggerAction("latex", "")
                    }
                    SnipAction {
                        text: qsTr("Extract Table")
                        onClicked: snipOverlay.triggerAction("table", "")
                    }
                    SnipAction {
                        text: qsTr("Ask…")
                        onClicked: {
                            if (!snipOverlay.promptOpen) {
                                snipOverlay.promptOpen = true
                                snipPromptInput.forceActiveFocus()
                            } else {
                                snipOverlay.triggerAction("ask", snipPromptInput.text.trim())
                            }
                        }
                    }
                    Item {
                        anchors.verticalCenter: parent.verticalCenter
                        width: 9
                        height: 18
                        Rectangle {
                            anchors.centerIn: parent
                            width: 1
                            height: 18
                            color: snipOverlay.look && snipOverlay.look.dark ? Qt.rgba(1, 1, 1, 0.10) : (snipOverlay.look ? snipOverlay.look.line : "#D8D2C6")
                        }
                    }
                    SnipAction {
                        muted: true
                        text: qsTr("Cancel")
                        onClicked: snipOverlay.cancelRequested()
                    }
                }
            }

            Rectangle {
                visible: snipOverlay.promptOpen
                width: parent.width
                height: 1
                color: snipOverlay.look && snipOverlay.look.dark ? Qt.rgba(1, 1, 1, 0.08) : (snipOverlay.look ? snipOverlay.look.line : "#E2DCD0")
            }

            Item {
                id: snipPromptBar
                visible: snipOverlay.promptOpen
                width: parent.width
                height: 43

                TextField {
                    id: snipPromptInput
                    anchors.left: parent.left
                    anchors.leftMargin: 8
                    anchors.right: snipSendBtn.left
                    anchors.rightMargin: 6
                    anchors.verticalCenter: parent.verticalCenter
                    height: 30
                    placeholderText: qsTr("Ask about this region…")
                    font.pixelSize: 13
                    color: snipOverlay.look ? snipOverlay.look.fg : "#26221D"
                    placeholderTextColor: snipOverlay.look ? snipOverlay.look.muted : "#6E665A"
                    selectionColor: Ui.tint(snipOverlay.accentColor, 0.28)
                    selectedTextColor: snipOverlay.look ? snipOverlay.look.fg : "#26221D"
                    background: Rectangle {
                        radius: Ui.radius(7, AppTheme.radius)
                        color: snipOverlay.look ? snipOverlay.look.bg : "#F6F1E7"
                        border.width: snipPromptInput.activeFocus ? 1.5 : 1
                        border.color: snipPromptInput.activeFocus
                                      ? snipOverlay.accentColor
                                      : (snipOverlay.look ? snipOverlay.look.line : "#D8D2C6")
                    }
                    Accessible.role: Accessible.EditableText
                    Accessible.name: qsTr("Custom prompt for snipped region")
                    onAccepted: snipOverlay.triggerAction("ask", snipPromptInput.text.trim())
                    Keys.onEscapePressed: (event) => {
                        event.accepted = true
                        snipOverlay.cancelRequested()
                    }
                }

                TextButton {
                    id: snipSendBtn
                    anchors.right: parent.right
                    anchors.rightMargin: 8
                    anchors.verticalCenter: parent.verticalCenter
                    size: "compact"
                    primary: true
                    look: snipOverlay.look
                    text: snipPromptInput.text.trim() !== "" ? qsTr("Send") : qsTr("Ask")
                    Accessible.role: Accessible.Button
                    Accessible.name: snipPromptInput.text.trim() !== ""
                                     ? qsTr("Send question about snipped region")
                                     : qsTr("Open snipped region in Companion")
                    onClicked: snipOverlay.triggerAction("ask", snipPromptInput.text.trim())
                }
            }
        }
    }
}
