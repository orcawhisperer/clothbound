pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import ClothboundCore
import "../components"

import "../components/Icons.js" as Icons
import "../components/Ui.js" as Ui

// Citation & Figure Peek Card (Zero-Jump Quick-Look): floating destination
// preview card for internal PDF link clicks with cropped PNG preview strip,
// text excerpt fallback, and "Jump to page" / Dismiss actions.
Item {
    id: peekRoot

    property var look: null
    property bool open: false
    property bool loading: false
    property int pendingRequestId: 0
    property var peekInfo: ({})
    property var anchorRect: null

    signal closeRequested()
    signal jumpRequested(int targetPage)

    visible: peekCard.visible

    function place() {
        peekCard.place()
    }

    function reset() {
        peekRoot.open = false
        peekRoot.loading = false
        peekRoot.pendingRequestId = 0
    }

    function beginLoading(destPage, label, anchor, reqId) {
        peekRoot.peekInfo = {
            page: destPage,
            pageLabel: label,
            imageDataUrl: "",
            excerpt: ""
        }
        peekRoot.anchorRect = anchor
        peekRoot.loading = true
        peekRoot.open = true
        peekRoot.pendingRequestId = reqId
        peekCard.place()
    }

    // Applies an async pdfPeekReady response; returns fallback page >= 0 if caller should jump directly.
    function applyResponse(requestId, info) {
        if (!peekRoot.open || requestId !== peekRoot.pendingRequestId)
            return -1
        peekRoot.loading = false
        if (!info || info.page === undefined) {
            const fallbackPage = peekRoot.peekInfo && peekRoot.peekInfo.page !== undefined ? peekRoot.peekInfo.page : -1
            peekRoot.reset()
            return fallbackPage
        }
        peekRoot.peekInfo = info
        peekCard.place()
        return -1
    }

    onWidthChanged: {
        if (peekRoot.open)
            peekCard.place()
    }
    onHeightChanged: {
        if (peekRoot.open)
            peekCard.place()
    }

    MouseArea {
        id: peekBackdrop
        anchors.fill: parent
        visible: peekRoot.open
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        onPressed: (event) => {
            event.accepted = true
            peekRoot.closeRequested()
        }
        onWheel: (wheel) => { wheel.accepted = true }
    }

    Rectangle {
        id: peekCard
        z: 1
        property real reveal: peekRoot.open ? 1 : 0
        readonly property string pageLabelText: peekRoot.peekInfo && peekRoot.peekInfo.pageLabel !== undefined && String(peekRoot.peekInfo.pageLabel) !== ""
                                                ? String(peekRoot.peekInfo.pageLabel)
                                                : (peekRoot.peekInfo && peekRoot.peekInfo.page !== undefined ? String(peekRoot.peekInfo.page + 1) : "")
        readonly property bool hasImage: !!(peekRoot.peekInfo && peekRoot.peekInfo.imageDataUrl && String(peekRoot.peekInfo.imageDataUrl) !== "")

        Accessible.role: Accessible.Dialog
        Accessible.name: qsTr("Page %1 reference preview").arg(peekCard.pageLabelText)

        Behavior on reveal {
            NumberAnimation {
                duration: AppTheme.reducedMotion ? 0 : 160
                easing.type: Easing.OutCubic
            }
        }
        visible: peekCard.reveal > 0.01
        opacity: peekCard.reveal
        scale: AppTheme.reducedMotion ? 1.0 : (0.96 + 0.04 * peekCard.reveal)
        transformOrigin: Item.Top
        width: Math.min(460, Math.max(280, peekRoot.width - 32))
        height: peekCol.implicitHeight
        radius: Ui.radius(14, AppTheme.radius)
        color: peekRoot.look ? peekRoot.look.popover : "#FDFAF3"
        border.width: 1
        border.color: peekRoot.look && peekRoot.look.dark ? Qt.rgba(1, 1, 1, 0.11) : (peekRoot.look ? peekRoot.look.line : "#D8D2C6")

        function place() {
            const margin = 14
            const w = Math.max(200, peekCard.width)
            const h = Math.max(120, peekCard.height)
            const maxX = Math.max(margin, peekRoot.width - w - margin)
            const maxY = Math.max(margin, peekRoot.height - h - margin)
            if (!peekRoot.anchorRect) {
                peekCard.x = Math.max(margin, Math.min(maxX, (peekRoot.width - w) / 2))
                peekCard.y = Math.max(margin, Math.min(maxY, (peekRoot.height - h) / 2))
                return
            }
            const cx = peekRoot.anchorRect.x + (peekRoot.anchorRect.width || 0) / 2
            peekCard.x = Math.max(margin, Math.min(maxX, cx - w / 2))
            const below = peekRoot.anchorRect.y + (peekRoot.anchorRect.height || 0) + 10
            const above = peekRoot.anchorRect.y - h - 10
            if (below + h <= peekRoot.height - margin)
                peekCard.y = Math.max(margin, below)
            else if (above >= margin)
                peekCard.y = Math.min(maxY, above)
            else
                peekCard.y = Math.max(margin, Math.min(maxY, below))
        }

        onWidthChanged: if (peekRoot.open) peekCard.place()
        onHeightChanged: if (peekRoot.open) peekCard.place()

        // Soft feathered two-layer drop shadow.
        Rectangle {
            z: -2
            anchors.fill: parent
            anchors.leftMargin: -6
            anchors.rightMargin: -6
            anchors.topMargin: 10
            anchors.bottomMargin: -18
            radius: peekCard.radius > 0 ? peekCard.radius + 5 : 0
            color: "black"
            opacity: peekRoot.look && peekRoot.look.dark ? 0.42 : 0.12
        }
        Rectangle {
            z: -1
            anchors.fill: parent
            anchors.topMargin: 4
            anchors.bottomMargin: -6
            radius: peekCard.radius
            color: "black"
            opacity: peekRoot.look && peekRoot.look.dark ? 0.30 : 0.08
        }

        // Absorb clicks and wheel events on the card itself.
        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.AllButtons
            onWheel: (wheel) => { wheel.accepted = true }
        }

        Column {
            id: peekCol
            width: parent.width
            spacing: 0

            // Header: Page N · Reference / Figure preview + close button.
            Item {
                width: parent.width
                height: 40

                Row {
                    id: peekHeaderRow
                    anchors.left: parent.left
                    anchors.leftMargin: 14
                    anchors.right: peekCloseBtn.left
                    anchors.rightMargin: 8
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 6

                    Label {
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("Page %1").arg(peekCard.pageLabelText)
                        color: peekRoot.look ? peekRoot.look.fg : "#26221D"
                        font.pixelSize: 13
                        font.weight: Font.DemiBold
                        font.features: ({ "tnum": 1 })
                    }
                    Label {
                        anchors.verticalCenter: parent.verticalCenter
                        text: "·"
                        color: peekRoot.look ? peekRoot.look.muted : "#6E665A"
                        font.pixelSize: 12
                    }
                    Label {
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("Reference / Figure preview")
                        color: peekRoot.look ? peekRoot.look.muted : "#6E665A"
                        font.pixelSize: 12
                        elide: Text.ElideRight
                        width: Math.max(40, peekHeaderRow.width - 96)
                    }
                }

                IconButton {
                    id: peekCloseBtn
                    anchors.right: parent.right
                    anchors.rightMargin: 8
                    anchors.verticalCenter: parent.verticalCenter
                    implicitWidth: 26
                    implicitHeight: 26
                    tabFocusable: false
                    look: peekRoot.look
                    glyph: Icons.close
                    tone: peekRoot.look ? peekRoot.look.muted : "#6E665A"
                    tip: qsTr("Dismiss (Esc)")
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("Close reference preview")
                    onClicked: peekRoot.closeRequested()
                }
            }

            Rectangle {
                width: parent.width
                height: 1
                color: peekRoot.look && peekRoot.look.dark ? Qt.rgba(1, 1, 1, 0.08) : (peekRoot.look ? peekRoot.look.line : "#E2DCD0")
            }

            // Body: theme-aware paper frame holding the live-cropped destination PNG.
            Item {
                width: parent.width
                height: peekBodyInner.implicitHeight + 20

                Column {
                    id: peekBodyInner
                    x: 12
                    y: 10
                    width: parent.width - 24
                    spacing: 8

                    Rectangle {
                        id: peekLoadingBox
                        visible: peekRoot.loading && !peekCard.hasImage
                        width: parent.width
                        height: 112
                        radius: Ui.radius(8, AppTheme.radius)
                        color: peekRoot.look && peekRoot.look.dark ? Qt.rgba(1, 1, 1, 0.04) : Qt.rgba(0, 0, 0, 0.03)
                        border.width: 1
                        border.color: peekRoot.look ? peekRoot.look.line : "#D8D2C6"
                        BusyIndicator {
                            anchors.centerIn: parent
                            running: peekLoadingBox.visible
                            implicitWidth: 24
                            implicitHeight: 24
                        }
                    }

                    Rectangle {
                        id: peekImageFrame
                        visible: peekCard.hasImage
                        width: parent.width
                        readonly property real naturalRatio: peekImage.implicitWidth > 0 && peekImage.implicitHeight > 0
                                                             ? (peekImage.implicitHeight / peekImage.implicitWidth)
                                                             : 0.44
                        height: Math.max(88, Math.min(Math.min(250, Math.max(120, peekRoot.height * 0.36)),
                                                      Math.round(peekImageFrame.width * peekImageFrame.naturalRatio)))
                        radius: Ui.radius(8, AppTheme.radius)
                        color: peekRoot.look && peekRoot.look.dark ? "#F2EFE8" : "#FFFFFF"
                        border.width: 1
                        border.color: peekRoot.look ? peekRoot.look.line : "#D8D2C6"
                        clip: true

                        Image {
                            id: peekImage
                            anchors.fill: parent
                            anchors.margins: 1
                            source: peekCard.hasImage ? String(peekRoot.peekInfo.imageDataUrl) : ""
                            fillMode: Image.PreserveAspectFit
                            smooth: true
                            mipmap: true
                            cache: false
                            opacity: peekRoot.look && peekRoot.look.dark ? 0.94 : 1.0
                        }
                    }

                    Label {
                        visible: !peekCard.hasImage && !!(peekRoot.peekInfo && peekRoot.peekInfo.excerpt)
                        width: parent.width
                        text: peekRoot.peekInfo && peekRoot.peekInfo.excerpt ? String(peekRoot.peekInfo.excerpt) : ""
                        textFormat: Text.PlainText
                        color: peekRoot.look ? peekRoot.look.fg : "#26221D"
                        font.pixelSize: 13
                        lineHeight: 1.4
                        wrapMode: Text.Wrap
                        maximumLineCount: 4
                        elide: Text.ElideRight
                    }
                }
            }

            Rectangle {
                width: parent.width
                height: 1
                color: peekRoot.look && peekRoot.look.dark ? Qt.rgba(1, 1, 1, 0.08) : (peekRoot.look ? peekRoot.look.line : "#E2DCD0")
            }

            // Footer: Jump to page <N> -> + Dismiss.
            Item {
                width: parent.width
                height: 44

                TextButton {
                    anchors.left: parent.left
                    anchors.leftMargin: 10
                    anchors.verticalCenter: parent.verticalCenter
                    size: "compact"
                    ghost: true
                    look: peekRoot.look
                    text: qsTr("Dismiss")
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("Dismiss preview")
                    onClicked: peekRoot.closeRequested()
                }

                TextButton {
                    anchors.right: parent.right
                    anchors.rightMargin: 12
                    anchors.verticalCenter: parent.verticalCenter
                    size: "compact"
                    primary: true
                    look: peekRoot.look
                    text: qsTr("Jump to page %1 →").arg(peekCard.pageLabelText)
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("Jump to page %1").arg(peekCard.pageLabelText)
                    onClicked: {
                        const targetPage = peekRoot.peekInfo && peekRoot.peekInfo.page !== undefined ? peekRoot.peekInfo.page : -1
                        peekRoot.closeRequested()
                        if (targetPage >= 0)
                            peekRoot.jumpRequested(targetPage)
                    }
                }
            }
        }
    }
}
