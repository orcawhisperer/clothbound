pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import ClothboundCore
import "../components"

// Continuous vertical scroll ListView stage for PDFs with SmoothWheel,
// horizontal panX, O(1) indexAt visibility lookup, cursor-focal zoom
// anchoring, and strongly typed PdfPageTile delegates.
Item {
    id: scrollStage

    property Item viewportItem: null
    property var look: null
    property int pageCount: 0
    property int current: 0
    property bool active: false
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
    property bool canPan: false
    property bool snipMode: false
    property bool peekOpen: false

    property alias panX: pageList.panX
    property real panStartX: 0
    property real panStartY: 0

    readonly property real roomWidth: pageList.roomWidth
    readonly property real roomHeight: pageList.roomHeight
    readonly property real currentFitPageWidth: pageList.currentFitPageWidth
    readonly property real currentDisplayWidth: pageList.currentDisplayWidth
    readonly property real maxPanX: pageList.maxPanX
    readonly property bool canPanX: pageList.maxPanX > 2
    readonly property real listWidth: pageList.width
    readonly property real listHeight: pageList.height

    signal viewportChanged()
    signal currentPageScrolled(int page)
    signal wheelZoomRequested(real angleDeltaY, real cursorX, real cursorY)
    signal pinchZoomRequested(real factor, real cursorX, real cursorY)
    signal selectionApplied(var chosen)
    signal contextMenuRequested(real x, real y)
    signal peekRequested(int destPage, real destY, var anchorRect)
    signal jumpRequested(int targetPage)

    Accessible.role: Accessible.Pane
    Accessible.name: qsTr("Continuous scroll view")

    function fitPageWidthFor(pageIndex, countPages, roomW, roomH, cropRect) {
        const idx = pageIndex >= 0 ? pageIndex : 0
        const cw = cropRect && cropRect.width > 0 ? cropRect.width : 1
        const ch = cropRect && cropRect.height > 0 ? cropRect.height : 1
        const size0 = AppReader.pdfPageSize(idx)
        const aspect = ((size0.height || 792) * ch) / ((size0.width || 612) * cw)
        const count = Math.max(1, countPages || 1)
        return Math.max(100, Math.min(roomW / count, roomH / aspect))
    }

    function displayWidthFor(pageIndex, countPages, roomW, roomH, mode, customZoom, cropRect) {
        const base = scrollStage.fitPageWidthFor(pageIndex, countPages, roomW, roomH, cropRect)
        const count = Math.max(1, countPages || 1)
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

    function scrollIndexAt(y) {
        if (pageList.count <= 0)
            return -1
        const probeX = pageList.width * 0.5
        let idx = pageList.indexAt(probeX, y)
        if (idx < 0)
            idx = pageList.indexAt(probeX, y + pageList.spacing + 2)
        if (idx < 0)
            idx = pageList.indexAt(probeX, Math.max(0, y - pageList.spacing - 2))
        return idx
    }

    function visibleScrollRange() {
        if (!scrollStage.active || pageList.count <= 0)
            return null
        const topY = pageList.contentY
        const botY = topY + Math.max(1, pageList.height) - 1
        let first = scrollStage.scrollIndexAt(topY + 1)
        let last = scrollStage.scrollIndexAt(botY)
        if (first < 0 && last >= 0)
            first = last
        if (last < 0 && first >= 0)
            last = first
        if (first < 0) {
            const fallback = Math.max(0, Math.min(pageList.count - 1, scrollStage.current))
            return { first: fallback, last: fallback }
        }
        while (first > 0) {
            const prevItem = pageList.itemAtIndex(first - 1)
            if (prevItem && prevItem.y + prevItem.height > topY)
                --first
            else
                break
        }
        while (last + 1 < pageList.count) {
            const nextItem = pageList.itemAtIndex(last + 1)
            if (nextItem && nextItem.y < botY + 1)
                ++last
            else
                break
        }
        return { first: first, last: last }
    }

    function visiblePages() {
        const range = scrollStage.visibleScrollRange()
        if (!range)
            return [scrollStage.current]
        const out = []
        for (let i = range.first; i <= range.last; ++i) {
            const item = pageList.itemAtIndex(i)
            if (item && item.y + item.height > pageList.contentY && item.y < pageList.contentY + pageList.height)
                out.push(i)
        }
        return out.length ? out : [scrollStage.current]
    }

    function pageTileAt(index) {
        if (index < 0 || index >= pageList.count)
            return null
        const del = pageList.itemAtIndex(index) as ScrollPageDelegate
        return del ? del.pageItem : null
    }

    function visiblePageItems() {
        const range = scrollStage.visibleScrollRange()
        if (!range)
            return []
        const out = []
        for (let i = range.first; i <= range.last; ++i) {
            const tile = scrollStage.pageTileAt(i)
            if (tile && tile.visible && tile.page >= 0)
                out.push(tile)
        }
        return out
    }

    function pageAt(surfaceItem, x, y) {
        if (!surfaceItem)
            return null
        const pt = pageList.mapFromItem(surfaceItem, x, y)
        if (pt.x >= 0 && pt.y >= 0 && pt.x <= pageList.width && pt.y <= pageList.height) {
            const idx = pageList.indexAt(pageList.width * 0.5, pageList.contentY + pt.y)
            if (idx >= 0) {
                const tile = scrollStage.pageTileAt(idx)
                if (tile && tile.visible && tile.page >= 0) {
                    const at = tile.mapFromItem(surfaceItem, x, y)
                    if (at.x >= 0 && at.y >= 0 && at.x <= tile.width && at.y <= tile.height)
                        return { page: tile.page, x: tile.toPageX(at.x), y: tile.toPageY(at.y), item: tile }
                }
            }
        }
        return null
    }

    function scrollToPage(page) {
        pageList.positionViewAtIndex(page, ListView.Beginning)
    }

    function scrollVertical(dir) {
        const maxY = Math.max(0, pageList.contentHeight - pageList.height)
        const target = Math.max(0, Math.min(maxY, pageList.contentY + dir * pageList.height * 0.72))
        if (Math.abs(target - pageList.contentY) < 1)
            return false
        pageList.contentY = target
        return true
    }

    function scrollPageStep(dir) {
        const maxY = Math.max(0, pageList.contentHeight - pageList.height)
        pageList.contentY = Math.max(0, Math.min(maxY, pageList.contentY + dir * pageList.height * 0.9))
    }

    function captureZoomAnchor(cursorX, cursorY) {
        const oldW = pageList.currentDisplayWidth
        const oldPanX = pageList.panX
        const oldContentY = pageList.contentY
        const vx = (cursorX !== undefined && cursorX !== null && isFinite(cursorX)) ? Number(cursorX) : (pageList.width / 2)
        const vy = (cursorY !== undefined && cursorY !== null && isFinite(cursorY)) ? Number(cursorY) : (pageList.height / 2)
        const hitY = oldContentY + vy
        const anchorIdx = scrollStage.scrollIndexAt(hitY)
        const anchorDel = anchorIdx >= 0 ? pageList.itemAtIndex(anchorIdx) : null
        const anchorFracY = (anchorDel && anchorDel.height > 0) ? ((hitY - anchorDel.y) / anchorDel.height) : 0
        return {
            oldW: oldW,
            oldPanX: oldPanX,
            vx: vx,
            vy: vy,
            anchorIdx: anchorIdx,
            anchorFracY: anchorFracY
        }
    }

    function applyZoomAnchor(anchor, nextPanX) {
        pageList.panX = nextPanX
        if (anchor && anchor.anchorIdx >= 0) {
            pageList.forceLayout()
            const newDel = pageList.itemAtIndex(anchor.anchorIdx)
            if (newDel) {
                const minY = pageList.originY
                const maxY = Math.max(minY, pageList.originY + pageList.contentHeight - pageList.height)
                const desiredY = newDel.y + anchor.anchorFracY * newDel.height - anchor.vy
                pageList.contentY = Math.max(minY, Math.min(maxY, desiredY))
            }
        }
    }

    function beginPan() {
        scrollStage.panStartX = pageList.panX
        scrollStage.panStartY = pageList.contentY
    }

    function movePan(dx, dy) {
        pageList.panX = Math.max(-pageList.maxPanX, Math.min(pageList.maxPanX, scrollStage.panStartX - dx))
        pageList.contentY = Math.max(0, Math.min(Math.max(0, pageList.contentHeight - pageList.height), scrollStage.panStartY - dy))
    }

    component ScrollPageDelegate: Item {
        id: scrollDelegate
        required property int index
        readonly property int page: scrollDelegate.index
        readonly property PdfPageTile pageItem: inner
        width: pageList.width
        height: inner.height
        function toPageX(x) { return inner.toPageX(x - inner.x) }
        function toPageY(y) { return inner.toPageY(y) }
        PdfPageTile {
            id: inner
            page: scrollDelegate.index
            x: (scrollDelegate.width - inner.width) / 2 - pageList.panX
            fullWidth: scrollStage.displayWidthFor(
                           scrollDelegate.index, 1, pageList.roomWidth, pageList.roomHeight,
                           scrollStage.fitMode, scrollStage.zoom, scrollStage.crop)
                       / Math.max(0.01, scrollStage.crop.width)
            viewportItem: scrollStage.viewportItem
            look: scrollStage.look
            crop: scrollStage.crop
            originalColors: scrollStage.originalColors
            colors: scrollStage.colors
            maxBaseTextureWidth: scrollStage.maxBaseTextureWidth
            liveResizing: scrollStage.liveResizing
            viewportRevision: scrollStage.viewportRevision
            scrolling: true
            topRoom: scrollStage.topRoom
            bottomRoom: scrollStage.bottomRoom
            marksVersion: scrollStage.marksVersion
            foundVersion: scrollStage.foundVersion
            foundHits: scrollStage.foundHits
            foundCurrent: scrollStage.foundCurrent
            speaking: scrollStage.speaking
            selection: scrollStage.selection
            selectionRects: scrollStage.selectionRects
            canPan: scrollStage.canPan
            onSelectionApplied: (chosen) => scrollStage.selectionApplied(chosen)
            onContextMenuRequested: (mx, my) => scrollStage.contextMenuRequested(mx, my)
            onPeekRequested: (destPage, destY, anchorRect) => scrollStage.peekRequested(destPage, destY, anchorRect)
            onJumpRequested: (targetPage) => scrollStage.jumpRequested(targetPage)
            onPanBegan: scrollStage.beginPan()
            onPanMoved: (dx, dy) => scrollStage.movePan(dx, dy)
        }
    }

    ListView {
        id: pageList
        anchors.fill: parent
        anchors.topMargin: scrollStage.topRoom
        anchors.bottomMargin: scrollStage.bottomRoom
        model: scrollStage.active ? scrollStage.pageCount : 0
        spacing: 8
        cacheBuffer: Math.max(0, pageList.height * 2)
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        maximumFlickVelocity: 4500
        flickDeceleration: 2200
        pixelAligned: true
        Accessible.role: Accessible.List
        Accessible.name: qsTr("PDF pages")

        ScrollBar.vertical: ScrollBar {}
        SmoothWheel { stepSize: 165 }

        property real panX: 0
        onPanXChanged: scrollStage.viewportChanged()
        readonly property real roomWidth: Math.max(120, pageList.width - 48)
        readonly property real roomHeight: Math.max(120, pageList.height - 16)
        readonly property real currentFitPageWidth: scrollStage.fitPageWidthFor(scrollStage.current, 1, pageList.roomWidth, pageList.roomHeight, scrollStage.crop)
        readonly property real currentDisplayWidth: scrollStage.displayWidthFor(scrollStage.current, 1, pageList.roomWidth, pageList.roomHeight, scrollStage.fitMode, scrollStage.zoom, scrollStage.crop)
        readonly property real maxPanX: Math.max(0, (pageList.currentDisplayWidth - pageList.roomWidth) / 2)
        onMaxPanXChanged: pageList.panX = Math.max(-pageList.maxPanX, Math.min(pageList.maxPanX, pageList.panX))

        WheelHandler {
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            acceptedModifiers: Qt.ControlModifier
            onWheel: (event) => scrollStage.wheelZoomRequested(event.angleDelta.y, event.x, event.y)
        }
        WheelHandler {
            enabled: pageList.maxPanX > 2
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            acceptedModifiers: Qt.ShiftModifier
            onWheel: (event) => {
                const delta = event.angleDelta.x !== 0 ? event.angleDelta.x : event.angleDelta.y
                pageList.panX = Math.max(-pageList.maxPanX, Math.min(pageList.maxPanX, pageList.panX - delta * 0.5))
            }
        }
        WheelHandler {
            enabled: pageList.maxPanX > 2
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            acceptedModifiers: Qt.NoModifier
            orientation: Qt.Horizontal
            onWheel: (event) => {
                const px = event.pixelDelta ? event.pixelDelta.x : 0
                const py = event.pixelDelta ? event.pixelDelta.y : 0
                if (px !== 0 && Math.abs(px) > Math.abs(py)) {
                    pageList.panX = Math.max(-pageList.maxPanX, Math.min(pageList.maxPanX, pageList.panX - px * 1.25))
                } else if (Math.abs(event.angleDelta.x) > Math.abs(event.angleDelta.y)) {
                    pageList.panX = Math.max(-pageList.maxPanX, Math.min(pageList.maxPanX, pageList.panX - event.angleDelta.x * 0.5))
                } else {
                    event.accepted = false
                }
            }
        }
        PinchHandler {
            id: scrollPinch
            target: null
            enabled: !scrollStage.snipMode && !scrollStage.peekOpen
            property real lastScale: 1.0
            onActiveChanged: {
                if (scrollPinch.active)
                    scrollPinch.lastScale = 1.0
            }
            onActiveScaleChanged: {
                if (!scrollPinch.active || scrollPinch.lastScale <= 0)
                    return
                const ratio = scrollPinch.activeScale / scrollPinch.lastScale
                if (Math.abs(ratio - 1.0) < 0.015)
                    return
                scrollPinch.lastScale = scrollPinch.activeScale
                scrollStage.pinchZoomRequested(ratio, scrollPinch.centroid.position.x, scrollPinch.centroid.position.y)
            }
        }

        delegate: ScrollPageDelegate {}

        onContentYChanged: {
            scrollStage.viewportChanged()
            reportTimer.restart()
        }

        Timer {
            id: reportTimer
            interval: 250
            onTriggered: {
                const pages = scrollStage.visiblePages()
                if (pages.length && pages[0] !== scrollStage.current)
                    scrollStage.currentPageScrolled(pages[0])
            }
        }
    }
}
