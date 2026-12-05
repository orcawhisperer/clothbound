pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import ClothboundCore
import "../components"

import "../components/Icons.js" as Icons
import "../components/Ui.js" as Ui
import "../components/Themes.js" as Themes

// One rendered PDF page: cropped base raster (<= maxBaseTextureWidth) with a
// debounced crisp high-res viewport tile overlay when zoomed, plus highlights,
// margin note badges, search hits, read-aloud bands, text selection, links,
// and middle-drag / Alt+drag 2D hand-panning.
Item {
    id: pageItem

    property int page: -1
    // "left" or "right" in a 2-page spread so the center spine crease aligns.
    property string spineSide: ""
    // Standby pages render silently off-stage while the current spread stays visible.
    property bool suppressPlaceholder: false
    // The size shown, before cropping.
    property real fullWidth: 100

    // Enclosing PDF surface state (explicitly typed to avoid cyclic QML types).
    property Item viewportItem: null
    property var look: null
    property rect crop: Qt.rect(0, 0, 1, 1)
    property bool originalColors: false
    property string colors: ""
    property int maxBaseTextureWidth: 2048
    property bool liveResizing: false
    property int viewportRevision: 0
    property bool scrolling: false
    property real topRoom: 54
    property real bottomRoom: 54
    property int marksVersion: 0
    property int foundVersion: 0
    property var foundHits: []
    property var foundCurrent: null
    property var speaking: ({ chapter: -1, start: 0, end: 0 })
    property var selection: null
    property var selectionRects: []
    property bool canPan: false

    signal selectionApplied(var chosen)
    signal contextMenuRequested(real x, real y)
    signal peekRequested(int destPage, real destY, var anchorRect)
    signal jumpRequested(int targetPage)
    signal panBegan()
    signal panMoved(real dx, real dy)

    readonly property string pageLabelText: {
        if (pageItem.page < 0)
            return ""
        const lbl = AppReader.pdfPageLabel(pageItem.page)
        return lbl !== "" ? lbl : String(pageItem.page + 1)
    }

    Accessible.role: Accessible.Pane
    Accessible.name: pageItem.page >= 0 ? qsTr("Page %1").arg(pageItem.pageLabelText) : ""

    readonly property var points: pageItem.page >= 0 ? AppReader.pdfPageSize(pageItem.page) : ({ width: 612, height: 792 })
    readonly property real fullHeight: pageItem.fullWidth * (pageItem.points.height || 792) / (pageItem.points.width || 612)
    readonly property var pageLinks: pageItem.page >= 0 ? AppReader.pdfLinks(pageItem.page) : []
    readonly property bool imageReady: pageItem.page < 0 || AppReader.pdfSource === "" || pageImage.status === Image.Ready || pageImage.status === Image.Error
    property bool showPlaceholder: false

    // Full desired pixel width at current zoom/DPR; base layer stays <= 2048 px
    // while zoomed viewports (> 2048 px) layer a debounced crisp tile on top.
    // During docked-panel slides/resizes (pageItem.liveResizing), hold the last
    // committed texture width so the GPU scales smoothly at 60/120 fps, then
    // silently swap in the exact crisp raster once settled.
    readonly property int targetPixelWidth: Math.max(64, Math.min(12000, Math.ceil(pageItem.fullWidth * (Screen.devicePixelRatio || 1) / 64) * 64))
    property int committedPixelWidth: 64
    Binding {
        target: pageItem
        property: "committedPixelWidth"
        value: pageItem.targetPixelWidth
        when: !pageItem.liveResizing
        restoreMode: Binding.RestoreNone
    }
    readonly property int basePixelWidth: Math.min(pageItem.maxBaseTextureWidth, pageItem.committedPixelWidth)

    readonly property bool needsHiResTile: pageItem.page >= 0 && AppReader.pdfSource !== "" && pageItem.targetPixelWidth > pageItem.maxBaseTextureWidth
    property string tileSource: ""
    property int tileSeq: 0
    property int pendingTileSeq: 0
    property string pendingTileUrl: ""
    property rect pendingTileRect: Qt.rect(0, 0, 0, 0)
    property int pendingTilePage: -1
    property string pendingTileColors: ""
    property int pendingTileFullW: 0
    property int loadedTileSeq: 0
    property string loadedTileUrl: ""
    property rect loadedTileRect: Qt.rect(0, 0, 0, 0)
    property int loadedTilePage: -1
    property string loadedTileColors: ""
    property int loadedTileFullW: 0
    property bool tileHasLoaded: false

    // Compute highlight rects and margin note badges once per marksVersion/page
    // change instead of calling AppReader.pdfRects() redundantly per mark.
    readonly property var pageMarkLayout: {
        void pageItem.marksVersion
        const highlightRects = []
        const noteBadges = []
        if (pageItem.page < 0)
            return { highlightRects: highlightRects, noteBadges: noteBadges }
        const list = AppMarks.highlightsIn(pageItem.page)
        for (let i = 0; i < list.length; ++i) {
            const mark = list[i]
            const rects = AppReader.pdfRects(pageItem.page, mark.start, mark.end)
            for (let j = 0; j < rects.length; ++j)
                highlightRects.push({ rect: rects[j], color: mark.color, id: mark.id, noted: !!mark.noted })
            if (mark.noted && mark.note && rects.length > 0)
                noteBadges.push({ id: mark.id, color: mark.color, note: mark.note, rect: rects[0] })
        }
        return { highlightRects: highlightRects, noteBadges: noteBadges }
    }

    width: pageItem.fullWidth * pageItem.crop.width
    height: pageItem.fullHeight * pageItem.crop.height

    function buildTileUrl(pageIdx, colorsQuery, normRect, fullPxW) {
        if (pageIdx < 0 || AppReader.pdfSource === "" || !normRect || normRect.width <= 0.0005 || normRect.height <= 0.0005)
            return ""
        const base = AppReader.pdfSource + "/" + pageIdx + (colorsQuery || "")
        const sep = (!colorsQuery || colorsQuery === "") ? "?" : "&"
        return base + sep
            + "tx=" + normRect.x.toFixed(4)
            + "&ty=" + normRect.y.toFixed(4)
            + "&tw=" + normRect.width.toFixed(4)
            + "&th=" + normRect.height.toFixed(4)
            + "&fullw=" + Math.round(fullPxW)
    }

    function clearTile() {
        tileDebounce.stop()
        pageItem.tileSeq++
        pageItem.tileSource = ""
        pageItem.tileHasLoaded = false
        pageItem.pendingTileSeq = 0
        pageItem.pendingTileUrl = ""
        pageItem.pendingTileRect = Qt.rect(0, 0, 0, 0)
        pageItem.loadedTileSeq = 0
        pageItem.loadedTileUrl = ""
        pageItem.loadedTileRect = Qt.rect(0, 0, 0, 0)
        pageItem.pendingTilePage = -1
        pageItem.loadedTilePage = -1
        pageItem.pendingTileFullW = 0
        pageItem.loadedTileFullW = 0
    }

    function scheduleTileUpdate() {
        if (pageItem.liveResizing) {
            tileDebounce.stop()
            return
        }
        const vpVisible = pageItem.viewportItem ? pageItem.viewportItem.visible : true
        if (!pageItem.needsHiResTile || pageItem.suppressPlaceholder || !pageItem.visible || !vpVisible) {
            if (pageItem.tileSource !== "" || pageItem.tileHasLoaded)
                pageItem.clearTile()
            return
        }
        tileDebounce.restart()
    }

    function updateTile() {
        const vp = pageItem.viewportItem
        if (!pageItem.needsHiResTile || pageItem.suppressPlaceholder || !pageItem.visible
                || !vp || !vp.visible || whole.width <= 1 || whole.height <= 1 || vp.width <= 1 || vp.height <= 1) {
            pageItem.clearTile()
            return
        }
        const vpTop = pageItem.scrolling ? pageItem.topRoom : 0
        const vpBottom = pageItem.scrolling ? (vp.height - pageItem.bottomRoom) : vp.height
        const tl = whole.mapFromItem(vp, 0, vpTop)
        const br = whole.mapFromItem(vp, vp.width, vpBottom)
        const visX1 = Math.max(0, Math.min(whole.width, Math.min(tl.x, br.x)))
        const visY1 = Math.max(0, Math.min(whole.height, Math.min(tl.y, br.y)))
        const visX2 = Math.max(0, Math.min(whole.width, Math.max(tl.x, br.x)))
        const visY2 = Math.max(0, Math.min(whole.height, Math.max(tl.y, br.y)))
        if (visX2 - visX1 < 2 || visY2 - visY1 < 2) {
            pageItem.clearTile()
            return
        }
        const vnx1 = visX1 / whole.width
        const vny1 = visY1 / whole.height
        const vnx2 = visX2 / whole.width
        const vny2 = visY2 / whole.height
        const eps = 0.0005
        if (pageItem.tileHasLoaded && pageItem.loadedTilePage === pageItem.page && pageItem.loadedTileColors === pageItem.colors
                && pageItem.loadedTileFullW === pageItem.targetPixelWidth
                && pageItem.loadedTileRect.x <= vnx1 + eps && pageItem.loadedTileRect.y <= vny1 + eps
                && (pageItem.loadedTileRect.x + pageItem.loadedTileRect.width) >= vnx2 - eps
                && (pageItem.loadedTileRect.y + pageItem.loadedTileRect.height) >= vny2 - eps) {
            return
        }
        const pad = 200
        const snap = 32
        const px1 = Math.max(0, Math.floor((visX1 - pad) / snap) * snap)
        const py1 = Math.max(0, Math.floor((visY1 - pad) / snap) * snap)
        const px2 = Math.min(whole.width, Math.ceil((visX2 + pad) / snap) * snap)
        const py2 = Math.min(whole.height, Math.ceil((visY2 + pad) / snap) * snap)
        if (px2 - px1 < 2 || py2 - py1 < 2) {
            pageItem.clearTile()
            return
        }
        const nx = Math.max(0, Math.min(1, px1 / whole.width))
        const ny = Math.max(0, Math.min(1, py1 / whole.height))
        const nw = Math.max(0.001, Math.min(1 - nx, (px2 - px1) / whole.width))
        const nh = Math.max(0.001, Math.min(1 - ny, (py2 - py1) / whole.height))
        const normRect = Qt.rect(nx, ny, nw, nh)
        const url = pageItem.buildTileUrl(pageItem.page, pageItem.colors, normRect, pageItem.targetPixelWidth)
        if (url === "" || url === pageItem.tileSource)
            return
        pageItem.tileSeq++
        const seq = pageItem.tileSeq
        pageItem.pendingTileSeq = seq
        pageItem.pendingTileUrl = url
        pageItem.pendingTileRect = normRect
        pageItem.pendingTilePage = pageItem.page
        pageItem.pendingTileColors = pageItem.colors
        pageItem.pendingTileFullW = pageItem.targetPixelWidth
        pageItem.tileSource = url
    }

    onPageChanged: {
        pageItem.clearTile()
        pageItem.scheduleTileUpdate()
    }
    onNeedsHiResTileChanged: pageItem.scheduleTileUpdate()
    onFullWidthChanged: pageItem.scheduleTileUpdate()
    onVisibleChanged: pageItem.scheduleTileUpdate()
    onSuppressPlaceholderChanged: pageItem.scheduleTileUpdate()
    onLiveResizingChanged: {
        if (!pageItem.liveResizing)
            pageItem.scheduleTileUpdate()
    }
    onViewportRevisionChanged: pageItem.scheduleTileUpdate()

    Timer {
        id: tileDebounce
        interval: 90
        onTriggered: pageItem.updateTile()
    }

    function toPageX(x) { return (x + pageItem.crop.x * pageItem.fullWidth) / pageItem.fullWidth }
    function toPageY(y) { return (y + pageItem.crop.y * pageItem.fullHeight) / pageItem.fullHeight }

    function linkAt(px, py) {
        const links = pageItem.pageLinks
        for (let i = 0; i < links.length; ++i) {
            const link = links[i]
            if (px >= link.x && px <= link.x + link.width && py >= link.y && py <= link.y + link.height)
                return link
        }
        return null
    }

    function reportSelection(chosen) {
        pageItem.selectionApplied(chosen)
        const rects = pageItem.selectionRects
        if (!rects || !rects.length)
            return
        let top = 1
        let left = 1
        let right = 0
        let bottom = 0
        for (let i = 0; i < rects.length; ++i) {
            const r = rects[i]
            top = Math.min(top, r.y)
            left = Math.min(left, r.x)
            right = Math.max(right, r.x + r.width)
            bottom = Math.max(bottom, r.y + r.height)
        }
        const vp = pageItem.viewportItem ? pageItem.viewportItem : pageItem
        const at = whole.mapToItem(vp, left * whole.width, top * whole.height)
        AppReader.selectionChanged(Object.assign({}, chosen, {
            x: at.x,
            y: at.y,
            width: (right - left) * whole.width,
            height: (bottom - top) * whole.height
        }))
    }

    // Subtle two-layer paper drop shadow behind the clipped page sheet.
    Rectangle {
        z: -2
        anchors.fill: parent
        anchors.leftMargin: pageItem.spineSide === "right" ? 0 : -4
        anchors.rightMargin: pageItem.spineSide === "left" ? 0 : -4
        anchors.topMargin: 2
        anchors.bottomMargin: -8
        radius: 4
        color: "black"
        opacity: pageItem.look && pageItem.look.dark ? 0.40 : 0.09
    }
    Rectangle {
        z: -1
        anchors.fill: parent
        anchors.leftMargin: pageItem.spineSide === "right" ? 0 : -1
        anchors.rightMargin: pageItem.spineSide === "left" ? 0 : -1
        anchors.topMargin: 1
        anchors.bottomMargin: -3
        radius: 2
        color: "black"
        opacity: pageItem.look && pageItem.look.dark ? 0.28 : 0.07
    }

    Item {
        id: pageClip
        anchors.fill: parent
        clip: true

        Rectangle {
            anchors.fill: parent
            color: pageItem.originalColors ? "white" : (pageItem.look ? pageItem.look.bg : "white")
        }

        Item {
            id: whole
            x: -pageItem.crop.x * pageItem.fullWidth
            y: -pageItem.crop.y * pageItem.fullHeight
            width: pageItem.fullWidth
            height: pageItem.fullHeight

            Image {
                id: pageImage
                anchors.fill: parent
                asynchronous: true
                cache: false
                retainWhileLoading: true
                smooth: true
                mipmap: true
                source: pageItem.page >= 0 && AppReader.pdfSource !== "" ? AppReader.pdfSource + "/" + pageItem.page + pageItem.colors : ""
                // Bucket width to 64 px steps and cap base layer <= 2048 px so
                // zoomed pages always fit s_rawCache while crisp tiles cover > 2048 px.
                sourceSize.width: pageItem.basePixelWidth
                fillMode: Image.Stretch
                onStatusChanged: {
                    if (pageImage.status === Image.Loading && !pageItem.suppressPlaceholder) {
                        placeholderDelay.restart()
                    } else {
                        placeholderDelay.stop()
                        pageItem.showPlaceholder = false
                    }
                }
            }

            // Crisp debounced visible-viewport tile overlay when zoomed beyond 2048 px.
            Image {
                id: tileImage
                x: pageItem.loadedTileRect.x * whole.width
                y: pageItem.loadedTileRect.y * whole.height
                width: pageItem.loadedTileRect.width * whole.width
                height: pageItem.loadedTileRect.height * whole.height
                visible: pageItem.needsHiResTile && pageItem.tileHasLoaded
                         && pageItem.loadedTilePage === pageItem.page
                         && pageItem.loadedTileColors === pageItem.colors
                asynchronous: true
                cache: false
                retainWhileLoading: true
                smooth: true
                mipmap: false
                fillMode: Image.Stretch
                source: pageItem.tileSource
                onStatusChanged: {
                    const curSrc = String(tileImage.source)
                    if (tileImage.status === Image.Ready && curSrc !== ""
                        && curSrc === pageItem.pendingTileUrl
                        && pageItem.pendingTileSeq === pageItem.tileSeq
                        && pageItem.pendingTilePage === pageItem.page
                        && pageItem.pendingTileColors === pageItem.colors) {
                        pageItem.loadedTileRect = pageItem.pendingTileRect
                        pageItem.loadedTilePage = pageItem.pendingTilePage
                        pageItem.loadedTileColors = pageItem.pendingTileColors
                        pageItem.loadedTileFullW = pageItem.pendingTileFullW
                        pageItem.loadedTileUrl = curSrc
                        pageItem.loadedTileSeq = pageItem.pendingTileSeq
                        pageItem.tileHasLoaded = true
                    } else if (tileImage.status === Image.Error || tileImage.status === Image.Null) {
                        if (curSrc === "" || curSrc === pageItem.pendingTileUrl)
                            pageItem.tileHasLoaded = false
                    }
                }
            }

            Timer {
                id: placeholderDelay
                interval: 180
                onTriggered: {
                    if (pageImage.status === Image.Loading && !pageItem.suppressPlaceholder)
                        pageItem.showPlaceholder = true
                }
            }

            // Highlights (precomputed once in pageItem.pageMarkLayout).
            Repeater {
                model: pageItem.pageMarkLayout.highlightRects
                delegate: Rectangle {
                    id: hlRect
                    required property var modelData
                    x: hlRect.modelData.rect.x * whole.width
                    y: hlRect.modelData.rect.y * whole.height
                    width: hlRect.modelData.rect.width * whole.width
                    height: hlRect.modelData.rect.height * whole.height
                    color: Themes.swatches[hlRect.modelData.color] || Themes.swatches.yellow
                    opacity: 0.38
                    Rectangle {
                        visible: !!hlRect.modelData.noted
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        height: 2
                        color: pageItem.look ? pageItem.look.link : "#8a5a12"
                        opacity: 1.0
                    }
                }
            }

            // Search results (handles both chapter-tagged hits and per-page queries).
            Repeater {
                model: {
                    void pageItem.foundVersion
                    const out = []
                    if (pageItem.page < 0)
                        return out
                    let pageHits = AppBookSearch.count > 0 ? AppBookSearch.inChapter(pageItem.page) : []
                    if (!pageHits.length && pageItem.foundHits && pageItem.foundHits.length) {
                        const filtered = []
                        for (let i = 0; i < pageItem.foundHits.length; ++i) {
                            const h = pageItem.foundHits[i]
                            if ((h.chapter !== undefined ? h.chapter : AppReader.chapter) === pageItem.page)
                                filtered.push(h)
                        }
                        pageHits = filtered
                    }
                    const cur = pageItem.foundCurrent
                    const curChapter = cur && cur.chapter !== undefined ? cur.chapter : AppReader.chapter
                    for (let i = 0; i < pageHits.length; ++i) {
                        const hit = pageHits[i]
                        const rects = AppReader.pdfRects(pageItem.page, hit.start, hit.end)
                        for (let j = 0; j < rects.length; ++j)
                            out.push({ rect: rects[j], current: !!cur && cur.start === hit.start && curChapter === pageItem.page })
                    }
                    return out
                }
                delegate: Item {
                    id: searchHit
                    required property var modelData
                    x: searchHit.modelData.rect.x * whole.width - 1
                    y: searchHit.modelData.rect.y * whole.height - 1
                    width: searchHit.modelData.rect.width * whole.width + 2
                    height: searchHit.modelData.rect.height * whole.height + 2
                    Rectangle {
                        visible: !!searchHit.modelData.current
                        anchors.fill: parent
                        radius: 2
                        color: AppTheme.accent
                        opacity: pageItem.look && pageItem.look.dark ? 0.28 : 0.22
                    }
                    Rectangle {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        height: searchHit.modelData.current ? 2.5 : 2
                        color: pageItem.look ? (pageItem.look.searchUnderline || pageItem.look.link) : "#3E5F99"
                    }
                }
            }

            // The sentence being read aloud: smooth, uniform line-by-line highlight bands.
            Repeater {
                model: pageItem.speaking && pageItem.speaking.chapter === pageItem.page
                       ? AppReader.pdfRects(pageItem.page, pageItem.speaking.start, pageItem.speaking.end) : []
                delegate: Rectangle {
                    id: speakBand
                    required property var modelData
                    property bool entered: false
                    x: speakBand.modelData.x * whole.width - 3
                    y: speakBand.modelData.y * whole.height - 1
                    width: speakBand.modelData.width * whole.width + 6
                    height: speakBand.modelData.height * whole.height + 2
                    radius: 4
                    color: AppTheme.accent
                    opacity: speakBand.entered ? (pageItem.look && pageItem.look.dark ? 0.26 : 0.22) : 0.0
                    Behavior on opacity {
                        enabled: !AppTheme.reducedMotion
                        NumberAnimation { duration: 140; easing.type: Easing.OutCubic }
                    }
                    Component.onCompleted: speakBand.entered = true
                }
            }

            // The selection (rects precomputed and coalesced in PdfSurface.applySelection).
            Repeater {
                model: pageItem.selection && pageItem.selection.chapter === pageItem.page
                       ? pageItem.selectionRects : []
                delegate: Rectangle {
                    id: selRect
                    required property var modelData
                    x: selRect.modelData.x * whole.width
                    y: selRect.modelData.y * whole.height
                    width: selRect.modelData.width * whole.width
                    height: selRect.modelData.height * whole.height
                    color: pageItem.look ? pageItem.look.link : "#4a90d9"
                    opacity: 0.3
                }
            }

            // Hovered internal/external PDF link affordance.
            Rectangle {
                visible: mouse.hoveredLink !== null
                x: mouse.hoveredLink ? mouse.hoveredLink.x * whole.width - 2 : 0
                y: mouse.hoveredLink ? mouse.hoveredLink.y * whole.height - 1 : 0
                width: mouse.hoveredLink ? mouse.hoveredLink.width * whole.width + 4 : 0
                height: mouse.hoveredLink ? mouse.hoveredLink.height * whole.height + 2 : 0
                radius: 2
                color: pageItem.look ? Ui.tint(pageItem.look.link, 0.14) : "transparent"
                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: 1.5
                    color: pageItem.look ? pageItem.look.link : "#4a90d9"
                    opacity: 0.75
                }
            }
        }

        // Gentle loading placeholder while an uncached PDF page renders off-thread.
        Item {
            anchors.fill: parent
            visible: pageItem.showPlaceholder
            Column {
                anchors.centerIn: parent
                spacing: 12
                BusyIndicator {
                    anchors.horizontalCenter: parent.horizontalCenter
                    running: pageItem.showPlaceholder
                    implicitWidth: 26
                    implicitHeight: 26
                    opacity: 0.55
                }
                Label {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: pageItem.page >= 0 ? qsTr("p. %1").arg(pageItem.page + 1) : ""
                    color: pageItem.look ? pageItem.look.muted : "#888"
                    font.pixelSize: 12
                }
            }
        }

        // Center book-spine gutter crease in 2-page spread mode.
        Rectangle {
            visible: pageItem.spineSide === "left"
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.right: parent.right
            width: 22
            gradient: Gradient {
                orientation: Gradient.Horizontal
                GradientStop { position: 0.0; color: "transparent" }
                GradientStop { position: 1.0; color: Ui.tint("black", pageItem.look && pageItem.look.dark ? 0.36 : 0.11) }
            }
        }
        Rectangle {
            visible: pageItem.spineSide === "right"
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.left: parent.left
            width: 22
            gradient: Gradient {
                orientation: Gradient.Horizontal
                GradientStop { position: 0.0; color: Ui.tint("black", pageItem.look && pageItem.look.dark ? 0.36 : 0.11) }
                GradientStop { position: 1.0; color: "transparent" }
            }
        }
        Rectangle {
            visible: pageItem.spineSide === "right"
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.left: parent.left
            width: 1
            color: pageItem.look ? pageItem.look.line : "transparent"
        }

        // Crisp hairline page border drawn over the sheet edge.
        Rectangle {
            anchors.fill: parent
            color: "transparent"
            border.width: 1
            border.color: pageItem.look ? pageItem.look.line : "transparent"
        }
    }

    // Compact 22x22 margin note badges beside noted PDF highlights.
    Repeater {
        model: pageItem.pageMarkLayout.noteBadges
        delegate: AbstractButton {
            id: pdfNoteBadge
            required property var modelData
            required property int index
            readonly property real lineTop: (pdfNoteBadge.modelData.rect.y - pageItem.crop.y) * pageItem.fullHeight
            readonly property real lineHeight: pdfNoteBadge.modelData.rect.height * pageItem.fullHeight
            z: 5
            visible: pdfNoteBadge.lineTop >= -12 && pdfNoteBadge.lineTop <= pageItem.height + 12
            x: pageItem.spineSide === "left" ? -32 : pageItem.width + 10
            y: Math.max(4, Math.min(pageItem.height - pdfNoteBadge.height - 4,
                                    pdfNoteBadge.lineTop + Math.max(0, (pdfNoteBadge.lineHeight - pdfNoteBadge.height) / 2)))
            width: 22
            height: 22
            hoverEnabled: true
            focusPolicy: Qt.NoFocus
            Accessible.role: Accessible.Button
            Accessible.name: qsTr("Note: %1").arg(String(pdfNoteBadge.modelData.note || ""))
            onClicked: {
                const vp = pageItem.viewportItem ? pageItem.viewportItem : pageItem
                const at = whole.mapToItem(vp, pdfNoteBadge.modelData.rect.x * whole.width, pdfNoteBadge.modelData.rect.y * whole.height)
                AppReader.markClicked(pdfNoteBadge.modelData.id, {
                    x: at.x,
                    y: at.y,
                    width: pdfNoteBadge.modelData.rect.width * whole.width,
                    height: pdfNoteBadge.modelData.rect.height * whole.height
                })
            }
            background: Rectangle {
                radius: Ui.radius(6, AppTheme.radius)
                color: Themes.swatches[pdfNoteBadge.modelData.color] || (pageItem.look ? pageItem.look.highlight : "#F7DE8A")
                opacity: pdfNoteBadge.hovered ? 1.0 : 0.92
            }
            contentItem: Item {
                Glyph {
                    anchors.centerIn: parent
                    width: 12
                    height: 12
                    stroke: 2
                    path: Icons.noteLines
                    color: pageItem.look ? pageItem.look.fg : "#26221D"
                }
            }
            HoverHandler { cursorShape: Qt.PointingHandCursor }
            ToolTip.visible: pdfNoteBadge.hovered
            ToolTip.delay: 350
            ToolTip.text: String(pdfNoteBadge.modelData.note || "")
        }
    }

    // Selecting with the mouse always works via left-click drag (or double-click a word)
    // in every fit/zoom mode including Fit-to-Width; middle-click drag or Alt+drag pans
    // freely in 2D when zoomed; right-click opens the page menu; clicking a highlight or
    // PDF link opens it; plain clicks toggle chrome without turning pages.
    MouseArea {
        id: mouse
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton | Qt.MiddleButton | Qt.RightButton
        cursorShape: (mouse.pressed && mouse.panning)
            ? Qt.ClosedHandCursor
            : (mouse.hoveredLink ? Qt.PointingHandCursor : Qt.IBeamCursor)
        preventStealing: true
        property point from
        property bool dragged: false
        property bool panning: false
        property bool skipRelease: false
        property var hoveredLink: null
        property point panStart
        property point pendingTo
        property bool hasPendingSelect: false

        Timer {
            id: dragSelectTimer
            interval: 16
            repeat: false
            onTriggered: mouse.flushPendingSelect()
        }

        function flushPendingSelect() {
            if (!mouse.hasPendingSelect)
                return
            mouse.hasPendingSelect = false
            if (pageItem.page < 0)
                return
            const chosen = AppReader.pdfSelect(pageItem.page, mouse.from.x, mouse.from.y, mouse.pendingTo.x, mouse.pendingTo.y)
            pageItem.selectionApplied(chosen)
        }

        ToolTip.visible: mouse.hoveredLink !== null && !mouse.pressed
        ToolTip.delay: 450
        ToolTip.text: {
            if (!mouse.hoveredLink)
                return ""
            if (mouse.hoveredLink.url && String(mouse.hoveredLink.url) !== "")
                return String(mouse.hoveredLink.url).replace(/^https?:\/\//, "").split("/")[0]
            if (mouse.hoveredLink.page >= 0) {
                const lbl = AppReader.pdfPageLabel(mouse.hoveredLink.page)
                return qsTr("Peek p. %1 · Ctrl+click to jump").arg(lbl !== "" ? lbl : String(mouse.hoveredLink.page + 1))
            }
            return ""
        }

        onExited: mouse.hoveredLink = null
        onCanceled: {
            dragSelectTimer.stop()
            mouse.hasPendingSelect = false
            mouse.panning = false
        }

        onPressed: (event) => {
            if (pageItem.viewportItem)
                pageItem.viewportItem.forceActiveFocus()
            dragSelectTimer.stop()
            mouse.hasPendingSelect = false
            const vp = pageItem.viewportItem ? pageItem.viewportItem : pageItem
            if (event.button === Qt.RightButton) {
                const at = mouse.mapToItem(vp, event.x, event.y)
                pageItem.contextMenuRequested(at.x, at.y)
                event.accepted = true
                return
            }
            mouse.skipRelease = false
            mouse.from = Qt.point(pageItem.toPageX(event.x), pageItem.toPageY(event.y))
            mouse.dragged = false
            mouse.panning = pageItem.canPan && (event.button === Qt.MiddleButton || !!(event.modifiers & Qt.AltModifier))
            if (mouse.panning) {
                mouse.panStart = mouse.mapToItem(vp, event.x, event.y)
                pageItem.panBegan()
            } else if (event.button === Qt.LeftButton) {
                pageItem.selectionApplied(null)
            }
        }

        onDoubleClicked: (event) => {
            if (event.button !== Qt.LeftButton)
                return
            dragSelectTimer.stop()
            mouse.hasPendingSelect = false
            const px = pageItem.toPageX(event.x)
            const py = pageItem.toPageY(event.y)
            const word = AppReader.pdfSelectWord(pageItem.page, px, py)
            if (word && word.text) {
                mouse.skipRelease = true
                mouse.dragged = false
                pageItem.reportSelection(word)
            }
        }

        onPositionChanged: (event) => {
            if (!(event.buttons & (Qt.LeftButton | Qt.MiddleButton))) {
                mouse.hoveredLink = pageItem.linkAt(pageItem.toPageX(event.x), pageItem.toPageY(event.y))
                return
            }
            if (mouse.panning) {
                const vp = pageItem.viewportItem ? pageItem.viewportItem : pageItem
                const now = mouse.mapToItem(vp, event.x, event.y)
                const dx = now.x - mouse.panStart.x
                const dy = now.y - mouse.panStart.y
                if (!mouse.dragged && Math.abs(dx) + Math.abs(dy) < 4)
                    return
                mouse.dragged = true
                pageItem.panMoved(dx, dy)
                return
            }
            if (!(event.buttons & Qt.LeftButton))
                return
            const to = Qt.point(pageItem.toPageX(event.x), pageItem.toPageY(event.y))
            if (Math.abs(to.x - mouse.from.x) + Math.abs(to.y - mouse.from.y) < 0.004)
                return
            mouse.dragged = true
            mouse.pendingTo = to
            mouse.hasPendingSelect = true
            if (!dragSelectTimer.running)
                dragSelectTimer.start()
        }

        onReleased: (event) => {
            if (event.button === Qt.RightButton)
                return
            dragSelectTimer.stop()
            if (mouse.skipRelease) {
                mouse.hasPendingSelect = false
                mouse.skipRelease = false
                mouse.panning = false
                return
            }
            if (mouse.panning || event.button === Qt.MiddleButton) {
                mouse.hasPendingSelect = false
                mouse.panning = false
                return
            }
            mouse.panning = false
            if (mouse.dragged)
                mouse.flushPendingSelect()
            else
                mouse.hasPendingSelect = false
            if (mouse.dragged && pageItem.selection) {
                pageItem.reportSelection(pageItem.selection)
                return
            }
            AppReader.selectionChanged({})
            const px = pageItem.toPageX(event.x)
            const py = pageItem.toPageY(event.y)
            const vp = pageItem.viewportItem ? pageItem.viewportItem : pageItem
            // A highlight under the click opens it (reusing cached pageMarkLayout rects).
            const hlEntries = pageItem.pageMarkLayout.highlightRects
            for (let i = 0; i < hlEntries.length; ++i) {
                const entry = hlEntries[i]
                const r = entry.rect
                if (px >= r.x && px <= r.x + r.width && py >= r.y && py <= r.y + r.height) {
                    const at = whole.mapToItem(vp, r.x * whole.width, r.y * whole.height)
                    AppReader.markClicked(entry.id, {
                        x: at.x,
                        y: at.y,
                        width: r.width * whole.width,
                        height: r.height * whole.height
                    })
                    return
                }
            }
            // Clickable PDF link: external URL, or internal citation/figure Quick-Look peek
            // (Ctrl+click or Shift+click jumps immediately with history).
            const link = pageItem.linkAt(px, py)
            if (link) {
                if (link.url && String(link.url) !== "") {
                    AppReader.openExternal(String(link.url))
                    return
                }
                if (link.page >= 0) {
                    if ((event.modifiers & (Qt.ControlModifier | Qt.ShiftModifier)) !== 0) {
                        pageItem.jumpRequested(link.page)
                    } else {
                        const at = whole.mapToItem(vp, link.x * whole.width, link.y * whole.height)
                        const destY = link.destY !== undefined ? link.destY : -1.0
                        pageItem.peekRequested(link.page, destY, {
                            x: at.x,
                            y: at.y,
                            width: Math.max(16, link.width * whole.width),
                            height: Math.max(14, link.height * whole.height)
                        })
                    }
                    return
                }
            }
            // Plain clicks on the page never turn pages accidentally (so clicking
            // or double-clicking words near the left/right edges stays reliable);
            // intentional turns use keyboard, wheel/trackpad, scrubber, or footer buttons.
            AppReader.tapped("center")
        }
    }
}
