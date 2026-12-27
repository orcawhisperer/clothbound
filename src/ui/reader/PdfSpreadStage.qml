pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import ClothboundCore
import "../components"

// Single-page and 2-page spread Flickable reading stage with double-buffered
// page slots (zero blank flash on turns), smooth panning, wheel/pinch zoom,
// and inertia-cooled wheel page turns when unzoomed.
Item {
    id: spreadStage

    property Item viewportItem: null
    property var look: null
    property var style: ({})
    property int current: 0
    property bool spread: false
    property real zoom: 1.0
    property string fitMode: "page"
    property rect crop: Qt.rect(0, 0, 1, 1)
    property bool originalColors: false
    property string colors: ""
    property real topRoom: 54
    property real bottomRoom: 54
    property int maxBaseTextureWidth: 2048
    property bool liveResizing: false
    property int viewportRevision: 0
    property int marksVersion: 0
    property int foundVersion: 0
    property var foundHits: []
    property var foundCurrent: null
    property var speaking: ({ chapter: -1, start: 0, end: 0 })
    property var selection: null
    property var selectionRects: []
    property bool snipMode: false
    property bool peekOpen: false

    // The space for pages, cleanly between the top header and bottom progress bar.
    readonly property real roomHeight: Math.max(120, spreadStage.height - spreadStage.topRoom - spreadStage.bottomRoom)
    readonly property real roomWidth: Math.max(120, spreadStage.width - 48)
    property int activeSlot: 0
    property var pendingPages: []
    property int pendingDir: 0
    property bool pendingAnimate: false
    property bool pendingPreservePan: false
    property bool showSlowJump: false
    property real panStartX: 0
    property real panStartY: 0

    readonly property SpreadSlot activeSlotItem: spreadStage.activeSlot === 0 ? spreadSlotA : spreadSlotB
    readonly property SpreadSlot standbySlotItem: spreadStage.activeSlot === 0 ? spreadSlotB : spreadSlotA
    readonly property real activeFitPageWidth: spreadStage.activeSlotItem ? spreadStage.activeSlotItem.fitPageWidth : 100
    readonly property real activeDisplayWidth: spreadStage.activeSlotItem ? spreadStage.activeSlotItem.fitWidth : 100
    readonly property real activeContentW: spreadStage.activeSlotItem ? spreadStage.activeSlotItem.contentW : 0
    readonly property real activeContentH: spreadStage.activeSlotItem ? spreadStage.activeSlotItem.contentH : 0
    readonly property bool canPanX: zoomed.contentWidth > zoomed.width + 2
    readonly property bool canPanY: zoomed.contentHeight > zoomed.height + 2
    readonly property bool canPan: spreadStage.canPanX || spreadStage.canPanY
    readonly property real flickContentX: zoomed.contentX
    readonly property real flickContentY: zoomed.contentY
    readonly property real flickWidth: zoomed.width
    readonly property real flickHeight: zoomed.height

    signal viewportChanged()
    signal prefetchNeeded()
    signal nextPageRequested()
    signal prevPageRequested()
    signal wheelZoomRequested(real angleDeltaY, real cursorX, real cursorY)
    signal pinchZoomRequested(real factor, real cursorX, real cursorY)
    signal selectionApplied(var chosen)
    signal contextMenuRequested(real x, real y)
    signal peekRequested(int destPage, real destY, var anchorRect)
    signal jumpRequested(int targetPage)

    Accessible.role: Accessible.Pane
    Accessible.name: spreadStage.spread ? qsTr("Two-page spread view") : qsTr("Single-page view")

    function firstOfSpread(page) {
        return spreadStage.spread ? (page === 0 ? 0 : page - ((page - 1) % 2)) : page
    }

    function fitPageWidthFor(pageIndex, pageCount, roomW, roomH, cropRect, secondPage) {
        const idx = pageIndex >= 0 ? pageIndex : 0
        const cw = cropRect && cropRect.width > 0 ? cropRect.width : 1
        const ch = cropRect && cropRect.height > 0 ? cropRect.height : 1
        const size0 = AppReader.pdfPageSize(idx)
        let aspect = ((size0.height || 792) * ch) / ((size0.width || 612) * cw)
        if (secondPage !== undefined && secondPage >= 0 && pageCount > 1) {
            const size1 = AppReader.pdfPageSize(secondPage)
            const aspect1 = ((size1.height || 792) * ch) / ((size1.width || 612) * cw)
            if (aspect1 > aspect)
                aspect = aspect1
        }
        const count = Math.max(1, pageCount || 1)
        return Math.max(100, Math.min(roomW / count, roomH / aspect))
    }

    function displayWidthFor(pageIndex, pageCount, roomW, roomH, mode, customZoom, cropRect, secondPage) {
        const base = spreadStage.fitPageWidthFor(pageIndex, pageCount, roomW, roomH, cropRect, secondPage)
        const count = Math.max(1, pageCount || 1)
        if (mode === "width")
            return Math.max(100, roomW / count)
        if (mode === "actual") {
            const idx = pageIndex >= 0 ? pageIndex : 0
            const size = AppReader.pdfPageSize(idx)
            const cw = cropRect && cropRect.width > 0 ? cropRect.width : 1
            return Math.max(100, (size.width || 612) * (96.0 / 72.0) * cw)
        }
        if (mode === "custom")
            return Math.max(100, base * Math.max(0.5, Math.min(4.0, customZoom || 1.0)))
        return base
    }

    function resetScroll() {
        zoomed.contentX = 0
        zoomed.contentY = 0
    }

    function setContentPos(cx, cy) {
        zoomed.contentX = cx
        zoomed.contentY = cy
    }

    function scrollVertical(dir) {
        const maxY = Math.max(0, zoomed.contentHeight - zoomed.height)
        if (maxY <= 4)
            return false
        const stepY = Math.max(120, zoomed.height * 0.72)
        const target = Math.max(0, Math.min(maxY, zoomed.contentY + dir * stepY))
        if (Math.abs(target - zoomed.contentY) < 1)
            return false
        zoomed.contentY = target
        return true
    }

    function tryPageScroll(dir) {
        const maxY = Math.max(0, zoomed.contentHeight - zoomed.height)
        if (maxY > 40) {
            if (dir > 0 && zoomed.contentY < maxY - 8) {
                zoomed.contentY = Math.min(maxY, zoomed.contentY + Math.max(120, zoomed.height * 0.82))
                return true
            }
            if (dir < 0 && zoomed.contentY > 8) {
                zoomed.contentY = Math.max(0, zoomed.contentY - Math.max(120, zoomed.height * 0.82))
                return true
            }
        }
        return false
    }

    function beginPan() {
        spreadStage.panStartX = zoomed.contentX
        spreadStage.panStartY = zoomed.contentY
    }

    function movePan(dx, dy) {
        zoomed.contentX = Math.max(0, Math.min(Math.max(0, zoomed.contentWidth - zoomed.width), spreadStage.panStartX - dx))
        zoomed.contentY = Math.max(0, Math.min(Math.max(0, zoomed.contentHeight - zoomed.height), spreadStage.panStartY - dy))
    }

    function samePages(a, b) {
        if (!a || !b || a.length !== b.length)
            return false
        for (let i = 0; i < a.length; ++i)
            if (a[i] !== b[i])
                return false
        return true
    }

    function activePageItems() {
        const s = spreadStage.activeSlotItem
        return s ? [s.leftPage, s.rightPage] : []
    }

    function finishAnim() {
        if (spreadAnim.running)
            spreadAnim.complete()
    }

    function resetSlots() {
        spreadStage.finishAnim()
        slowJumpTimer.stop()
        spreadStage.showSlowJump = false
        spreadStage.pendingPages = []
        spreadStage.pendingDir = 0
        spreadStage.pendingAnimate = false
        spreadStage.pendingPreservePan = false
        spreadStage.activeSlot = 0
        spreadSlotA.pages = []
        spreadSlotA.opacity = 1
        spreadSlotA.slideOffset = 0
        spreadSlotB.pages = []
        spreadSlotB.opacity = 0
        spreadSlotB.slideOffset = 0
    }

    function present(pages, dir, animate, preservePan) {
        spreadStage.finishAnim()
        if (!pages || !pages.length)
            return
        const cur = spreadStage.activeSlotItem
        const back = spreadStage.standbySlotItem
        if (!cur.pages.length || spreadStage.samePages(cur.pages, pages)) {
            cur.pages = pages
            cur.opacity = 1
            cur.slideOffset = 0
            back.opacity = 0
            back.slideOffset = 0
            spreadStage.pendingPages = []
            slowJumpTimer.stop()
            spreadStage.showSlowJump = false
            spreadStage.prefetchNeeded()
            return
        }
        spreadStage.pendingPages = pages
        spreadStage.pendingDir = dir
        spreadStage.pendingAnimate = animate
        spreadStage.pendingPreservePan = preservePan
        back.opacity = 0
        back.slideOffset = 0
        back.pages = pages
        if (back.ready) {
            Qt.callLater(spreadStage.commitPending)
        } else {
            slowJumpTimer.restart()
        }
    }

    function commitPending() {
        if (!spreadStage.pendingPages.length)
            return
        const outgoing = spreadStage.activeSlotItem
        const incoming = spreadStage.standbySlotItem
        if (!spreadStage.samePages(incoming.pages, spreadStage.pendingPages) || !incoming.ready)
            return
        slowJumpTimer.stop()
        spreadStage.showSlowJump = false
        const dir = spreadStage.pendingDir
        const doAnim = spreadStage.pendingAnimate && (!spreadStage.style || spreadStage.style.animate !== false)
        spreadStage.pendingPages = []
        spreadStage.activeSlot = 1 - spreadStage.activeSlot
        // Both slots share the Flickable. Its content-size handlers clamp the
        // current offsets if the incoming page or spread is smaller.
        if (!spreadStage.pendingPreservePan)
            spreadStage.resetScroll()
        if (!doAnim) {
            incoming.slideOffset = 0
            incoming.opacity = 1
            outgoing.slideOffset = 0
            outgoing.opacity = 0
            spreadStage.prefetchNeeded()
            return
        }
        const reduced = AppTheme.reducedMotion || dir === 0
        const travel = reduced ? 0 : Math.min(84, Math.max(36, Math.round(spreadStage.width * 0.06)))
        const dur = reduced ? 130 : 195
        outgoing.slideOffset = 0
        outgoing.opacity = 1
        incoming.slideOffset = dir * travel
        incoming.opacity = 0
        inFade.target = incoming
        inFade.duration = dur
        outFade.target = outgoing
        outFade.duration = dur
        inSlide.target = incoming
        inSlide.from = dir * travel
        inSlide.to = 0
        inSlide.duration = dur
        outSlide.target = outgoing
        outSlide.from = 0
        outSlide.to = -dir * travel * 0.65
        outSlide.duration = dur
        spreadAnim.restart()
        spreadStage.prefetchNeeded()
    }

    // Double-buffered persistent spread slot so turning pages holds the previous
    // rendered sheet until the next image reaches Image.Ready (zero blank flash).
    component SpreadSlot: Row {
        id: slot
        spacing: 0
        property var pages: []
        property bool isStandby: false
        property real slideOffset: 0
        readonly property int p0: slot.pages.length > 0 ? slot.pages[0] : -1
        readonly property int p1: slot.pages.length > 1 ? slot.pages[1] : -1
        readonly property bool ready: slot.pages.length > 0 && leftPageItem.imageReady && rightPageItem.imageReady
        readonly property PdfPageTile leftPage: leftPageItem
        readonly property PdfPageTile rightPage: rightPageItem
        readonly property real fitPageWidth: {
            const first = slot.p0 >= 0 ? slot.p0 : spreadStage.firstOfSpread(spreadStage.current)
            const pageCount = slot.pages.length > 1 ? 2 : 1
            return spreadStage.fitPageWidthFor(first, pageCount, spreadStage.roomWidth, spreadStage.roomHeight, spreadStage.crop, slot.p1)
        }
        readonly property real fitWidth: {
            const first = slot.p0 >= 0 ? slot.p0 : spreadStage.firstOfSpread(spreadStage.current)
            const pageCount = slot.pages.length > 1 ? 2 : 1
            return spreadStage.displayWidthFor(first, pageCount, spreadStage.roomWidth, spreadStage.roomHeight,
                                               spreadStage.fitMode, spreadStage.zoom, spreadStage.crop, slot.p1)
        }
        readonly property real contentW: (slot.p0 >= 0 ? leftPageItem.width : 0) + (slot.p1 >= 0 ? rightPageItem.width : 0)
        readonly property real contentH: Math.max(slot.p0 >= 0 ? leftPageItem.height : 0, slot.p1 >= 0 ? rightPageItem.height : 0)
        visible: slot.pages.length > 0
        enabled: !slot.isStandby
        x: Math.max(24, (zoomed.width - slot.contentW) / 2) + slot.slideOffset
        y: Math.max(spreadStage.topRoom, (zoomed.height - slot.contentH) / 2)

        PdfPageTile {
            id: leftPageItem
            visible: slot.p0 >= 0
            page: slot.p0
            suppressPlaceholder: slot.isStandby
            spineSide: slot.p1 >= 0 ? "left" : ""
            fullWidth: slot.fitWidth / Math.max(0.01, spreadStage.crop.width)
            viewportItem: spreadStage.viewportItem
            look: spreadStage.look
            crop: spreadStage.crop
            originalColors: spreadStage.originalColors
            colors: spreadStage.colors
            maxBaseTextureWidth: spreadStage.maxBaseTextureWidth
            liveResizing: spreadStage.liveResizing
            viewportRevision: spreadStage.viewportRevision
            scrolling: false
            topRoom: spreadStage.topRoom
            bottomRoom: spreadStage.bottomRoom
            marksVersion: spreadStage.marksVersion
            foundVersion: spreadStage.foundVersion
            foundHits: spreadStage.foundHits
            foundCurrent: spreadStage.foundCurrent
            speaking: spreadStage.speaking
            selection: spreadStage.selection
            selectionRects: spreadStage.selectionRects
            canPan: spreadStage.canPan
            onSelectionApplied: (chosen) => spreadStage.selectionApplied(chosen)
            onContextMenuRequested: (mx, my) => spreadStage.contextMenuRequested(mx, my)
            onPeekRequested: (destPage, destY, anchorRect) => spreadStage.peekRequested(destPage, destY, anchorRect)
            onJumpRequested: (targetPage) => spreadStage.jumpRequested(targetPage)
            onPanBegan: spreadStage.beginPan()
            onPanMoved: (dx, dy) => spreadStage.movePan(dx, dy)
        }

        PdfPageTile {
            id: rightPageItem
            visible: slot.p1 >= 0
            page: slot.p1
            suppressPlaceholder: slot.isStandby
            spineSide: slot.p1 >= 0 ? "right" : ""
            fullWidth: slot.fitWidth / Math.max(0.01, spreadStage.crop.width)
            viewportItem: spreadStage.viewportItem
            look: spreadStage.look
            crop: spreadStage.crop
            originalColors: spreadStage.originalColors
            colors: spreadStage.colors
            maxBaseTextureWidth: spreadStage.maxBaseTextureWidth
            liveResizing: spreadStage.liveResizing
            viewportRevision: spreadStage.viewportRevision
            scrolling: false
            topRoom: spreadStage.topRoom
            bottomRoom: spreadStage.bottomRoom
            marksVersion: spreadStage.marksVersion
            foundVersion: spreadStage.foundVersion
            foundHits: spreadStage.foundHits
            foundCurrent: spreadStage.foundCurrent
            speaking: spreadStage.speaking
            selection: spreadStage.selection
            selectionRects: spreadStage.selectionRects
            canPan: spreadStage.canPan
            onSelectionApplied: (chosen) => spreadStage.selectionApplied(chosen)
            onContextMenuRequested: (mx, my) => spreadStage.contextMenuRequested(mx, my)
            onPeekRequested: (destPage, destY, anchorRect) => spreadStage.peekRequested(destPage, destY, anchorRect)
            onJumpRequested: (targetPage) => spreadStage.jumpRequested(targetPage)
            onPanBegan: spreadStage.beginPan()
            onPanMoved: (dx, dy) => spreadStage.movePan(dx, dy)
        }
    }

    Timer {
        id: slowJumpTimer
        interval: 260
        onTriggered: {
            if (spreadStage.pendingPages.length > 0)
                spreadStage.showSlowJump = true
        }
    }

    ParallelAnimation {
        id: spreadAnim
        NumberAnimation { id: inFade; property: "opacity"; from: 0; to: 1; easing.type: Easing.OutCubic }
        NumberAnimation { id: outFade; property: "opacity"; from: 1; to: 0; easing.type: Easing.OutQuad }
        NumberAnimation { id: inSlide; property: "slideOffset"; easing.type: Easing.OutCubic }
        NumberAnimation { id: outSlide; property: "slideOffset"; easing.type: Easing.OutCubic }
    }

    Flickable {
        id: zoomed
        anchors.fill: parent
        contentWidth: Math.max(zoomed.width, (spreadStage.activeSlotItem ? spreadStage.activeSlotItem.contentW : 0) + 48)
        contentHeight: Math.max(zoomed.height, (spreadStage.activeSlotItem ? spreadStage.activeSlotItem.contentH : 0) + spreadStage.topRoom + spreadStage.bottomRoom)
        interactive: spreadStage.canPan
        boundsBehavior: Flickable.StopAtBounds
        maximumFlickVelocity: 4500
        flickDeceleration: 2200
        pixelAligned: true
        clip: true

        ScrollBar.vertical: ScrollBar {
            policy: spreadStage.canPanY ? ScrollBar.AsNeeded : ScrollBar.AlwaysOff
        }

        SmoothWheel {
            enabled: spreadStage.canPanY
            stepSize: 135
        }

        onWidthChanged: {
            const maxX = Math.max(0, zoomed.contentWidth - zoomed.width)
            if (zoomed.contentX > maxX)
                zoomed.contentX = maxX
        }
        onHeightChanged: {
            const maxY = Math.max(0, zoomed.contentHeight - zoomed.height)
            if (zoomed.contentY > maxY)
                zoomed.contentY = maxY
        }
        onContentXChanged: spreadStage.viewportChanged()
        onContentYChanged: spreadStage.viewportChanged()
        onContentWidthChanged: {
            const maxX = Math.max(0, zoomed.contentWidth - zoomed.width)
            if (zoomed.contentX > maxX)
                zoomed.contentX = maxX
            spreadStage.viewportChanged()
        }
        onContentHeightChanged: {
            const maxY = Math.max(0, zoomed.contentHeight - zoomed.height)
            if (zoomed.contentY > maxY)
                zoomed.contentY = maxY
            spreadStage.viewportChanged()
        }

        SpreadSlot {
            id: spreadSlotA
            z: spreadStage.activeSlot === 0 ? 2 : 1
            isStandby: spreadStage.activeSlot !== 0
            opacity: 1
            onReadyChanged: {
                if (spreadSlotA.isStandby && spreadSlotA.ready && spreadStage.pendingPages.length > 0)
                    spreadStage.commitPending()
            }
        }

        SpreadSlot {
            id: spreadSlotB
            z: spreadStage.activeSlot === 1 ? 2 : 1
            isStandby: spreadStage.activeSlot !== 1
            opacity: 0
            onReadyChanged: {
                if (spreadSlotB.isStandby && spreadSlotB.ready && spreadStage.pendingPages.length > 0)
                    spreadStage.commitPending()
            }
        }

        WheelHandler {
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            acceptedModifiers: Qt.ControlModifier
            onWheel: (event) => spreadStage.wheelZoomRequested(event.angleDelta.y, event.x, event.y)
        }

        PinchHandler {
            id: spreadPinch
            target: null
            enabled: !spreadStage.snipMode && !spreadStage.peekOpen
            property real lastScale: 1.0
            onActiveChanged: {
                if (spreadPinch.active)
                    spreadPinch.lastScale = 1.0
            }
            onActiveScaleChanged: {
                if (!spreadPinch.active || spreadPinch.lastScale <= 0)
                    return
                const ratio = spreadPinch.activeScale / spreadPinch.lastScale
                if (Math.abs(ratio - 1.0) < 0.015)
                    return
                spreadPinch.lastScale = spreadPinch.activeScale
                spreadStage.pinchZoomRequested(ratio, spreadPinch.centroid.position.x, spreadPinch.centroid.position.y)
            }
        }
    }

    // Subtle unobtrusive indicator only if an uncached far-jump render takes >260 ms
    // (the previous page remains visible underneath, never flashing blank).
    Rectangle {
        id: slowJumpBadge
        z: 5
        anchors.top: parent.top
        anchors.right: parent.right
        anchors.topMargin: spreadStage.topRoom + 8
        anchors.rightMargin: 28
        width: 32
        height: 32
        radius: 16
        color: spreadStage.look ? spreadStage.look.popover : "#26221D"
        border.width: 1
        border.color: spreadStage.look ? spreadStage.look.line : "transparent"
        opacity: spreadStage.showSlowJump ? 0.9 : 0
        visible: slowJumpBadge.opacity > 0.01
        Behavior on opacity { NumberAnimation { duration: AppTheme.reducedMotion ? 0 : 140; easing.type: Easing.OutCubic } }
        BusyIndicator {
            anchors.centerIn: parent
            running: slowJumpBadge.visible
            implicitWidth: 18
            implicitHeight: 18
        }
    }

    // The wheel turns pages, as on the EPUB page (unless zoomed in), with
    // an inertia cooldown so touchpad flicks advance one spread at a time.
    Timer {
        id: spreadWheelReset
        interval: 200
        onTriggered: spreadWheel.gathered = 0
    }

    WheelHandler {
        id: spreadWheel
        enabled: !spreadStage.canPan && !spreadStage.snipMode && !spreadStage.peekOpen
        acceptedModifiers: Qt.NoModifier
        property real gathered: 0
        property double quietUntil: 0
        onWheel: (event) => {
            const now = Date.now()
            if (now < spreadWheel.quietUntil)
                return
            const delta = Math.abs(event.angleDelta.x) > Math.abs(event.angleDelta.y)
                          ? -event.angleDelta.x : event.angleDelta.y
            spreadWheel.gathered += delta
            spreadWheelReset.restart()
            if (spreadWheel.gathered <= -120) {
                spreadWheel.gathered = 0
                spreadWheel.quietUntil = now + 280
                spreadStage.nextPageRequested()
            } else if (spreadWheel.gathered >= 120) {
                spreadWheel.gathered = 0
                spreadWheel.quietUntil = now + 280
                spreadStage.prevPageRequested()
            }
        }
    }
}
