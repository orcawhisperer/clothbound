pragma ComponentBehavior: Bound

import QtQuick
import ClothboundCore

// A PDF's reading surface: its pages rendered to the reading theme, one at
// a time, two side by side, or scrolling, with margins cut the same on
// every page. It answers the same calls as the EPUB surface (next, goTo,
// marks, speak, placeAt…), so the reader around it is the same: a page is a
// chapter, and a place on it an offset in its text.
Item {
    id: surface

    property var look: null
    property var style: ({})
    readonly property int count: AppReader.chapterCount
    // The first page in view.
    property int current: 0
    property var history: []
    property var forwardHistory: []
    property bool justJumped: false
    readonly property string layout: (surface.style && surface.style.layout) ? String(surface.style.layout) : "auto"
    readonly property bool scrolling: surface.layout === "scroll"
    readonly property bool spread: !surface.scrolling && surface.count > 1
                                   && (surface.layout === "double" || (surface.layout === "auto" && surface.width > surface.height * 1.3))
    readonly property int step: surface.spread ? 2 : 1
    property real zoom: 1.0
    property string fitMode: "page"
    property string styleFitMode: "page"
    property bool cropping: (surface.style && surface.style.pdfCrop !== undefined) ? !!surface.style.pdfCrop : true
    readonly property bool originalColors: !!(surface.style && surface.style.pdfOriginalColors)
    readonly property rect crop: surface.cropping ? AppReader.pdfCrop : Qt.rect(0, 0, 1, 1)
    readonly property real topRoom: (surface.style && surface.style.marginTop) ? Number(surface.style.marginTop) : 54
    readonly property real bottomRoom: (surface.style && surface.style.marginBottom) ? Number(surface.style.marginBottom) : 54
    readonly property real baseFitPageWidth: surface.scrolling ? scrollStage.currentFitPageWidth : spreadStage.activeFitPageWidth
    readonly property real activeDisplayWidth: surface.scrolling ? scrollStage.currentDisplayWidth : spreadStage.activeDisplayWidth
    readonly property real effectiveZoom: surface.fitMode === "custom" ? surface.zoom
        : (surface.baseFitPageWidth > 0 ? Math.max(0.25, Math.min(4.0, surface.activeDisplayWidth / surface.baseFitPageWidth)) : 1.0)
    readonly property bool canPanX: surface.scrolling ? scrollStage.canPanX : spreadStage.canPanX
    readonly property bool canPanY: !surface.scrolling && spreadStage.canPanY
    readonly property bool canPan: surface.canPanX || surface.canPanY
    readonly property bool zoomedIn: surface.canPan || (surface.fitMode === "custom" && surface.zoom > 1.01)

    // What's drawn over the pages.
    property var foundHits: []
    property var foundCurrent: null
    property int foundVersion: 0
    property var speaking: ({ chapter: -1, start: 0, end: 0 })
    property var selection: null   // {chapter, start, end, text}
    property var selectionRects: []
    property string selectionRectsKey: ""
    property int marksVersion: 0
    property bool snipMode: false
    readonly property bool peekOpen: peekCard.open
    // Cap full-page base texture width so every base page fits inside s_rawCache
    // (32 MiB) while zoomed viewports overlay a debounced crisp high-res tile.
    readonly property int maxBaseTextureWidth: 2048
    // True while an adjacent docked panel is sliding or drag-resizing: GPU-scales
    // existing page textures smoothly and defers crisp re-rasterization until settled.
    property bool liveResizing: false
    property int viewportRevision: 0
    property int pendingSnipReqId: 0

    readonly property string colors: surface.originalColors ? ""
                                     : ("?bg=" + encodeURIComponent(surface.look && surface.look.bg ? String(surface.look.bg) : "#ffffff")
                                        + "&fg=" + encodeURIComponent(surface.look && surface.look.fg ? String(surface.look.fg) : "#000000"))
    readonly property string currentPageLabel: {
        if (surface.count <= 0)
            return "0"
        const lbl = AppReader.pdfPageLabel(surface.current)
        return lbl !== "" ? lbl : String(surface.current + 1)
    }

    Accessible.role: Accessible.Document
    Accessible.name: AppReader.title !== ""
                     ? qsTr("%1, page %2 of %3").arg(AppReader.title).arg(surface.currentPageLabel).arg(surface.count)
                     : qsTr("PDF document")

    signal contextMenuRequested(real x, real y)
    signal snipActionTriggered(string action, string base64Png, int pageIndex, string customPrompt)

    function applySelection(chosen) {
        const next = (chosen && chosen.text) ? chosen : null
        if (!next) {
            if (surface.selection !== null)
                surface.selection = null
            if (surface.selectionRects.length)
                surface.selectionRects = []
            surface.selectionRectsKey = ""
            return
        }
        const key = next.chapter + ":" + next.start + ":" + next.end
        if (key === surface.selectionRectsKey && surface.selection && surface.selection.text === next.text)
            return
        surface.selection = next
        surface.selectionRectsKey = key
        surface.selectionRects = AppReader.pdfRects(next.chapter, next.start, next.end)
    }

    onSnipModeChanged: {
        if (surface.snipMode) {
            surface.closePeek()
            if (surface.selection) {
                surface.applySelection(null)
                AppReader.selectionChanged({})
            }
        }
        snipOverlay.resetRect()
    }
    onZoomChanged: {
        if (!surface.canPanX)
            scrollStage.panX = 0
        surface.viewportRevision++
        prefetchTimer.restart()
    }
    onFitModeChanged: {
        if (!surface.canPanX)
            scrollStage.panX = 0
        surface.viewportRevision++
        prefetchTimer.restart()
    }
    onWidthChanged: surface.viewportRevision++
    onHeightChanged: surface.viewportRevision++
    onCropChanged: surface.viewportRevision++
    onCurrentChanged: surface.viewportRevision++
    onScrollingChanged: surface.viewportRevision++
    onLayoutChanged: Qt.callLater(() => { if (surface) surface.show(surface.current, false, 0, false) })
    onSpreadChanged: Qt.callLater(() => { if (surface) surface.show(surface.current, false, 0, false) })
    onColorsChanged: { surface.viewportRevision++; prefetchTimer.restart() }

    // --- Fit, zoom, and focal-anchor math -------------------------------------

    // Pure cursor-focal scroll math for single/spread Flickable zooming: keeps the
    // exact document point under (cursorX, cursorY) anchored as page dimensions scale.
    function computeFocalScroll(oldContentX, oldContentY, oldW, oldH, newW, newH, viewW, viewH, topPad, bottomPad, cursorX, cursorY) {
        if (oldW <= 0 || oldH <= 0 || newW <= 0 || newH <= 0)
            return { x: oldContentX, y: oldContentY }
        const slotX0 = Math.max(24, (viewW - oldW) / 2)
        const slotY0 = Math.max(topPad, (viewH - oldH) / 2)
        const relX = (oldContentX + cursorX - slotX0) / oldW
        const relY = (oldContentY + cursorY - slotY0) / oldH
        const slotX1 = Math.max(24, (viewW - newW) / 2)
        const slotY1 = Math.max(topPad, (viewH - newH) / 2)
        const maxX = Math.max(0, Math.max(viewW, newW + 48) - viewW)
        const maxY = Math.max(0, Math.max(viewH, newH + topPad + bottomPad) - viewH)
        return {
            x: Math.max(0, Math.min(maxX, slotX1 + relX * newW - cursorX)),
            y: Math.max(0, Math.min(maxY, slotY1 + relY * newH - cursorY))
        }
    }

    // Pure cursor-focal horizontal pan math for continuous scroll mode.
    function computeFocalPanX(oldPanX, oldW, newW, viewW, roomW, cursorX) {
        const maxPan = Math.max(0, (newW - roomW) / 2)
        if (maxPan <= 0 || oldW <= 0 || newW <= 0)
            return 0
        const fromCenter = cursorX - viewW / 2
        const nextPan = (fromCenter + oldPanX) * (newW / oldW) - fromCenter
        return Math.max(-maxPan, Math.min(maxPan, nextPan))
    }

    // Builds the image://pdf viewport tile URL for a normalized [0..1] page sub-rect.
    function buildTileUrl(pageIdx, colorsQuery, normRect, fullPxW) {
        if (pageIdx < 0 || AppReader.pdfSource === "" || !normRect || normRect.width <= 0.0005 || normRect.height <= 0.0005)
            return ""
        const base = AppReader.pdfSource + "/" + pageIdx + (colorsQuery || "")
        const sep = (!colorsQuery || colorsQuery === "") ? "?" : "&"
        return base + sep + "tx=" + normRect.x.toFixed(4) + "&ty=" + normRect.y.toFixed(4)
            + "&tw=" + normRect.width.toFixed(4) + "&th=" + normRect.height.toFixed(4)
            + "&fullw=" + Math.round(fullPxW)
    }

    function zoomByFactorAt(factor, cursorX, cursorY) {
        const scaleFactor = Number(factor) || 1.0
        if (!isFinite(scaleFactor) || scaleFactor <= 0 || Math.abs(scaleFactor - 1.0) < 0.0001)
            return
        if (surface.scrolling) {
            const anchor = scrollStage.captureZoomAnchor(cursorX, cursorY)
            surface.nudgeZoom(scaleFactor)
            const nextPanX = surface.computeFocalPanX(anchor.oldPanX, anchor.oldW, scrollStage.currentDisplayWidth,
                                                      scrollStage.listWidth, scrollStage.roomWidth, anchor.vx)
            scrollStage.applyZoomAnchor(anchor, nextPanX)
            surface.viewportRevision++
            return
        }
        const oldW = spreadStage.activeContentW, oldH = spreadStage.activeContentH
        const oldCX = spreadStage.flickContentX, oldCY = spreadStage.flickContentY
        const vx = (cursorX !== undefined && cursorX !== null && isFinite(cursorX)) ? Number(cursorX) : (spreadStage.flickWidth / 2)
        const vy = (cursorY !== undefined && cursorY !== null && isFinite(cursorY)) ? Number(cursorY) : (spreadStage.flickHeight / 2)
        surface.nudgeZoom(scaleFactor)
        const newW = spreadStage.activeContentW, newH = spreadStage.activeContentH
        if (oldW > 0 && oldH > 0 && newW > 0 && newH > 0) {
            const next = surface.computeFocalScroll(oldCX, oldCY, oldW, oldH, newW, newH,
                                                    spreadStage.flickWidth, spreadStage.flickHeight,
                                                    surface.topRoom, surface.bottomRoom, vx, vy)
            spreadStage.setContentPos(next.x, next.y)
        }
        surface.viewportRevision++
    }

    function zoomByWheel(angleDeltaY) { surface.zoomByWheelAt(angleDeltaY, NaN, NaN) }
    function zoomByWheelAt(angleDeltaY, cursorX, cursorY) {
        const ay = Number(angleDeltaY) || 0
        if (ay === 0)
            return
        surface.zoomByFactorAt(Math.pow(1.1, Math.max(-2.0, Math.min(2.0, ay / 120.0))), cursorX, cursorY)
    }
    function fitPageWidthFor(pageIndex, pageCount, roomW, roomH, cropRect, secondPage) {
        return spreadStage.fitPageWidthFor(pageIndex, pageCount, roomW, roomH, cropRect, secondPage)
    }
    function displayWidthFor(pageIndex, pageCount, roomW, roomH, mode, customZoom, cropRect, secondPage) {
        return spreadStage.displayWidthFor(pageIndex, pageCount, roomW, roomH, mode, customZoom, cropRect, secondPage)
    }
    function setFitMode(mode) {
        const normalized = (mode === "width" || mode === "actual") ? mode : "page"
        surface.styleFitMode = normalized
        surface.fitMode = normalized
        surface.zoom = 1.0
        scrollStage.panX = 0
        spreadStage.resetScroll()
        prefetchTimer.restart()
    }
    function resetZoom() { surface.setFitMode("page") }
    function setCustomZoom(targetZoom) {
        surface.fitMode = "custom"
        surface.zoom = Math.max(0.5, Math.min(4.0, Math.round(targetZoom * 100) / 100))
        prefetchTimer.restart()
    }
    function nudgeZoom(factor) {
        surface.setCustomZoom((surface.effectiveZoom > 0 ? surface.effectiveZoom : 1.0) * factor)
    }

    // --- The surface's calls --------------------------------------------------

    function exec(command, args) {
        const argv = args || []
        switch (String(command || "")) {
        case "open": return surface.open(argv[0], argv[1], argv[2])
        case "setStyle": return surface.setStyle(argv[0])
        case "next": return surface.next()
        case "prev": return surface.prev()
        case "nextChapter": return surface.nextChapter()
        case "prevChapter": return surface.prevChapter()
        case "back": return surface.back()
        case "forward": return surface.forward()
        case "goTo": return surface.goTo(argv[0])
        case "clearSelection": return surface.clearSelection()
        case "escape": return surface.dismiss()
        case "found": return surface.found(argv[0], argv[1])
        case "marks": return surface.setMarks()
        case "speak": return surface.speak(argv[0], argv[1], argv[2])
        case "highlight": return surface.highlight(argv[0], argv[1])
        case "requestSpeakable": return surface.requestSpeakable(argv[0])
        case "listeningStart": return surface.listeningStart()
        case "sampleText": return surface.sampleText()
        case "placeAt": return surface.placeAt(argv[0], argv[1])
        default: return undefined
        }
    }

    function open(manifest, position, newStyle) {
        surface.style = newStyle || ({})
        const savedFit = (newStyle && (newStyle.pdfFit === "width" || newStyle.pdfFit === "actual")) ? String(newStyle.pdfFit) : "page"
        surface.styleFitMode = savedFit
        surface.fitMode = savedFit
        surface.history = []
        surface.forwardHistory = []
        surface.justJumped = false
        surface.current = 0
        surface.zoom = 1.0
        scrollStage.panX = 0
        spreadStage.resetScroll()
        surface.foundHits = []
        surface.foundCurrent = null
        surface.foundVersion++
        surface.applySelection(null)
        surface.speaking = { chapter: -1, start: 0, end: 0 }
        surface.cancelSnip()
        surface.closePeek()
        spreadStage.resetSlots()
        surface.goTo(Object.assign({}, position || ({ chapter: 0 }), { quiet: true, instant: true }))
        return Promise.resolve(true)
    }

    function setStyle(newStyle) {
        surface.style = newStyle || ({})
        const incomingFit = (newStyle && (newStyle.pdfFit === "width" || newStyle.pdfFit === "actual")) ? String(newStyle.pdfFit) : "page"
        if (incomingFit !== surface.styleFitMode) {
            surface.styleFitMode = incomingFit
            surface.fitMode = incomingFit
            surface.zoom = 1.0
            scrollStage.panX = 0
            spreadStage.resetScroll()
        }
        prefetchTimer.restart()
        surface.report(false)
    }

    function scrollVertical(dir) { return surface.scrolling ? scrollStage.scrollVertical(dir) : spreadStage.scrollVertical(dir) }
    function pageStep(dir) {
        if (!surface.scrolling && spreadStage.tryPageScroll(dir))
            return
        if (dir > 0)
            surface.next()
        else
            surface.prev()
    }

    function next() {
        if (surface.scrolling) { scrollStage.scrollPageStep(1); return }
        if (surface.count <= 0)
            return
        const from = surface.firstOfSpread(surface.current)
        const advance = (surface.spread && from === 0) ? 1 : surface.step
        const target = surface.firstOfSpread(Math.min(surface.count - 1, from + advance))
        if (target === from)
            return
        AppReader.notifyPageTurn(1)
        surface.show(target, false, 1, true)
        AppReader.tapped("turn")
    }

    function prev() {
        if (surface.scrolling) { scrollStage.scrollPageStep(-1); return }
        if (surface.count <= 0)
            return
        const from = surface.firstOfSpread(surface.current)
        const target = surface.firstOfSpread(Math.max(0, from - surface.step))
        if (target === from)
            return
        AppReader.notifyPageTurn(-1)
        surface.show(target, false, -1, true)
        AppReader.tapped("turn")
    }

    function nextChapter() {
        const from = surface.firstOfSpread(surface.current)
        const toc = AppReader.contents
        for (let i = 0; i < toc.length; ++i) {
            if (toc[i].chapter > surface.current + surface.step - 1) {
                const target = surface.firstOfSpread(toc[i].chapter)
                if (target !== from)
                    AppReader.notifyPageTurn(1)
                surface.goTo({ chapter: toc[i].chapter, dir: target !== from ? 1 : 0 })
                return
            }
        }
    }

    function prevChapter() {
        const from = surface.firstOfSpread(surface.current)
        let target = 0
        const toc = AppReader.contents
        for (let i = 0; i < toc.length; ++i)
            if (toc[i].chapter < surface.current)
                target = toc[i].chapter
        if (surface.firstOfSpread(target) === from)
            return
        AppReader.notifyPageTurn(-1)
        surface.goTo({ chapter: target, dir: -1 })
    }

    function recordHistoryEntry(page) {
        const entry = { chapter: page, pageLabel: AppReader.pdfPageLabel(page) }
        const top = surface.history.length ? surface.history[surface.history.length - 1] : null
        if (!top || top.chapter !== entry.chapter)
            surface.history = surface.history.concat([entry]).slice(-50)
        surface.forwardHistory = []
        surface.justJumped = true
    }

    function back() {
        if (!surface.history.length)
            return false
        const entry = surface.history[surface.history.length - 1]
        surface.history = surface.history.slice(0, -1)
        surface.forwardHistory = surface.forwardHistory.concat([{ chapter: surface.current, pageLabel: AppReader.pdfPageLabel(surface.current) }]).slice(-50)
        surface.justJumped = false
        surface.show(entry.chapter, false, 0, true)
        return true
    }

    function forward() {
        if (!surface.forwardHistory.length)
            return false
        const entry = surface.forwardHistory[surface.forwardHistory.length - 1]
        surface.forwardHistory = surface.forwardHistory.slice(0, -1)
        surface.history = surface.history.concat([{ chapter: surface.current, pageLabel: AppReader.pdfPageLabel(surface.current) }]).slice(-50)
        surface.justJumped = false
        surface.show(entry.chapter, false, 0, true)
        return true
    }

    function canGoBack() { return surface.history.length > 0 }
    function canGoForward() { return surface.forwardHistory.length > 0 }
    function goTo(target) {
        if (!target)
            return Promise.resolve()
        const page = Math.max(0, Math.min(surface.count - 1, target.chapter || 0))
        if (!target.quiet && page !== surface.current)
            surface.recordHistoryEntry(surface.current)
        surface.show(page, !!target.automated, target.dir || 0, !target.instant)
        return Promise.resolve()
    }

    function listeningStart() { return { chapter: surface.current, offset: 0 } }
    function clearSelection() { surface.applySelection(null) }
    function cancelSnip() {
        snipOverlay.resetRect()
        if (surface.snipMode)
            surface.snipMode = false
    }
    function closePeek() { peekCard.reset() }

    function openPeek(destPage, destY, anchorRect) {
        if (destPage === undefined || destPage < 0)
            return
        const yArg = destY !== undefined ? destY : -1.0
        const rawLbl = AppReader.pdfPageLabel(destPage)
        const label = rawLbl !== "" ? rawLbl : String(destPage + 1)
        const reqId = AppReader.requestPdfPeek(destPage, yArg)
        if (reqId > 0) {
            peekCard.beginLoading(destPage, label, anchorRect, reqId)
            return
        }
        peekCard.reset()
        surface.goTo({ chapter: destPage, recordHistory: true })
    }

    function dismiss() {
        if (surface.snipMode) { surface.cancelSnip(); return true }
        if (peekCard.open) { surface.closePeek(); return true }
        if (surface.selection) { surface.applySelection(null); AppReader.selectionChanged({}); return true }
        return false
    }

    function found(hits, currentHit) { surface.foundHits = hits || []; surface.foundCurrent = currentHit; surface.foundVersion++ }
    function setMarks() { surface.marksVersion++ }
    function speak(start, end, follow) {
        surface.speaking = { chapter: AppNarration.chapter, start: start, end: end }
        if (follow && surface.visiblePages().indexOf(AppNarration.chapter) < 0)
            surface.show(AppNarration.chapter, true, 0, true)
    }
    function highlight(name, spans) {
        if (name === "cb-speaking" && (!spans || !spans.length))
            surface.speaking = { chapter: -1, start: 0, end: 0 }
    }
    function requestSpeakable(page) { AppReader.pdfSpeakable(page) }
    function sampleText() { return AppReader.pdfPageText(surface.current).replace(/\s+/g, " ").slice(0, 700) }
    function restoreDecorations() {}

    // A point on the surface (in its own terms): the page there, and the sentence the point is in.
    function placeAt(x, y) {
        const hit = surface.pageAt(x, y)
        if (!hit)
            return null
        const words = AppReader.pdfSelect(hit.page, Math.max(0, hit.x - 0.002), hit.y, hit.x + 0.002, hit.y)
        let offset = words.start !== undefined ? words.start : 0
        const text = AppReader.pdfPageText(hit.page)
        while (offset > 0 && !(offset >= 2 && /[.!?\u2026]\s/.test(text.slice(offset - 2, offset))) && text[offset - 1] !== "\n")
            --offset
        return { chapter: hit.page, offset: offset, selected: surface.selection ? surface.selection.text : "" }
    }

    // --- Pages & prefetch -----------------------------------------------------

    function firstOfSpread(page) {
        // Spreads pair pages as a printed book does: the cover alone, then left and right.
        return surface.spread ? (page === 0 ? 0 : page - ((page - 1) % 2)) : page
    }
    function scrollIndexAt(y) { return scrollStage.scrollIndexAt(y) }
    function visibleScrollRange() { return scrollStage.visibleScrollRange() }
    function visiblePages() {
        if (surface.scrolling)
            return scrollStage.visiblePages()
        const first = surface.firstOfSpread(surface.current)
        return surface.spread && first > 0 && first + 1 < surface.count ? [first, first + 1] : [first]
    }

    function show(page, automated, dir, animate) {
        surface.closePeek()
        if (surface.snipMode)
            surface.cancelSnip()
        surface.current = Math.max(0, Math.min(surface.count - 1, page))
        if (surface.scrolling)
            scrollStage.scrollToPage(surface.current)
        else
            spreadStage.present(surface.visiblePages(), dir || 0, animate !== false)
        surface.applySelection(null)
        surface.report(!!automated)
    }

    function report(automated) {
        if (!AppReader.open)
            return
        const pages = surface.visiblePages()
        const page = pages[0]
        const label = AppReader.pdfPageLabel(page)
        const backEntry = surface.history.length ? surface.history[surface.history.length - 1] : null
        const jumped = surface.justJumped
        surface.justJumped = false
        AppReader.relocated({
            chapter: page, offset: 0, end: AppReader.charactersIn(page), page: 0, pages: 1,
            columns: pages.length, visiblePageEnd: pages[pages.length - 1],
            pageLabel: label !== "" ? label : String(page + 1),
            atEnd: pages[pages.length - 1] >= surface.count - 1,
            canGoBack: surface.history.length > 0, canGoForward: surface.forwardHistory.length > 0,
            backChapter: backEntry ? backEntry.chapter : -1,
            backPageLabel: backEntry ? (backEntry.pageLabel || "") : "",
            jumped: jumped, automated: !!automated,
            snippet: AppReader.pdfPageText(page).replace(/\s+/g, " ").slice(0, 120)
        })
    }

    function visiblePageItems() {
        if (surface.scrolling)
            return scrollStage.visiblePageItems()
        const raw = spreadStage.activePageItems()
        const out = []
        for (let i = 0; i < raw.length; ++i)
            if (raw[i] && raw[i].visible && raw[i].page >= 0)
                out.push(raw[i])
        return out
    }

    function pageAt(x, y) {
        if (surface.scrolling) {
            const direct = scrollStage.pageAt(surface, x, y)
            if (direct)
                return direct
        }
        const items = surface.visiblePageItems()
        for (let i = 0; i < items.length; ++i) {
            const item = items[i]
            const at = item.mapFromItem(surface, x, y)
            if (at.x >= 0 && at.y >= 0 && at.x <= item.width && at.y <= item.height)
                return { page: item.page, x: item.toPageX(at.x), y: item.toPageY(at.y), item: item }
        }
        return null
    }

    function adjacentPrefetchPages(curPage) {
        if (surface.count <= 1 || surface.scrolling)
            return []
        const first = surface.firstOfSpread(curPage)
        const advance = (surface.spread && first === 0) ? 1 : surface.step
        const nextFirst = surface.firstOfSpread(Math.min(surface.count - 1, first + advance))
        const prevFirst = surface.firstOfSpread(Math.max(0, first - surface.step))
        const targets = []
        const pushSpread = (start) => {
            if (start < 0 || start >= surface.count)
                return
            if (targets.indexOf(start) < 0)
                targets.push(start)
            if (surface.spread && start > 0 && start + 1 < surface.count && targets.indexOf(start + 1) < 0)
                targets.push(start + 1)
        }
        if (nextFirst !== first)
            pushSpread(nextFirst)
        if (prevFirst !== first)
            pushSpread(prevFirst)
        return targets
    }

    function prefetchAdjacent() {
        if (!AppReader.open || surface.count <= 1 || surface.scrolling)
            return
        const targets = surface.adjacentPrefetchPages(surface.current)
        if (!targets.length)
            return
        const fullW = spreadStage.activeDisplayWidth / Math.max(0.01, surface.crop.width)
        const pixelWidth = Math.min(surface.maxBaseTextureWidth, Math.max(64, Math.ceil(fullW * (Screen.devicePixelRatio || 1) / 64) * 64))
        AppReader.pdfPrefetch(targets, pixelWidth, surface.colors)
    }

    function dispatchSnip(page, nx, ny, nw, nh, action, customPrompt) {
        const reqId = AppReader.requestPdfSnip(page, nx, ny, nw, nh, action, customPrompt ? String(customPrompt) : "")
        if (reqId > 0)
            surface.pendingSnipReqId = reqId
    }

    Timer {
        id: prefetchTimer
        interval: 45
        onTriggered: surface.prefetchAdjacent()
    }

    Connections {
        target: AppMarks
        function onChanged() { surface.marksVersion++ }
    }

    Connections {
        target: AppReader
        function onPdfPeekReady(requestId, info) {
            const fallbackPage = peekCard.applyResponse(requestId, info)
            if (fallbackPage >= 0)
                surface.goTo({ chapter: fallbackPage, recordHistory: true })
        }
        function onPdfSnipReady(requestId, action, base64Png, pageIndex, customPrompt) {
            if (requestId !== surface.pendingSnipReqId)
                return
            surface.pendingSnipReqId = 0
            if (base64Png && base64Png !== "")
                surface.snipActionTriggered(action, base64Png, pageIndex, customPrompt || "")
        }
    }

    // --- Stages & overlays ----------------------------------------------------

    PdfSpreadStage {
        id: spreadStage
        anchors.fill: parent
        visible: !surface.scrolling
        viewportItem: surface
        look: surface.look; style: surface.style; current: surface.current
        spread: surface.spread; zoom: surface.zoom; fitMode: surface.fitMode
        crop: surface.crop; originalColors: surface.originalColors; colors: surface.colors
        topRoom: surface.topRoom; bottomRoom: surface.bottomRoom
        maxBaseTextureWidth: surface.maxBaseTextureWidth; liveResizing: surface.liveResizing
        viewportRevision: surface.viewportRevision; marksVersion: surface.marksVersion
        foundVersion: surface.foundVersion; foundHits: surface.foundHits; foundCurrent: surface.foundCurrent
        speaking: surface.speaking; selection: surface.selection; selectionRects: surface.selectionRects
        snipMode: surface.snipMode; peekOpen: surface.peekOpen
        onViewportChanged: surface.viewportRevision++
        onPrefetchNeeded: prefetchTimer.restart()
        onNextPageRequested: surface.next()
        onPrevPageRequested: surface.prev()
        onWheelZoomRequested: (angleDeltaY, cx, cy) => surface.zoomByWheelAt(angleDeltaY, cx, cy)
        onPinchZoomRequested: (factor, cx, cy) => surface.zoomByFactorAt(factor, cx, cy)
        onSelectionApplied: (chosen) => surface.applySelection(chosen)
        onContextMenuRequested: (mx, my) => surface.contextMenuRequested(mx, my)
        onPeekRequested: (destPage, destY, anchorRect) => surface.openPeek(destPage, destY, anchorRect)
        onJumpRequested: (targetPage) => { surface.closePeek(); surface.goTo({ chapter: targetPage, recordHistory: true }) }
    }

    PdfScrollStage {
        id: scrollStage
        anchors.fill: parent
        visible: surface.scrolling
        active: surface.scrolling
        viewportItem: surface
        look: surface.look; pageCount: surface.count; current: surface.current
        zoom: surface.zoom; fitMode: surface.fitMode
        crop: surface.crop; originalColors: surface.originalColors; colors: surface.colors
        topRoom: surface.topRoom; bottomRoom: surface.bottomRoom
        maxBaseTextureWidth: surface.maxBaseTextureWidth; liveResizing: surface.liveResizing
        viewportRevision: surface.viewportRevision; marksVersion: surface.marksVersion
        foundVersion: surface.foundVersion; foundHits: surface.foundHits; foundCurrent: surface.foundCurrent
        speaking: surface.speaking; selection: surface.selection; selectionRects: surface.selectionRects
        canPan: surface.canPan; snipMode: surface.snipMode; peekOpen: surface.peekOpen
        onViewportChanged: surface.viewportRevision++
        onCurrentPageScrolled: (page) => { surface.current = page; surface.report(false) }
        onWheelZoomRequested: (angleDeltaY, cx, cy) => surface.zoomByWheelAt(angleDeltaY, cx, cy)
        onPinchZoomRequested: (factor, cx, cy) => surface.zoomByFactorAt(factor, cx, cy)
        onSelectionApplied: (chosen) => surface.applySelection(chosen)
        onContextMenuRequested: (mx, my) => surface.contextMenuRequested(mx, my)
        onPeekRequested: (destPage, destY, anchorRect) => surface.openPeek(destPage, destY, anchorRect)
        onJumpRequested: (targetPage) => { surface.closePeek(); surface.goTo({ chapter: targetPage, recordHistory: true }) }
    }

    PdfPeekCard {
        id: peekCard
        anchors.fill: parent
        z: 20
        look: surface.look
        onCloseRequested: surface.closePeek()
        onJumpRequested: (targetPage) => surface.goTo({ chapter: targetPage, recordHistory: true })
    }

    PdfSnipOverlay {
        id: snipOverlay
        anchors.fill: parent
        z: 25
        viewportItem: surface
        look: surface.look
        snipMode: surface.snipMode
        onRegionDragged: (rx, ry, rw, rh) => snipOverlay.resolveAgainst(surface, surface.visiblePageItems(), rx, ry, rw, rh)
        onActionSubmitted: (page, nx, ny, nw, nh, action, customPrompt) => surface.dispatchSnip(page, nx, ny, nw, nh, action, customPrompt)
        onCancelRequested: surface.cancelSnip()
    }

    Keys.onPressed: (event) => {
        if (event.key === Qt.Key_Escape && (surface.snipMode || peekCard.open)) {
            surface.dismiss()
            event.accepted = true
            return
        }
        if (event.matches(StandardKey.Copy) && surface.selection && surface.selection.text) {
            AppReader.copyText(String(surface.selection.text))
            event.accepted = true
            return
        }
        if (event.modifiers & Qt.ControlModifier) {
            if (event.key === Qt.Key_Plus || event.key === Qt.Key_Equal) { surface.nudgeZoom(1.15); event.accepted = true }
            else if (event.key === Qt.Key_Minus) { surface.nudgeZoom(1 / 1.15); event.accepted = true }
            else if (event.key === Qt.Key_0) { surface.resetZoom(); event.accepted = true }
        }
    }
}
